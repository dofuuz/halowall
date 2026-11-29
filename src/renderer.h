#pragma once
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <optional>
#include "window_tracker.h"

struct GlowSettings {
    float radius = 140;        // falloff distance, px
    float intensity = 1.0f;
    float saturation = 1.2f;
    float cornerRadius = 8;    // px
    float inset = 24;          // how far inside the window edge colors are sampled, px
    float emaAlpha = 1.0f;     // per-render blend factor toward newly sampled edge colors
};

// capture -> mip chain -> edge atlas -> glow (1/4 res) -> composite to the wallpaper swap chain.
class Renderer {
public:
    bool Init(ID3D11Device* device, ID3D11DeviceContext* context, HWND target, const RECT& outputRect);
    void UploadFrame(ID3D11Texture2D* frame);
    void Render(const WindowTracker::Slots& slots, const GlowSettings& settings);
    HRESULT Present();
    void Shutdown();

    // Change detection on the GPU: samples the window edges of the latest uploaded frame and counts
    // samples that differ from the last rendered glow. The answer arrives later through PollProbe().
    void Probe(const WindowTracker::Slots& slots, const GlowSettings& settings);
    bool ProbePending() const { return probePending_; }
    std::optional<bool> PollProbe();  // nullopt: nothing pending, or not finished yet

private:
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;

    void SetParams(const WindowTracker::Slots& slots, const GlowSettings& settings);
    void Pass(ID3D11RenderTargetView* rtv, UINT w, UINT h, ID3D11PixelShader* ps, ID3D11ShaderResourceView* srv,
              ID3D11BlendState* blend);

    ComPtr<ID3D11Device> dev_;
    ComPtr<ID3D11DeviceContext> ctx_;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID3D11RenderTargetView> backBufferRtv_;

    ComPtr<ID3D11Texture2D> desktopTex_;  // copy of the captured frame + mips
    ComPtr<ID3D11ShaderResourceView> desktopSrv_;
    ComPtr<ID3D11Texture2D> atlasTex_;
    ComPtr<ID3D11RenderTargetView> atlasRtv_;
    ComPtr<ID3D11ShaderResourceView> atlasSrv_;
    ComPtr<ID3D11Texture2D> glowTex_;
    ComPtr<ID3D11RenderTargetView> glowRtv_;
    ComPtr<ID3D11ShaderResourceView> glowSrv_;
    ComPtr<ID3D11Texture2D> baselineTex_;  // raw edge samples behind the last rendered glow
    ComPtr<ID3D11RenderTargetView> baselineRtv_;
    ComPtr<ID3D11ShaderResourceView> baselineSrv_;
    ComPtr<ID3D11Texture2D> probeTex_;     // raw edge samples of the latest frame
    ComPtr<ID3D11RenderTargetView> probeRtv_;
    ComPtr<ID3D11ShaderResourceView> probeSrv_;
    ComPtr<ID3D11Texture2D> diffTex_;      // dummy target of the diff pass
    ComPtr<ID3D11RenderTargetView> diffRtv_;
    ComPtr<ID3D11ShaderResourceView> diffSrv_;
    ComPtr<ID3D11Query> probeQuery_;
    bool probePending_ = false;

    ComPtr<ID3D11Buffer> params_;
    ComPtr<ID3D11SamplerState> linearClamp_;
    ComPtr<ID3D11SamplerState> linearWrapU_;
    ComPtr<ID3D11BlendState> emaBlend_;
    ComPtr<ID3D11VertexShader> fullscreenVs_;
    ComPtr<ID3D11PixelShader> edgePs_;
    ComPtr<ID3D11PixelShader> glowPs_;
    ComPtr<ID3D11PixelShader> compositePs_;
    ComPtr<ID3D11PixelShader> diffPs_;

    POINT origin_{};
    UINT width_ = 0, height_ = 0;
    UINT glowWidth_ = 0, glowHeight_ = 0;
};
