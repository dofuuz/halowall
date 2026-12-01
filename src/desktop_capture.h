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
    bool Duplicate();  // (re)creates the duplication; may fail transiently (secure desktop, mode change)
    bool HasDuplication() const { return dup_ != nullptr; }
    void ResetDuplication();

    // On Content: Frame() is valid and `dirty` holds the changed areas (screen px) until Release().
    Result Acquire(UINT timeoutMs, std::vector<RECT>& dirty);
    ID3D11Texture2D* Frame() const { return frame_.Get(); }
    void Release();

    ID3D11Device* Device() const { return device_.Get(); }
    ID3D11DeviceContext* Context() const { return context_.Get(); }
    const RECT& OutputRect() const { return rect_; }

    // Display state, for the log: HDR (advanced color) on, its peak luminance, and the brightness Windows gives
    // SDR content in HDR mode ("SDR content brightness"), in nits; 0 where unknown.
    struct DisplayInfo {
        bool hdr = false;
        float maxNits = 0;
        float sdrWhiteNits = 0;
        unsigned bitsPerColor = 0;
    };
    DisplayInfo QueryDisplayInfo() const;

private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGIOutput1> output_;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> dup_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> frame_;
    RECT rect_{};
    wchar_t deviceName_[32]{};  // GDI name of the output, e.g. \\.\DISPLAY1
    bool holding_ = false;
    std::vector<BYTE> meta_;
};
