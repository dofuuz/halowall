#pragma once
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <optional>
#include <vector>
#include "window_tracker.h"

struct GlowSettings {
    float radius = 75;         // falloff distance, px
    float intensity = 1.0f;
    float saturation = 1.0f;
    float compression = 1.0f;  // tone compression of window colors, log2(k + 1) (0 = linear)
    float inset = 24;          // band along window edges left out of the colors, px
    float emaAlpha = 1.0f;     // per-render blend factor toward newly captured window colors
    unsigned settleMs = 50;    // a window that moved more recently than this takes its new colors as they are
    float sdrWhiteNits = 80;   // brightness of SDR white in captured HDR (scRGB) frames
    bool freezeColors = false;  // keep every window's colors (Window Peek, Snap Layouts: they show our glow)
};

extern bool g_benchQuarterOutput;  // debug flag --quarter: swap chain at 1/4 res instead of 1/2 (measurements)

struct GpuTimeStats {
    double avgMs = 0, maxMs = 0;
    unsigned count = 0;
};

// capture -> window content averaged per emission texel (1/8 res) -> smoothed per texel -> emission (windows as light
// sources) -> blurred mip levels -> glow = weighted sum of levels (1/4 res) -> composite to the wallpaper swap chain.
class Renderer {
public:
    bool Init(ID3D11Device* device, ID3D11DeviceContext* context, HWND target, const RECT& outputRect, bool hdr);
    void Shutdown();

    // Averages the window content of the captured frame (which must stay acquired until this returns). With `dirty`
    // (screen px) only those areas, unless the windows changed since the last upload.
    void UploadFrame(ID3D11Texture2D* frame, const WindowTracker::Slots& slots, const GlowSettings& settings,
                     const std::vector<RECT>* dirty = nullptr);
    void Render(const WindowTracker::Slots& slots, const GlowSettings& settings);
    HRESULT Present();
    void Flush() { ctx_->Flush(); }  // --bench nopresent: submit the render without presenting it

    // Change detection on the GPU: counts content texels of the latest uploaded frame that differ from the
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
    void SetBlur(int dx, int dy, UINT level, UINT finest);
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
    ComPtr<ID3D11Texture2D> emitTex_;  // window light sources (padded); level i + 1: level i filtered down (down_ps)
    ComPtr<ID3D11RenderTargetView> emitRtvs_[AMBI_BLUR_LEVELS];
    ComPtr<ID3D11ShaderResourceView> emitSrv_;
    ComPtr<ID3D11ShaderResourceView> emitLevelSrvs_[AMBI_BLUR_LEVELS];  // one level each, read while the next is drawn
    // Emission-sized: the frame averaged per texel (latest upload), its copy behind the last glow, the smoothed one
    // (ping-pong, contentCur_ is current) and the probe's dummy target.
    ComPtr<ID3D11Texture2D> contentTex_, contentBaseTex_, contentSmoothTex_[2], contentDiffTex_;
    ComPtr<ID3D11RenderTargetView> contentRtv_, contentSmoothRtv_[2], contentDiffRtv_;
    ComPtr<ID3D11ShaderResourceView> contentSrv_, contentBaseSrv_, contentSmoothSrv_[2], contentDiffSrv_;
    int contentCur_ = 0;
    // What the content texture was last averaged with: a partial upload needs the same windows and frame format.
    struct UploadKey {
        HWND hwnd[AMBI_MAX_WINDOWS];
        RECT rect[AMBI_MAX_WINDOWS];
        float scRgbScale;
    };
    UploadKey uploadKey_{};
    bool contentValid_ = false;  // the content texture holds a whole upload made with uploadKey_
    ComPtr<ID3D11Texture2D> tempTex_;        // horizontally blurred levels
    ComPtr<ID3D11RenderTargetView> tempRtvs_[AMBI_BLUR_LEVELS];
    ComPtr<ID3D11ShaderResourceView> tempSrv_;
    ComPtr<ID3D11Texture2D> blurTex_;        // fully blurred levels
    ComPtr<ID3D11RenderTargetView> blurRtvs_[AMBI_BLUR_LEVELS];
    ComPtr<ID3D11ShaderResourceView> blurSrv_;
    ComPtr<ID3D11ShaderResourceView> blurFromSrvs_[AMBI_BLUR_LEVELS];  // levels i.. each, read while i - 1 is drawn
    ComPtr<ID3D11Texture2D> glowTex_;
    ComPtr<ID3D11RenderTargetView> glowRtv_;
    ComPtr<ID3D11ShaderResourceView> glowSrv_;
    ComPtr<ID3D11Query> probeQuery_;
    bool probePending_ = false;

    ComPtr<ID3D11Buffer> params_;
    ComPtr<ID3D11Buffer> blurParams_;
    ComPtr<ID3D11SamplerState> linearClamp_;
    ComPtr<ID3D11RasterizerState> scissorOn_;
    ComPtr<ID3D11VertexShader> fullscreenVs_;
    ComPtr<ID3D11PixelShader> emitPs_;
    ComPtr<ID3D11PixelShader> blurPs_;
    ComPtr<ID3D11PixelShader> downPs_;
    ComPtr<ID3D11PixelShader> glowPs_;
    ComPtr<ID3D11PixelShader> compositePs_;
    ComPtr<ID3D11PixelShader> contentPs_, contentEmaPs_, contentDiffPs_;

    GpuTimer upload_, render_;
    bool profiling_ = false;
    // Per slot: the latest upload was taken while the window stood still (see UploadFrame).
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
