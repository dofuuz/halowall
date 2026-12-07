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
    float compression = 1.0f;  // tone compression of window colors, log2(k + 1) (0 = linear)
    float inset = 24;          // how far inside the window edge colors are sampled, px
    float emaAlpha = 1.0f;     // per-render blend factor toward newly sampled edge colors
    float moveAlpha = 1.0f;    // the same for windows that moved within settleMs (slower: their samples are noisy)
    unsigned settleMs = 50;    // edge samples of a window that moved more recently than this blend at moveAlpha
    float sdrWhiteNits = 80;   // brightness of SDR white in captured HDR (scRGB) frames
    bool contentSource = false;  // experiment (M13): whole window content as the light source, not edge samples
    bool freezeColors = false;  // keep every window's edge colors (Window Peek, Snap Layouts: they show our glow)
};

struct GpuTimeStats {
    double avgMs = 0, maxMs = 0;
    unsigned count = 0;
};

// capture -> edge samples (full res, window-aligned) -> smoothed edge atlas -> emission (1/8 res) -> blurred mip levels
// -> glow = weighted sum of levels (1/4 res) -> composite to the wallpaper swap chain.
class Renderer {
public:
    bool Init(ID3D11Device* device, ID3D11DeviceContext* context, HWND target, const RECT& outputRect, bool hdr);
    void Shutdown();

    // Samples the window edges of the captured frame (which must stay acquired until this returns).
    void UploadFrame(ID3D11Texture2D* frame, const WindowTracker::Slots& slots, const GlowSettings& settings);
    void Render(const WindowTracker::Slots& slots, const GlowSettings& settings);
    HRESULT Present();

    // Change detection on the GPU: counts edge samples of the latest uploaded frame that differ from the
    // ones behind the last rendered glow. The answer arrives later through PollProbe().
    void Probe();
    bool ProbePending() const { return probePending_; }
    std::optional<bool> PollProbe();  // nullopt: nothing pending, or not finished yet

    // GPU timestamps around uploads and renders (for the stats log). Take*() resets the stats.
    void EnableProfiling(bool on) { profiling_ = on; }
    GpuTimeStats TakeUploadTimes() { return upload_.Take(); }
    GpuTimeStats TakeRenderTimes() { return render_.Take(); }

private:
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;

    struct GpuTimer {
        ComPtr<ID3D11Query> disjoint, begin, end;
        bool open = false, inFlight = false;
        GpuTimeStats stats;
        GpuTimeStats Take() {
            GpuTimeStats s = stats;
            if (s.count) s.avgMs /= s.count;  // avgMs accumulates the sum until taken
            stats = {};
            return s;
        }
    };
    void TimerBegin(GpuTimer& t);
    void TimerEnd(GpuTimer& t);
    void TimerPoll(GpuTimer& t);

    ID3D11ShaderResourceView* FrameView(ID3D11Texture2D* frame);
    void SetParams(const WindowTracker::Slots& slots, const GlowSettings& settings);
    void SetBlur(int dx, int dy, UINT level);
    void BindCommon();
    void Pass(ID3D11RenderTargetView* rtv, UINT w, UINT h, ID3D11PixelShader* ps, ID3D11ShaderResourceView* srv,
              ID3D11BlendState* blend);

    ComPtr<ID3D11Device> dev_;
    ComPtr<ID3D11DeviceContext> ctx_;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID3D11RenderTargetView> backBufferRtv_;

    ComPtr<ID3D11Texture2D> frameTex_;       // last captured texture we made a view for
    ComPtr<ID3D11Texture2D> frameCopy_;      // only if the capture texture can't be sampled directly
    ComPtr<ID3D11ShaderResourceView> frameSrv_;
    bool frameScRgb_ = false;                // FP16 scRGB (HDR mode) instead of 8-bit sRGB
    ComPtr<ID3D11Texture2D> atlasTex_;       // smoothed edge colors (what the glow shows)
    ComPtr<ID3D11RenderTargetView> atlasRtv_;
    ComPtr<ID3D11ShaderResourceView> atlasSrv_;
    ComPtr<ID3D11Texture2D> baselineTex_;    // raw edge samples behind the last rendered glow
    ComPtr<ID3D11RenderTargetView> baselineRtv_;
    ComPtr<ID3D11ShaderResourceView> baselineSrv_;
    ComPtr<ID3D11Texture2D> samplesTex_;     // raw edge samples of the latest uploaded frame
    ComPtr<ID3D11RenderTargetView> samplesRtv_;
    ComPtr<ID3D11ShaderResourceView> samplesSrv_;
    ComPtr<ID3D11Texture2D> diffTex_;        // dummy target of the diff pass
    ComPtr<ID3D11RenderTargetView> diffRtv_;
    ComPtr<ID3D11ShaderResourceView> diffSrv_;
    ComPtr<ID3D11Texture2D> emitTex_;        // window light sources (padded) + mips
    ComPtr<ID3D11RenderTargetView> emitRtv_;
    ComPtr<ID3D11ShaderResourceView> emitSrv_;
    // Experiment (M13), emission-sized: frame averaged per texel (latest upload), its copy behind the last glow,
    // the smoothed one (ping-pong, contentCur_ is current) and the probe's dummy target.
    ComPtr<ID3D11Texture2D> contentTex_, contentBaseTex_, contentSmoothTex_[2], contentDiffTex_;
    ComPtr<ID3D11RenderTargetView> contentRtv_, contentSmoothRtv_[2], contentDiffRtv_;
    ComPtr<ID3D11ShaderResourceView> contentSrv_, contentBaseSrv_, contentSmoothSrv_[2], contentDiffSrv_;
    int contentCur_ = 0;
    bool contentSource_ = false;  // GlowSettings::contentSource of the last SetParams
    ComPtr<ID3D11Texture2D> tempTex_;        // horizontally blurred levels
    ComPtr<ID3D11RenderTargetView> tempRtvs_[AMBI_BLUR_LEVELS];
    ComPtr<ID3D11ShaderResourceView> tempSrv_;
    ComPtr<ID3D11Texture2D> blurTex_;        // fully blurred levels
    ComPtr<ID3D11RenderTargetView> blurRtvs_[AMBI_BLUR_LEVELS];
    ComPtr<ID3D11ShaderResourceView> blurSrv_;
    ComPtr<ID3D11Texture2D> glowTex_;
    ComPtr<ID3D11RenderTargetView> glowRtv_;
    ComPtr<ID3D11ShaderResourceView> glowSrv_;
    ComPtr<ID3D11Query> probeQuery_;
    bool probePending_ = false;

    ComPtr<ID3D11Buffer> params_;
    ComPtr<ID3D11Buffer> blurParams_;
    ComPtr<ID3D11SamplerState> linearClamp_;
    ComPtr<ID3D11SamplerState> linearWrapU_;
    ComPtr<ID3D11BlendState> emaBlend_;
    ComPtr<ID3D11VertexShader> fullscreenVs_;
    ComPtr<ID3D11PixelShader> emaPs_;
    ComPtr<ID3D11PixelShader> edgePs_;
    ComPtr<ID3D11PixelShader> diffPs_;
    ComPtr<ID3D11PixelShader> emitPs_;
    ComPtr<ID3D11PixelShader> blurPs_;
    ComPtr<ID3D11PixelShader> glowPs_;
    ComPtr<ID3D11PixelShader> compositePs_;
    ComPtr<ID3D11PixelShader> contentPs_, contentEmaPs_, contentDiffPs_;

    GpuTimer upload_, render_;
    bool profiling_ = false;
    // Per slot: the latest samples were taken while the window stood still (see UploadFrame).
    bool samplesSettled_[AMBI_MAX_WINDOWS]{};

    bool hdr_ = false;  // the monitor is in HDR mode
    POINT origin_{};
    UINT width_ = 0, height_ = 0;
    UINT outWidth_ = 0, outHeight_ = 0;      // swap chain
    UINT smallWidth_ = 0, smallHeight_ = 0;  // 1/4 res: glow
    UINT emitWidth_ = 0, emitHeight_ = 0;    // 1/8 res plus margins, multiple of 2^(levels-1)

    // Level weights fitted to the inverse square falloff; refitted when the radius changes.
    float fitRadius_ = -1;
    float levelWeights_[AMBI_MAX_LEVELS]{};
};
