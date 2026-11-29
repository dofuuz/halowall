// M0 spike #2: DXGI Desktop Duplication of the primary monitor.
//
// usage: spike_capture [--seconds N] [--out path.png]
// Reports frame statistics (content vs pointer-only vs idle timeouts) and saves the
// last content frame as PNG so the result can be inspected.
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

static const char* FormatName(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return "R16G16B16A16_FLOAT";
    case DXGI_FORMAT_R10G10B10A2_UNORM: return "R10G10B10A2_UNORM";
    default: return "other";
    }
}

static bool FindPrimaryOutput(ComPtr<IDXGIAdapter1>& adapterOut, ComPtr<IDXGIOutput>& outputOut) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    const HMONITOR primary = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);

    ComPtr<IDXGIAdapter1> ad;
    for (UINT i = 0; factory->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 ad_desc;
        ad->GetDesc1(&ad_desc);
        printf("adapter %u: %ls\n", i, ad_desc.Description);
        ComPtr<IDXGIOutput> out;
        for (UINT j = 0; ad->EnumOutputs(j, &out) != DXGI_ERROR_NOT_FOUND; ++j) {
            DXGI_OUTPUT_DESC od;
            out->GetDesc(&od);
            const RECT& r = od.DesktopCoordinates;
            const bool isPrimary = od.Monitor == primary;
            printf("  output %u: %ls (%ld,%ld)-(%ld,%ld)%s", j, od.DeviceName, r.left, r.top, r.right, r.bottom,
                   isPrimary ? " [primary]" : "");
            ComPtr<IDXGIOutput6> o6;
            DXGI_OUTPUT_DESC1 od1;
            if (SUCCEEDED(out.As(&o6)) && SUCCEEDED(o6->GetDesc1(&od1)))
                printf(" bpc=%u hdr=%s", od1.BitsPerColor,
                       od1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ? "on" : "off");
            printf("\n");
            if (isPrimary && !outputOut) {
                adapterOut = ad;
                outputOut = out;
            }
        }
    }
    return outputOut != nullptr;
}

static HRESULT Duplicate(IDXGIOutput* out, ID3D11Device* dev, ComPtr<IDXGIOutputDuplication>& dup) {
    ComPtr<IDXGIOutput5> o5;
    if (SUCCEEDED(out->QueryInterface(IID_PPV_ARGS(&o5)))) {
        const DXGI_FORMAT fmts[] = {DXGI_FORMAT_B8G8R8A8_UNORM};
        return o5->DuplicateOutput1(dev, 0, 1, fmts, &dup);
    }
    ComPtr<IDXGIOutput1> o1;
    HRESULT hr = out->QueryInterface(IID_PPV_ARGS(&o1));
    return SUCCEEDED(hr) ? o1->DuplicateOutput(dev, &dup) : hr;
}

static HRESULT SavePng(const wchar_t* path, UINT w, UINT h, UINT stride, BYTE* data) {
    ComPtr<IWICImagingFactory> f;
    ComPtr<IWICStream> s;
    ComPtr<IWICBitmapEncoder> e;
    ComPtr<IWICBitmapFrameEncode> fr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    if (SUCCEEDED(hr)) hr = f->CreateStream(&s);
    if (SUCCEEDED(hr)) hr = s->InitializeFromFilename(path, GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &e);
    if (SUCCEEDED(hr)) hr = e->Initialize(s.Get(), WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = e->CreateNewFrame(&fr, nullptr);
    if (SUCCEEDED(hr)) hr = fr->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = fr->SetSize(w, h);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = fr->SetPixelFormat(&fmt);
    if (SUCCEEDED(hr)) hr = fr->WritePixels(h, stride, stride * h, data);
    if (SUCCEEDED(hr)) hr = fr->Commit();
    if (SUCCEEDED(hr)) hr = e->Commit();
    return hr;
}

int main(int argc, char** argv) {
    int seconds = 10;
    wchar_t outPath[MAX_PATH] = L"capture.png";
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--out") && i + 1 < argc)
            MultiByteToWideChar(CP_ACP, 0, argv[++i], -1, outPath, MAX_PATH);
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput> output;
    if (!FindPrimaryOutput(adapter, output)) {
        printf("FAIL: primary output not found\n");
        return 1;
    }

    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   levels, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) {
        printf("FAIL: D3D11CreateDevice 0x%08lx\n", (unsigned long)hr);
        return 1;
    }

    ComPtr<IDXGIOutputDuplication> dup;
    hr = Duplicate(output.Get(), dev.Get(), dup);
    if (FAILED(hr)) {
        printf("FAIL: DuplicateOutput 0x%08lx\n", (unsigned long)hr);
        return 1;
    }
    DXGI_OUTDUPL_DESC dd;
    dup->GetDesc(&dd);
    printf("duplication: %ux%u %s rotation=%d desktopImageInSystemMemory=%d\n", dd.ModeDesc.Width,
           dd.ModeDesc.Height, FormatName(dd.ModeDesc.Format), dd.Rotation, dd.DesktopImageInSystemMemory);

    ComPtr<ID3D11Texture2D> last;  // GPU copy of the newest content frame
    unsigned content = 0, pointerOnly = 0, timeouts = 0, lost = 0;
    double acquireMsMax = 0;
    const auto t0 = Clock::now();
    while (std::chrono::duration<double>(Clock::now() - t0).count() < seconds) {
        DXGI_OUTDUPL_FRAME_INFO fi;
        ComPtr<IDXGIResource> res;
        const auto a0 = Clock::now();
        hr = dup->AcquireNextFrame(100, &fi, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            ++timeouts;
            continue;
        }
        if (hr == DXGI_ERROR_ACCESS_LOST) {
            ++lost;
            dup.Reset();
            if (FAILED(Duplicate(output.Get(), dev.Get(), dup))) Sleep(200);
            continue;
        }
        if (FAILED(hr)) {
            printf("FAIL: AcquireNextFrame 0x%08lx\n", (unsigned long)hr);
            break;
        }
        if (fi.LastPresentTime.QuadPart != 0) {
            ++content;
            ComPtr<ID3D11Texture2D> tex;
            res.As(&tex);
            if (!last) {
                D3D11_TEXTURE2D_DESC td;
                tex->GetDesc(&td);
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                td.CPUAccessFlags = 0;
                td.MiscFlags = 0;
                dev->CreateTexture2D(&td, nullptr, &last);
            }
            ctx->CopyResource(last.Get(), tex.Get());
            // The wait itself is excluded: measure from frame arrival to copy submitted.
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - a0).count();
            if (ms > acquireMsMax && content > 1) acquireMsMax = ms;
        } else {
            ++pointerOnly;
        }
        dup->ReleaseFrame();
    }
    const double secs = std::chrono::duration<double>(Clock::now() - t0).count();
    printf("stats over %.1f s: content=%u (%.1f fps) pointerOnly=%u idleTimeouts(100ms)=%u accessLost=%u\n", secs,
           content, content / secs, pointerOnly, timeouts, lost);

    if (!last) {
        printf("no content frame captured\n");
        return 2;
    }
    D3D11_TEXTURE2D_DESC td;
    last->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    dev->CreateTexture2D(&td, nullptr, &staging);
    ctx->CopyResource(staging.Get(), last.Get());
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) {
        printf("FAIL: Map\n");
        return 1;
    }
    std::vector<BYTE> pixels(static_cast<size_t>(td.Width) * td.Height * 4);
    for (UINT y = 0; y < td.Height; ++y) {
        BYTE* dst = pixels.data() + static_cast<size_t>(y) * td.Width * 4;
        memcpy(dst, static_cast<BYTE*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, td.Width * 4);
        for (UINT x = 0; x < td.Width; ++x) dst[x * 4 + 3] = 255;  // DDA alpha is undefined
    }
    ctx->Unmap(staging.Get(), 0);
    hr = SavePng(outPath, td.Width, td.Height, td.Width * 4, pixels.data());
    printf("saved %ls: %s\n", outPath, SUCCEEDED(hr) ? "ok" : "FAILED");
    CoUninitialize();
    return SUCCEEDED(hr) ? 0 : 1;
}
