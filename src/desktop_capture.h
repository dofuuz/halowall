#pragma once
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <vector>

// DXGI Desktop Duplication of one monitor. Also owns the D3D11 device, which has to live
// on the adapter driving that monitor.
class DesktopCapture {
public:
    enum class Result { Timeout, Content, PointerOnly, Lost };

    bool Init(HMONITOR monitor);
    // (Re)creates the duplication; may fail transiently (secure desktop, mode change). In HDR mode frames are FP16
    // scRGB (linear, 1.0 = 80 nits), otherwise 8-bit sRGB.
    bool Duplicate();
    bool HasDuplication() const { return dup_ != nullptr; }
    void ResetDuplication();

    // On Content: Frame() is valid and `dirty` holds the changed areas (screen px) until the next Acquire() or
    // Release(). Holding the frame keeps the OS from copying desktop updates to it meanwhile.
    Result Acquire(UINT timeoutMs, std::vector<RECT>& dirty);
    ID3D11Texture2D* Frame() const { return frame_.Get(); }
    void Release();

    ID3D11Device* Device() const { return device_.Get(); }
    ID3D11DeviceContext* Context() const { return context_.Get(); }
    const RECT& OutputRect() const { return rect_; }
    const LUID& AdapterLuid() const { return adapterLuid_; }

    // HDR (advanced color) on, its peak luminance, and the brightness Windows gives SDR content in HDR mode
    // ("SDR content brightness"; 80 in SDR mode), in nits.
    struct DisplayInfo {
        bool hdr = false;
        float maxNits = 0;
        float sdrWhiteNits = 80;
        unsigned bitsPerColor = 0;
        double refreshHz = 0;  // 0: unknown
    };
    const DisplayInfo& Display() const { return display_; }
    // Re-reads the SDR white level. False: the color mode (HDR on/off) changed, rebuild.
    bool RefreshDisplay();

private:
    void FindTarget();
    UINT32 ReadColorMode() const;
    float ReadSdrWhite() const;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGIOutput1> output_;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> dup_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> frame_;
    RECT rect_{};
    wchar_t deviceName_[32]{};  // GDI name of the output, e.g. \\.\DISPLAY1
    LUID adapterLuid_{};        // DXGI adapter the device is on
    LUID targetAdapter_{};      // DisplayConfig target driven by the output, if found
    UINT32 targetId_ = 0;
    bool haveTarget_ = false;
    UINT32 colorMode_ = 0;      // advanced color flags at Init
    DisplayInfo display_;
    bool holding_ = false;
    std::vector<BYTE> meta_;
};
