#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "composite_ps.h"
#include "diff_ps.h"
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
    float pad0;
    float rects[AMBI_MAX_WINDOWS][4];
    float slotInfo[AMBI_MAX_WINDOWS][4];
};
static_assert(sizeof(GpuParams) % 16 == 0);

bool MakeTarget(ID3D11Device* dev, UINT w, UINT h, DXGI_FORMAT format, Microsoft::WRL::ComPtr<ID3D11Texture2D>& tex,
                Microsoft::WRL::ComPtr<ID3D11RenderTargetView>& rtv,
                Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    return SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &tex)) &&
           SUCCEEDED(dev->CreateRenderTargetView(tex.Get(), nullptr, &rtv)) &&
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
    glowWidth_ = (width_ + 3) / 4;
    glowHeight_ = (height_ + 3) / 4;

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

    // Desktop copy: typeless so it accepts the UNORM capture but is read as sRGB (-> linear light),
    // which also makes GenerateMips average in linear space.
    D3D11_TEXTURE2D_DESC td{};
    td.Width = width_;
    td.Height = height_;
    td.MipLevels = 0;  // full chain
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sv.Texture2D.MipLevels = static_cast<UINT>(-1);
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, &desktopTex_)) ||
        FAILED(dev_->CreateShaderResourceView(desktopTex_.Get(), &sv, &desktopSrv_)))
        return false;

    constexpr DXGI_FORMAT kHalf4 = DXGI_FORMAT_R16G16B16A16_FLOAT;
    constexpr UINT kAtlasW = AMBI_EDGE_SAMPLES, kAtlasH = AMBI_MAX_WINDOWS;
    if (!MakeTarget(dev_.Get(), kAtlasW, kAtlasH, kHalf4, atlasTex_, atlasRtv_, atlasSrv_) ||
        !MakeTarget(dev_.Get(), kAtlasW, kAtlasH, kHalf4, baselineTex_, baselineRtv_, baselineSrv_) ||
        !MakeTarget(dev_.Get(), kAtlasW, kAtlasH, kHalf4, probeTex_, probeRtv_, probeSrv_) ||
        !MakeTarget(dev_.Get(), kAtlasW, kAtlasH, DXGI_FORMAT_R8_UNORM, diffTex_, diffRtv_, diffSrv_) ||
        !MakeTarget(dev_.Get(), glowWidth_, glowHeight_, kHalf4, glowTex_, glowRtv_, glowSrv_))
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
           SUCCEEDED(dev_->CreatePixelShader(g_edge_sample_ps, sizeof g_edge_sample_ps, nullptr, &edgePs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_glow_ps, sizeof g_glow_ps, nullptr, &glowPs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_composite_ps, sizeof g_composite_ps, nullptr, &compositePs_)) &&
           SUCCEEDED(dev_->CreatePixelShader(g_diff_ps, sizeof g_diff_ps, nullptr, &diffPs_));
}

void Renderer::UploadFrame(ID3D11Texture2D* frame) {
    ctx_->CopySubresourceRegion(desktopTex_.Get(), 0, 0, 0, 0, frame, 0, nullptr);
    ctx_->GenerateMips(desktopSrv_.Get());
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
        const float lod = std::clamp(std::log2(spacing), 3.0f, 6.0f);
        const float rect[4] = {l, t, r, b};
        const float info[4] = {slot.fresh ? 1.0f : 0.0f, lod, std::max(s.inset, std::exp2(lod)), 0};
        memcpy(p.rects[i], rect, sizeof rect);
        memcpy(p.slotInfo[i], info, sizeof info);
    }
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(ctx_->Map(params_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    memcpy(mapped.pData, &p, sizeof p);
    ctx_->Unmap(params_.Get(), 0);

    ID3D11Buffer* cb = params_.Get();
    ID3D11SamplerState* samplers[] = {linearClamp_.Get(), linearWrapU_.Get()};
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(fullscreenVs_.Get(), nullptr, 0);
    ctx_->PSSetConstantBuffers(0, 1, &cb);
    ctx_->PSSetSamplers(0, 2, samplers);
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
    SetParams(slots, s);
    constexpr UINT kAtlasW = AMBI_EDGE_SAMPLES, kAtlasH = AMBI_MAX_WINDOWS;
    Pass(atlasRtv_.Get(), kAtlasW, kAtlasH, edgePs_.Get(), desktopSrv_.Get(), emaBlend_.Get());
    Pass(baselineRtv_.Get(), kAtlasW, kAtlasH, edgePs_.Get(), desktopSrv_.Get(), nullptr);
    Pass(glowRtv_.Get(), glowWidth_, glowHeight_, glowPs_.Get(), atlasSrv_.Get(), nullptr);
    Pass(backBufferRtv_.Get(), width_, height_, compositePs_.Get(), glowSrv_.Get(), nullptr);

    ID3D11ShaderResourceView* none = nullptr;  // these targets get bound as RTVs next frame
    ctx_->PSSetShaderResources(0, 1, &none);
}

void Renderer::Probe(const WindowTracker::Slots& slots, const GlowSettings& s) {
    SetParams(slots, s);
    constexpr UINT kAtlasW = AMBI_EDGE_SAMPLES, kAtlasH = AMBI_MAX_WINDOWS;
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

HRESULT Renderer::Present() {
    return swapChain_ ? swapChain_->Present(1, 0) : E_FAIL;
}

void Renderer::Shutdown() {
    if (ctx_) ctx_->ClearState();
    backBufferRtv_.Reset();
    swapChain_.Reset();
    if (ctx_) ctx_->Flush();
}
