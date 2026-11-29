#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "composite_ps.h"
#include "diff_ps.h"
#include "downsample_ps.h"
#include "edge_sample_ps.h"
#include "fullscreen_vs.h"
#include "glow_ps.h"

namespace {

// Must match cbuffer Params in shaders/common.hlsli.
struct alignas(16) GpuParams {
    float screenSize[2];
    float glowRadius;
    float intensity;
    float saturation;
    float cornerRadius;
    float emaAlpha;
    float expFalloff;
    float rects[AMBI_MAX_WINDOWS][4];
    float slotInfo[AMBI_MAX_WINDOWS][4];
};
static_assert(sizeof(GpuParams) % 16 == 0);

constexpr UINT kAtlasW = AMBI_EDGE_SAMPLES;
constexpr UINT kAtlasH = AMBI_MAX_WINDOWS;
constexpr float kDownscaleLog2 = 2;  // desktop copy is 1/4 res = mip 2 of the full frame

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

bool Renderer::Init(ID3D11Device* device, ID3D11DeviceContext* context, HWND target, const RECT& out) {
    dev_ = device;
    ctx_ = context;
    origin_ = {out.left, out.top};
    width_ = out.right - out.left;
    height_ = out.bottom - out.top;
    smallWidth_ = (width_ + 3) / 4;
    smallHeight_ = (height_ + 3) / 4;

    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(dev_.As(&dxgiDevice)) || FAILED(dxgiDevice->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))))
        return false;

    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = width_;
    sd.Height = height_;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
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
    if (!MakeTarget(dev_.Get(), smallWidth_, smallHeight_, kHalf4, true, desktopTex_, desktopRtv_, desktopSrv_) ||
        !MakeTarget(dev_.Get(), kAtlasW, kAtlasH, kHalf4, false, atlasTex_, atlasRtv_, atlasSrv_) ||
        !MakeTarget(dev_.Get(), kAtlasW, kAtlasH, kHalf4, false, baselineTex_, baselineRtv_, baselineSrv_) ||
        !MakeTarget(dev_.Get(), kAtlasW, kAtlasH, kHalf4, false, probeTex_, probeRtv_, probeSrv_) ||
        !MakeTarget(dev_.Get(), kAtlasW, kAtlasH, DXGI_FORMAT_R8_UNORM, false, diffTex_, diffRtv_, diffSrv_) ||
        !MakeTarget(dev_.Get(), smallWidth_, smallHeight_, kHalf4, false, glowTex_, glowRtv_, glowSrv_))
        return false;

    const D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION, 0};
    if (FAILED(dev_->CreateQuery(&qd, &probeQuery_))) return false;

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(GpuParams);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev_->CreateBuffer(&bd, nullptr, &params_))) return false;

    D3D11_SAMPLER_DESC smp{};
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(dev_->CreateSamplerState(&smp, &linearClamp_))) return false;
    smp.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    if (FAILED(dev_->CreateSamplerState(&smp, &linearWrapU_))) return false;

    // atlas = new * a + old * (1 - a); a comes from the shader (1 for fresh slots).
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
           SUCCEEDED(dev_->CreatePixelShader(g_downsample_ps, sizeof g_downsample_ps, nullptr, &downsamplePs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_edge_sample_ps, sizeof g_edge_sample_ps, nullptr, &edgePs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_diff_ps, sizeof g_diff_ps, nullptr, &diffPs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_glow_ps, sizeof g_glow_ps, nullptr, &glowPs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_composite_ps, sizeof g_composite_ps, nullptr, &compositePs_));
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

void Renderer::UploadFrame(ID3D11Texture2D* frame) {
    TimerBegin(upload_);
    if (ID3D11ShaderResourceView* srv = FrameView(frame)) {
        BindCommon();
        Pass(desktopRtv_.Get(), smallWidth_, smallHeight_, downsamplePs_.Get(), srv, nullptr);
        ID3D11RenderTargetView* none = nullptr;  // GenerateMips needs it unbound
        ctx_->OMSetRenderTargets(1, &none, nullptr);
        ID3D11ShaderResourceView* noSrv = nullptr;  // don't keep the captured frame bound
        ctx_->PSSetShaderResources(0, 1, &noSrv);
        ctx_->GenerateMips(desktopSrv_.Get());
    }
    TimerEnd(upload_);
}

void Renderer::BindCommon() {
    ID3D11Buffer* cb = params_.Get();
    ID3D11SamplerState* samplers[] = {linearClamp_.Get(), linearWrapU_.Get()};
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(fullscreenVs_.Get(), nullptr, 0);
    ctx_->PSSetConstantBuffers(0, 1, &cb);
    ctx_->PSSetSamplers(0, 2, samplers);
}

void Renderer::SetParams(const WindowTracker::Slots& slots, const GlowSettings& s) {
    GpuParams p{};
    p.screenSize[0] = static_cast<float>(width_);
    p.screenSize[1] = static_cast<float>(height_);
    p.glowRadius = s.radius;
    p.intensity = s.intensity;
    p.saturation = s.saturation;
    p.cornerRadius = s.cornerRadius;
    p.emaAlpha = s.emaAlpha;
    p.expFalloff = s.expFalloff ? 1.0f : 0.0f;
    for (int i = 0; i < AMBI_MAX_WINDOWS; ++i) {
        const WindowSlot& slot = slots[i];
        if (!slot.hwnd) continue;  // zeroed rect = empty
        const float l = static_cast<float>(slot.rect.left - origin_.x);
        const float t = static_cast<float>(slot.rect.top - origin_.y);
        const float r = static_cast<float>(slot.rect.right - origin_.x);
        const float b = static_cast<float>(slot.rect.bottom - origin_.y);
        // Blur each sample over roughly the gap between samples so nothing between them is missed,
        // and sample deep enough that the blurred footprint never reaches outside the window.
        const float spacing = 2 * ((r - l) + (b - t)) / AMBI_EDGE_SAMPLES;
        const float lod = std::clamp(std::log2(spacing), 3.0f, 6.0f);  // in full-resolution terms
        const float rect[4] = {l, t, r, b};
        const float info[4] = {slot.fresh ? 1.0f : 0.0f, lod - kDownscaleLog2, std::max(s.inset, std::exp2(lod)), 0};
        memcpy(p.rects[i], rect, sizeof rect);
        memcpy(p.slotInfo[i], info, sizeof info);
    }
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(ctx_->Map(params_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    memcpy(mapped.pData, &p, sizeof p);
    ctx_->Unmap(params_.Get(), 0);
    BindCommon();
}

void Renderer::Pass(ID3D11RenderTargetView* rtv, UINT w, UINT h, ID3D11PixelShader* ps,
                    ID3D11ShaderResourceView* srv, ID3D11BlendState* blend) {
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
    Pass(atlasRtv_.Get(), kAtlasW, kAtlasH, edgePs_.Get(), desktopSrv_.Get(), emaBlend_.Get());
    Pass(baselineRtv_.Get(), kAtlasW, kAtlasH, edgePs_.Get(), desktopSrv_.Get(), nullptr);
    Pass(glowRtv_.Get(), smallWidth_, smallHeight_, glowPs_.Get(), atlasSrv_.Get(), nullptr);
    Pass(backBufferRtv_.Get(), width_, height_, compositePs_.Get(), glowSrv_.Get(), nullptr);

    ID3D11ShaderResourceView* none = nullptr;  // these targets get bound as RTVs next frame
    ctx_->PSSetShaderResources(0, 1, &none);
    TimerEnd(render_);
}

HRESULT Renderer::Present() {
    return swapChain_ ? swapChain_->Present(1, 0) : E_FAIL;
}

void Renderer::Probe(const WindowTracker::Slots& slots, const GlowSettings& s) {
    SetParams(slots, s);
    Pass(probeRtv_.Get(), kAtlasW, kAtlasH, edgePs_.Get(), desktopSrv_.Get(), nullptr);

    ID3D11RenderTargetView* rtv = diffRtv_.Get();
    ID3D11ShaderResourceView* srvs[] = {probeSrv_.Get(), baselineSrv_.Get()};
    ctx_->OMSetRenderTargets(1, &rtv, nullptr);
    ctx_->PSSetShader(diffPs_.Get(), nullptr, 0);
    ctx_->PSSetShaderResources(0, 2, srvs);
    ctx_->Begin(probeQuery_.Get());
    ctx_->Draw(3, 0);
    ctx_->End(probeQuery_.Get());

    ID3D11ShaderResourceView* none[2] = {};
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
