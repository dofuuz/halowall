#include "desktop_capture.h"

#include <dxgi1_5.h>

using Microsoft::WRL::ComPtr;

bool DesktopCapture::Init() {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    const HMONITOR primary = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);

    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIAdapter1> ad;
    for (UINT i = 0; !output_ && factory->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
        ComPtr<IDXGIOutput> out;
        for (UINT j = 0; ad->EnumOutputs(j, &out) != DXGI_ERROR_NOT_FOUND; ++j) {
            DXGI_OUTPUT_DESC desc;
            if (SUCCEEDED(out->GetDesc(&desc)) && desc.Monitor == primary && SUCCEEDED(out.As(&output_))) {
                adapter = ad;
                rect_ = desc.DesktopCoordinates;
                break;
            }
        }
    }
    if (!output_) return false;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 levels, 2, D3D11_SDK_VERSION, &device_, nullptr, &context_)))
        return false;
    Duplicate();  // a failure here is retried by the main loop
    return true;
}

bool DesktopCapture::Duplicate() {
    ResetDuplication();
    ComPtr<IDXGIOutput5> out5;
    HRESULT hr;
    if (SUCCEEDED(output_.As(&out5))) {
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_B8G8R8A8_UNORM};
        hr = out5->DuplicateOutput1(device_.Get(), 0, 1, formats, &dup_);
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
