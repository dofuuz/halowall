#include "desktop_capture.h"

#include <dxgi1_6.h>

using Microsoft::WRL::ComPtr;

bool DesktopCapture::Init(HMONITOR monitor) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;

    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIAdapter1> ad;
    for (UINT i = 0; !output_ && factory->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
        ComPtr<IDXGIOutput> out;
        for (UINT j = 0; ad->EnumOutputs(j, &out) != DXGI_ERROR_NOT_FOUND; ++j) {
            DXGI_OUTPUT_DESC desc;
            if (SUCCEEDED(out->GetDesc(&desc)) && desc.Monitor == monitor && SUCCEEDED(out.As(&output_))) {
                adapter = ad;
                rect_ = desc.DesktopCoordinates;
                wcscpy_s(deviceName_, desc.DeviceName);
                break;
            }
        }
    }
    if (!output_) return false;
    if (DXGI_ADAPTER_DESC1 ad1; SUCCEEDED(adapter->GetDesc1(&ad1))) adapterLuid_ = ad1.AdapterLuid;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 levels, 2, D3D11_SDK_VERSION, &device_, nullptr, &context_)))
        return false;

    ComPtr<IDXGIOutput6> out6;
    DXGI_OUTPUT_DESC1 d1{};
    if (SUCCEEDED(output_.As(&out6)) && SUCCEEDED(out6->GetDesc1(&d1))) {
        display_.hdr = d1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
        display_.maxNits = d1.MaxLuminance;
        display_.bitsPerColor = d1.BitsPerColor;
    }
    FindTarget();
    colorMode_ = ReadColorMode();
    display_.sdrWhiteNits = ReadSdrWhite();
    Duplicate();  // a failure here is retried by the main loop
    return true;
}

bool DesktopCapture::Duplicate() {
    ResetDuplication();
    ComPtr<IDXGIOutput5> out5;
    HRESULT hr;
    if (SUCCEEDED(output_.As(&out5))) {
        // In HDR mode an 8-bit duplication shows SDR content too bright and clips highlights.
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM};
        const UINT skip = display_.hdr ? 0 : 1;
        hr = out5->DuplicateOutput1(device_.Get(), 0, 2 - skip, formats + skip, &dup_);
    } else {
        hr = output_->DuplicateOutput(device_.Get(), &dup_);
    }
    return SUCCEEDED(hr);
}

void DesktopCapture::ResetDuplication() {
    Release();
    dup_.Reset();
}

DesktopCapture::Result DesktopCapture::Acquire(UINT timeoutMs, std::vector<RECT>& dirty) {
    Release();
    DXGI_OUTDUPL_FRAME_INFO info{};
    ComPtr<IDXGIResource> resource;
    const HRESULT hr = dup_->AcquireNextFrame(timeoutMs, &info, &resource);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return Result::Timeout;
    if (FAILED(hr)) {
        ResetDuplication();
        return Result::Lost;
    }
    holding_ = true;
    if (info.LastPresentTime.QuadPart == 0 || FAILED(resource.As(&frame_))) return Result::PointerOnly;

    dirty.clear();
    bool ok = info.TotalMetadataBufferSize > 0;
    if (ok) {
        meta_.resize(info.TotalMetadataBufferSize);
        UINT bytes = 0;
        auto* moves = reinterpret_cast<DXGI_OUTDUPL_MOVE_RECT*>(meta_.data());
        ok = SUCCEEDED(dup_->GetFrameMoveRects(static_cast<UINT>(meta_.size()), moves, &bytes));
        for (UINT i = 0; ok && i < bytes / sizeof(*moves); ++i) dirty.push_back(moves[i].DestinationRect);

        auto* rects = reinterpret_cast<RECT*>(meta_.data());
        ok = ok && SUCCEEDED(dup_->GetFrameDirtyRects(static_cast<UINT>(meta_.size()), rects, &bytes));
        for (UINT i = 0; ok && i < bytes / sizeof(*rects); ++i) dirty.push_back(rects[i]);
    }
    if (!ok) dirty.assign(1, RECT{0, 0, rect_.right - rect_.left, rect_.bottom - rect_.top});
    for (RECT& r : dirty) OffsetRect(&r, rect_.left, rect_.top);  // output-relative -> screen
    return Result::Content;
}

void DesktopCapture::Release() {
    if (!holding_) return;
    frame_.Reset();
    dup_->ReleaseFrame();
    holding_ = false;
}

void DesktopCapture::FindTarget() {
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) !=
        ERROR_SUCCESS)
        return;
    for (UINT32 i = 0; i < pathCount && !haveTarget_; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof source;
        source.header.adapterId = paths[i].sourceInfo.adapterId;
        source.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || wcscmp(source.viewGdiDeviceName, deviceName_))
            continue;
        targetAdapter_ = paths[i].targetInfo.adapterId;
        targetId_ = paths[i].targetInfo.id;
        haveTarget_ = true;
        const DISPLAYCONFIG_RATIONAL rate = paths[i].targetInfo.refreshRate;
        if (rate.Denominator) display_.refreshHz = static_cast<double>(rate.Numerator) / rate.Denominator;
    }
}

UINT32 DesktopCapture::ReadColorMode() const {
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO info{};
    info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
    info.header.size = sizeof info;
    info.header.adapterId = targetAdapter_;
    info.header.id = targetId_;
    if (!haveTarget_ || DisplayConfigGetDeviceInfo(&info.header) != ERROR_SUCCESS) return colorMode_;
    return info.value;
}

float DesktopCapture::ReadSdrWhite() const {
    DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
    white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
    white.header.size = sizeof white;
    white.header.adapterId = targetAdapter_;
    white.header.id = targetId_;
    if (!haveTarget_ || DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS || !white.SDRWhiteLevel)
        return display_.sdrWhiteNits;
    return white.SDRWhiteLevel * 80.0f / 1000.0f;  // 1000 = 80 nits
}

bool DesktopCapture::RefreshDisplay() {
    display_.sdrWhiteNits = ReadSdrWhite();
    return ReadColorMode() == colorMode_;
}
