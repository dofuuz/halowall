#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "blur_ps.h"
#include "composite_ps.h"
#include "content_diff_ps.h"
#include "content_ema_ps.h"
#include "content_ps.h"
#include "diff_ps.h"
#include "edge_sample_ps.h"
#include "ema_ps.h"
#include "emit_ps.h"
#include "fullscreen_vs.h"
#include "glow_ps.h"
#include "log.h"

namespace {

// Must match cbuffer Params in shaders/common.hlsli.
struct alignas(16) GpuParams {
    float screenSize[2];
    float intensity;
    float saturation;
    float compression;
    float scRgbScale;
    uint32_t windowCount;
    uint32_t hdrOutput;
    uint32_t contentSource;
    uint32_t pad0[3];
    float levelWeights[AMBI_MAX_LEVELS];
    uint32_t zOrder[AMBI_MAX_WINDOWS];
    float rects[AMBI_MAX_WINDOWS][4];
    float slotInfo[AMBI_MAX_WINDOWS][4];
};
static_assert(sizeof(GpuParams) % 16 == 0);

// Must match cbuffer Blur in shaders/blur_ps.hlsl.
struct alignas(16) BlurParams {
    int32_t dir[2];
    uint32_t level;
    uint32_t pad;
};

constexpr UINT kAtlasW = AMBI_EDGE_SAMPLES;
constexpr UINT kAtlasH = AMBI_MAX_WINDOWS;

// The glow is smooth, so the swap chain is smaller than the monitor and DWM (or an overlay plane) scales it up.
constexpr UINT kOutputDiv = 2;

// Picks per-level weights so a window edge (a half plane of light) fades as 1 / (1 + (d / radius)^2).
// Blur level i is close to a Gaussian with sigma = kLevelSigma * texel size of that level (blur sigma 2 texels,
// plus the box filters of emission and mips and the B-spline upsampling); its response at distance d from a
// straight edge is erfc(d / (sigma * sqrt 2)) / 2. Non-negative least squares, weighted toward the dim tail
// where errors show most on black.
void FitLevelWeights(float radius, float (&weights)[AMBI_MAX_LEVELS]) {
    constexpr int kSamples = 96;
    constexpr int kLevels = AMBI_BLUR_LEVELS;
    const double kLevelSigma = std::sqrt(4.0 + 1.0 / 12 + 1.0 / 3);
    double g[kLevels][kLevels]{}, h[kLevels]{};
    for (int j = 0; j < kSamples; ++j) {
        const double d = 6.0 * radius * j / (kSamples - 1);
        const double x = d / radius;
        const double cut = std::clamp((x - 2.5) / 1.5, 0.0, 1.0);  // fade out by 4 radii, as before
        const double target = 1 / (1 + x * x) * (1 - cut * cut * (3 - 2 * cut));
        const double w2 = 1 / ((target + 0.05) * (target + 0.05));
        double a[kLevels];
        for (int i = 0; i < kLevels; ++i)
            a[i] = 0.5 * std::erfc(d / (kLevelSigma * AMBI_EMIT_SCALE * std::exp2(i) * std::sqrt(2.0)));
        for (int i = 0; i < kLevels; ++i) {
            h[i] += w2 * a[i] * target;
            for (int k = 0; k < kLevels; ++k) g[i][k] += w2 * a[i] * a[k];
        }
    }
    double x[kLevels]{};
    for (int iter = 0; iter < 500; ++iter)  // projected Gauss-Seidel
        for (int i = 0; i < kLevels; ++i) {
            double r = h[i];
            for (int k = 0; k < kLevels; ++k)
                if (k != i) r -= g[i][k] * x[k];
            x[i] = g[i][i] > 0 ? std::max(0.0, r / g[i][i]) : 0;
        }
    for (int i = 0; i < AMBI_MAX_LEVELS; ++i) weights[i] = i < kLevels ? static_cast<float>(x[i]) : 0;
}

// Texture with AMBI_BLUR_LEVELS mips and a render target view per mip.
bool MakeLevels(ID3D11Device* dev, UINT w, UINT h, DXGI_FORMAT format, Microsoft::WRL::ComPtr<ID3D11Texture2D>& tex,
                Microsoft::WRL::ComPtr<ID3D11RenderTargetView> (&rtvs)[AMBI_BLUR_LEVELS],
                Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = AMBI_BLUR_LEVELS;
    td.ArraySize = 1;
    td.Format = format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex)) ||
        FAILED(dev->CreateShaderResourceView(tex.Get(), nullptr, &srv)))
        return false;
    for (UINT i = 0; i < AMBI_BLUR_LEVELS; ++i) {
        D3D11_RENDER_TARGET_VIEW_DESC rd{};
        rd.Format = format;
        rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        rd.Texture2D.MipSlice = i;
        if (FAILED(dev->CreateRenderTargetView(tex.Get(), &rd, &rtvs[i]))) return false;
    }
    return true;
}

bool MakeTarget(ID3D11Device* dev, UINT w, UINT h, DXGI_FORMAT format, bool mips,
                Microsoft::WRL::ComPtr<ID3D11Texture2D>& tex, Microsoft::WRL::ComPtr<ID3D11RenderTargetView>& rtv,
                Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = mips ? 0 : 1;
    td.ArraySize = 1;
    td.Format = format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    return SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &tex)) &&
           SUCCEEDED(dev->CreateRenderTargetView(tex.Get(), nullptr, &rtv)) &&  // mip 0
           SUCCEEDED(dev->CreateShaderResourceView(tex.Get(), nullptr, &srv));
}

void SetViewport(ID3D11DeviceContext* ctx, UINT w, UINT h) {
    const D3D11_VIEWPORT vp{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
    ctx->RSSetViewports(1, &vp);
}

}  // namespace

bool Renderer::Init(ID3D11Device* device, ID3D11DeviceContext* context, HWND target, const RECT& out, bool hdr) {
    dev_ = device;
    ctx_ = context;
    hdr_ = hdr;
    origin_ = {out.left, out.top};
    width_ = out.right - out.left;
    height_ = out.bottom - out.top;
    smallWidth_ = (width_ + 3) / 4;
    smallHeight_ = (height_ + 3) / 4;
    // Emission: screen at 1/8 res plus margins, rounded up so every blur level halves exactly.
    constexpr UINT kAlign = 1u << (AMBI_BLUR_LEVELS - 1);
    auto emitSize = [](UINT px) {
        return ((px + AMBI_EMIT_SCALE - 1) / AMBI_EMIT_SCALE + 2 * AMBI_EMIT_PAD + kAlign - 1) / kAlign * kAlign;
    };
    emitWidth_ = emitSize(width_);
    emitHeight_ = emitSize(height_);

    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(dev_.As(&dxgiDevice)) || FAILED(dxgiDevice->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))))
        return false;

    // Renders are paced by the caller; a longer queue would only add latency.
    if (ComPtr<IDXGIDevice1> device1; SUCCEEDED(dev_.As(&device1))) device1->SetMaximumFrameLatency(1);

    DXGI_SWAP_CHAIN_DESC1 sd{};
    outWidth_ = (width_ + kOutputDiv - 1) / kOutputDiv;
    outHeight_ = (height_ + kOutputDiv - 1) / kOutputDiv;
    sd.Width = outWidth_;
    sd.Height = outHeight_;
    sd.Scaling = DXGI_SCALING_STRETCH;
    // HDR: 10-bit sRGB (DWM scales it by the SDR white level). An FP16 scRGB one costs twice the memory, and comes out
    // too bright in Win+PrintScreen screenshots (not divided by the SDR white level).
    sd.Format = hdr ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(factory->CreateSwapChainForHwnd(dev_.Get(), target, &sd, nullptr, nullptr, &swapChain_)) ||
        FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) ||
        FAILED(dev_->CreateRenderTargetView(backBuffer.Get(), nullptr, &backBufferRtv_)))
        return false;

    constexpr DXGI_FORMAT kHalf4 = DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (!MakeTarget(dev_.Get(), kAtlasW, kAtlasH, kHalf4, false, atlasTex_, atlasRtv_, atlasSrv_) ||
        !MakeTarget(dev_.Get(), kAtlasW, kAtlasH, kHalf4, false, baselineTex_, baselineRtv_, baselineSrv_) ||
        !MakeTarget(dev_.Get(), kAtlasW, kAtlasH, kHalf4, false, samplesTex_, samplesRtv_, samplesSrv_) ||
        !MakeTarget(dev_.Get(), kAtlasW, kAtlasH, DXGI_FORMAT_R8_UNORM, false, diffTex_, diffRtv_, diffSrv_) ||
        !MakeTarget(dev_.Get(), smallWidth_, smallHeight_, kHalf4, false, glowTex_, glowRtv_, glowSrv_) ||
        !MakeTarget(dev_.Get(), emitWidth_, emitHeight_, kHalf4, true, emitTex_, emitRtv_, emitSrv_) ||
        !MakeTarget(dev_.Get(), emitWidth_, emitHeight_, kHalf4, false, contentTex_, contentRtv_, contentSrv_) ||
        !MakeTarget(dev_.Get(), emitWidth_, emitHeight_, kHalf4, false, contentSmoothTex_[0], contentSmoothRtv_[0],
                    contentSmoothSrv_[0]) ||
        !MakeTarget(dev_.Get(), emitWidth_, emitHeight_, kHalf4, false, contentSmoothTex_[1], contentSmoothRtv_[1],
                    contentSmoothSrv_[1]) ||
        !MakeTarget(dev_.Get(), emitWidth_, emitHeight_, DXGI_FORMAT_R8_UNORM, false, contentDiffTex_,
                    contentDiffRtv_, contentDiffSrv_) ||
        !MakeLevels(dev_.Get(), emitWidth_, emitHeight_, kHalf4, tempTex_, tempRtvs_, tempSrv_) ||
        !MakeLevels(dev_.Get(), emitWidth_, emitHeight_, kHalf4, blurTex_, blurRtvs_, blurSrv_))
        return false;
    {  // the content baseline is only a copy target
        ComPtr<ID3D11RenderTargetView> unused;
        if (!MakeTarget(dev_.Get(), emitWidth_, emitHeight_, kHalf4, false, contentBaseTex_, unused, contentBaseSrv_))
            return false;
    }

    const D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION, 0};
    if (FAILED(dev_->CreateQuery(&qd, &probeQuery_))) return false;

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(GpuParams);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev_->CreateBuffer(&bd, nullptr, &params_))) return false;
    bd.ByteWidth = sizeof(BlurParams);
    if (FAILED(dev_->CreateBuffer(&bd, nullptr, &blurParams_))) return false;

    D3D11_SAMPLER_DESC smp{};
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(dev_->CreateSamplerState(&smp, &linearClamp_))) return false;
    smp.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    if (FAILED(dev_->CreateSamplerState(&smp, &linearWrapU_))) return false;

    // atlas = new * a + old * (1 - a); a comes from ema_ps (per slot, see SetParams).
    D3D11_BLEND_DESC blend{};
    auto& rt = blend.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
    rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlendAlpha = D3D11_BLEND_ZERO;
    rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(dev_->CreateBlendState(&blend, &emaBlend_))) return false;

    return SUCCEEDED(dev_->CreateVertexShader(g_fullscreen_vs, sizeof g_fullscreen_vs, nullptr, &fullscreenVs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_ema_ps, sizeof g_ema_ps, nullptr, &emaPs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_edge_sample_ps, sizeof g_edge_sample_ps, nullptr, &edgePs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_diff_ps, sizeof g_diff_ps, nullptr, &diffPs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_emit_ps, sizeof g_emit_ps, nullptr, &emitPs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_blur_ps, sizeof g_blur_ps, nullptr, &blurPs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_glow_ps, sizeof g_glow_ps, nullptr, &glowPs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_composite_ps, sizeof g_composite_ps, nullptr, &compositePs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_content_ps, sizeof g_content_ps, nullptr, &contentPs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_content_ema_ps, sizeof g_content_ema_ps, nullptr, &contentEmaPs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_content_diff_ps, sizeof g_content_diff_ps, nullptr, &contentDiffPs_));
}

void Renderer::Shutdown() {
    if (!ctx_) return;
    ctx_->ClearState();
    ctx_->Flush();
}

ID3D11ShaderResourceView* Renderer::FrameView(ID3D11Texture2D* frame) {
    if (frame != frameTex_.Get()) {  // Desktop Duplication normally hands out the same texture every time
        frameTex_ = frame;
        frameCopy_.Reset();
        frameSrv_.Reset();
        D3D11_TEXTURE2D_DESC td;
        frame->GetDesc(&td);
        frameScRgb_ = td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
        Log("capture: %s frames", frameScRgb_ ? "FP16 scRGB" : "8-bit sRGB");
        ID3D11Texture2D* source = frame;
        if (!(td.BindFlags & D3D11_BIND_SHADER_RESOURCE)) {
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            td.MiscFlags = 0;
            td.CPUAccessFlags = 0;
            td.Usage = D3D11_USAGE_DEFAULT;
            if (FAILED(dev_->CreateTexture2D(&td, nullptr, &frameCopy_))) return nullptr;
            source = frameCopy_.Get();
        }
        if (FAILED(dev_->CreateShaderResourceView(source, nullptr, &frameSrv_))) return nullptr;
    }
    if (frameCopy_) ctx_->CopyResource(frameCopy_.Get(), frame);
    return frameSrv_.Get();
}

void Renderer::UploadFrame(ID3D11Texture2D* frame, const WindowTracker::Slots& slots, const GlowSettings& s) {
    TimerBegin(upload_);
    if (ID3D11ShaderResourceView* srv = FrameView(frame)) {
        SetParams(slots, s);
        ID3D11ShaderResourceView* glow = glowSrv_.Get();  // what the wallpaper shows: see-through taps match it
        ctx_->PSSetShaderResources(1, 1, &glow);
        Pass(samplesRtv_.Get(), kAtlasW, kAtlasH, edgePs_.Get(), srv, nullptr);
        if (s.contentSource) Pass(contentRtv_.Get(), emitWidth_, emitHeight_, contentPs_.Get(), srv, nullptr);
        ID3D11ShaderResourceView* none[2] = {};  // don't keep the captured frame bound; the glow is a target later
        ctx_->PSSetShaderResources(0, 2, none);
        // While a window is dragged, the rect we query after a frame arrives is often a few pixels ahead of
        // where DWM drew it in that frame, so its samples land on the wrong pixels (measured: up to ~100 sRGB
        // levels between frames). Such samples are only blended in slowly until the window has stood still for
        // settleMs (freezing them instead kept the colors of a window dragged onto another monitor wrong: its first
        // samples there see only the sliver that is on this screen).
        const ULONGLONG now = GetTickCount64();
        for (int i = 0; i < AMBI_MAX_WINDOWS; ++i)
            samplesSettled_[i] = !slots[i].movedAt || now - slots[i].movedAt >= s.settleMs;
    }
    TimerEnd(upload_);
}

void Renderer::BindCommon() {
    ID3D11Buffer* cbs[] = {params_.Get(), blurParams_.Get()};
    ID3D11SamplerState* samplers[] = {linearClamp_.Get(), linearWrapU_.Get()};
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(fullscreenVs_.Get(), nullptr, 0);
    ctx_->PSSetConstantBuffers(0, 2, cbs);
    ctx_->PSSetSamplers(0, 2, samplers);
}

void Renderer::SetParams(const WindowTracker::Slots& slots, const GlowSettings& s) {
    if (s.radius != fitRadius_) {
        FitLevelWeights(s.radius, levelWeights_);
        fitRadius_ = s.radius;
    }
    GpuParams p{};
    p.screenSize[0] = static_cast<float>(width_);
    p.screenSize[1] = static_cast<float>(height_);
    p.intensity = s.intensity;
    p.saturation = s.saturation;
    p.compression = std::exp2(s.compression) - 1;  // exponential: each step of 1 doubles k + 1
    p.hdrOutput = hdr_;
    p.contentSource = s.contentSource;
    contentSource_ = s.contentSource;
    p.scRgbScale = frameScRgb_ ? 80 / s.sdrWhiteNits : 0;
    memcpy(p.levelWeights, levelWeights_, sizeof levelWeights_);
    for (uint32_t i = 0; i < AMBI_MAX_WINDOWS; ++i)
        if (slots[i].hwnd) p.zOrder[p.windowCount++] = i;
    std::sort(p.zOrder, p.zOrder + p.windowCount, [&](uint32_t a, uint32_t b) { return slots[a].z < slots[b].z; });
    for (int i = 0; i < AMBI_MAX_WINDOWS; ++i) {
        const WindowSlot& slot = slots[i];
        if (!slot.hwnd) continue;  // zeroed rect = empty
        const float l = static_cast<float>(slot.rect.left - origin_.x);
        const float t = static_cast<float>(slot.rect.top - origin_.y);
        const float r = static_cast<float>(slot.rect.right - origin_.x);
        const float b = static_cast<float>(slot.rect.bottom - origin_.y);
        // Each edge sample averages a window-aligned box: along the edge twice the gap between samples (so
        // neighbours overlap and nothing in between is missed) but at least the depth, by the band depth .. 2 * depth
        // into the window. Small windows get a shallower band, so the bands of opposite edges never overlap.
        const float inset = std::min(s.inset, (std::min(r - l, b - t) - 2) / 4);
        const float spacing = 2 * ((r - l) + (b - t)) / AMBI_EDGE_SAMPLES;
        const float boxLength = std::max(2 * spacing, inset);
        const float rect[4] = {l, t, r, b};
        // Fresh windows take their samples as they are. Frozen: ghosts, every window during Window Peek (the
        // capture shows glass). Windows that haven't settled after a move blend in slowly.
        const bool frozen = slot.gone || s.freezeColors;
        const float alpha = slot.fresh ? 2.0f  // ema_ps: take as is, see-through samples black
                            : frozen   ? 0.0f
                            : samplesSettled_[i] ? s.emaAlpha
                            : s.contentSource    ? 1.0f  // content moves with its window: follow it at once
                                                 : std::min(s.moveAlpha, s.emaAlpha);
        const float info[4] = {alpha, slot.presence, inset, boxLength};
        memcpy(p.rects[i], rect, sizeof rect);
        memcpy(p.slotInfo[i], info, sizeof info);
    }
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(ctx_->Map(params_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    memcpy(mapped.pData, &p, sizeof p);
    ctx_->Unmap(params_.Get(), 0);
    BindCommon();
}

void Renderer::SetBlur(int dx, int dy, UINT level) {
    const BlurParams b{{dx, dy}, level, 0};
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(ctx_->Map(blurParams_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    memcpy(mapped.pData, &b, sizeof b);
    ctx_->Unmap(blurParams_.Get(), 0);
}

void Renderer::Pass(ID3D11RenderTargetView* rtv, UINT w, UINT h, ID3D11PixelShader* ps,
                    ID3D11ShaderResourceView* srv, ID3D11BlendState* blend) {
    ID3D11ShaderResourceView* none = nullptr;  // the previous input may be (part of) this target
    ctx_->PSSetShaderResources(0, 1, &none);
    ctx_->OMSetRenderTargets(1, &rtv, nullptr);
    ctx_->OMSetBlendState(blend, nullptr, 0xffffffff);
    SetViewport(ctx_.Get(), w, h);
    ctx_->PSSetShader(ps, nullptr, 0);
    ctx_->PSSetShaderResources(0, 1, &srv);
    ctx_->Draw(3, 0);
}

void Renderer::Render(const WindowTracker::Slots& slots, const GlowSettings& s) {
    TimerBegin(render_);
    SetParams(slots, s);
    Pass(atlasRtv_.Get(), kAtlasW, kAtlasH, emaPs_.Get(), samplesSrv_.Get(), emaBlend_.Get());
    ctx_->CopyResource(baselineTex_.Get(), samplesTex_.Get());  // what this glow was made from, for Probe()
    if (s.contentSource) {
        ID3D11ShaderResourceView* prev = contentSmoothSrv_[contentCur_].Get();
        contentCur_ ^= 1;
        ID3D11RenderTargetView* noRtv = nullptr;  // the target to come may still be bound
        ctx_->OMSetRenderTargets(1, &noRtv, nullptr);
        ctx_->PSSetShaderResources(1, 1, &prev);
        Pass(contentSmoothRtv_[contentCur_].Get(), emitWidth_, emitHeight_, contentEmaPs_.Get(), contentSrv_.Get(),
             nullptr);
        ctx_->CopyResource(contentBaseTex_.Get(), contentTex_.Get());
    }

    // Bloom: emit, average down into mips (sizes halve exactly), blur every level, sum them.
    {
        ID3D11ShaderResourceView* content = s.contentSource ? contentSmoothSrv_[contentCur_].Get() : nullptr;
        ID3D11RenderTargetView* noRtv = nullptr;
        ctx_->OMSetRenderTargets(1, &noRtv, nullptr);
        ctx_->PSSetShaderResources(1, 1, &content);
    }
    Pass(emitRtv_.Get(), emitWidth_, emitHeight_, emitPs_.Get(), atlasSrv_.Get(), nullptr);
    {
        ID3D11ShaderResourceView* none = nullptr;
        ctx_->PSSetShaderResources(1, 1, &none);
    }
    ID3D11RenderTargetView* noRtv = nullptr;  // GenerateMips needs it unbound
    ctx_->OMSetRenderTargets(1, &noRtv, nullptr);
    ctx_->GenerateMips(emitSrv_.Get());
    for (UINT level = 0; level < AMBI_BLUR_LEVELS; ++level) {
        if (levelWeights_[level] <= 0) continue;  // glow_ps doesn't read it
        const UINT w = emitWidth_ >> level, h = emitHeight_ >> level;
        SetBlur(1, 0, level);
        Pass(tempRtvs_[level].Get(), w, h, blurPs_.Get(), emitSrv_.Get(), nullptr);
        SetBlur(0, 1, level);
        Pass(blurRtvs_[level].Get(), w, h, blurPs_.Get(), tempSrv_.Get(), nullptr);
    }
    Pass(glowRtv_.Get(), smallWidth_, smallHeight_, glowPs_.Get(), blurSrv_.Get(), nullptr);
    Pass(backBufferRtv_.Get(), outWidth_, outHeight_, compositePs_.Get(), glowSrv_.Get(), nullptr);

    ID3D11ShaderResourceView* none = nullptr;  // these targets get bound as RTVs next frame
    ctx_->PSSetShaderResources(0, 1, &none);
    TimerEnd(render_);
}

HRESULT Renderer::Present() {
    return swapChain_ ? swapChain_->Present(1, 0) : E_FAIL;
}

void Renderer::Probe() {
    BindCommon();
    // Experiment (M13): with whole windows as the source, their content texels are compared instead.
    const bool content = contentSource_;
    ID3D11RenderTargetView* rtv = content ? contentDiffRtv_.Get() : diffRtv_.Get();
    ID3D11ShaderResourceView* srvs[] = {content ? contentSrv_.Get() : samplesSrv_.Get(),
                                        content ? contentBaseSrv_.Get() : baselineSrv_.Get()};
    ID3D11ShaderResourceView* none[2] = {};
    ctx_->PSSetShaderResources(0, 2, none);
    ctx_->OMSetRenderTargets(1, &rtv, nullptr);
    ctx_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    SetViewport(ctx_.Get(), content ? emitWidth_ : kAtlasW, content ? emitHeight_ : kAtlasH);
    ctx_->PSSetShader(content ? contentDiffPs_.Get() : diffPs_.Get(), nullptr, 0);
    ctx_->PSSetShaderResources(0, 2, srvs);
    ctx_->Begin(probeQuery_.Get());
    ctx_->Draw(3, 0);
    ctx_->End(probeQuery_.Get());

    ctx_->PSSetShaderResources(0, 2, none);
    ctx_->Flush();  // no Present follows, so make sure the GPU starts on it
    probePending_ = true;
}

std::optional<bool> Renderer::PollProbe() {
    UINT64 changedSamples = 0;
    if (!probePending_ ||
        ctx_->GetData(probeQuery_.Get(), &changedSamples, sizeof changedSamples, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
        return std::nullopt;
    probePending_ = false;
    return changedSamples > 0;
}

void Renderer::TimerBegin(GpuTimer& t) {
    if (!profiling_) return;
    if (!t.disjoint) {
        D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        dev_->CreateQuery(&qd, &t.disjoint);
        qd.Query = D3D11_QUERY_TIMESTAMP;
        dev_->CreateQuery(&qd, &t.begin);
        dev_->CreateQuery(&qd, &t.end);
    }
    TimerPoll(t);
    if (t.inFlight) return;  // previous measurement not back yet: skip this one
    ctx_->Begin(t.disjoint.Get());
    ctx_->End(t.begin.Get());
    t.open = true;
}

void Renderer::TimerEnd(GpuTimer& t) {
    if (!t.open) return;
    ctx_->End(t.end.Get());
    ctx_->End(t.disjoint.Get());
    t.open = false;
    t.inFlight = true;
}

void Renderer::TimerPoll(GpuTimer& t) {
    if (!t.inFlight) return;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    UINT64 begin = 0, end = 0;
    constexpr UINT kFlags = D3D11_ASYNC_GETDATA_DONOTFLUSH;
    if (ctx_->GetData(t.disjoint.Get(), &dj, sizeof dj, kFlags) != S_OK ||
        ctx_->GetData(t.begin.Get(), &begin, sizeof begin, kFlags) != S_OK ||
        ctx_->GetData(t.end.Get(), &end, sizeof end, kFlags) != S_OK)
        return;
    t.inFlight = false;
    if (dj.Disjoint || !dj.Frequency) return;
    const double ms = static_cast<double>(end - begin) * 1000.0 / static_cast<double>(dj.Frequency);
    t.stats.avgMs += ms;
    t.stats.maxMs = std::max(t.stats.maxMs, ms);
    ++t.stats.count;
}
