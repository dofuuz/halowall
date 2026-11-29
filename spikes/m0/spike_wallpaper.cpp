// M0 spike #1: attach a window between the desktop icons and the wallpaper and render into it.
//
// usage: spike_wallpaper [--gdi] [--layered] [--seconds N]
//   default : D3D11 flip-model swap chain, animated clear color
//   --gdi   : solid GDI fill + label instead of D3D
//   --layered: add WS_EX_LAYERED (alpha 255), reportedly needed on 24H2+
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using Microsoft::WRL::ComPtr;

struct Options {
    bool d3d = true;
    bool layered = false;
    int seconds = 20;
};

static Options g_opt;
static DWORD g_mainThread;

static BOOL WINAPI OnCtrl(DWORD) {
    PostThreadMessageW(g_mainThread, WM_QUIT, 0, 0);
    return TRUE;
}

static void PrintOsBuild() {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    auto fn = reinterpret_cast<RtlGetVersionFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    OSVERSIONINFOW v{sizeof(v)};
    if (fn && fn(&v) == 0)
        printf("OS: %lu.%lu.%lu\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
}

static void DumpTree(HWND h, int depth, int maxDepth) {
    char cls[128]{};
    GetClassNameA(h, cls, sizeof cls);
    RECT r{};
    GetWindowRect(h, &r);
    printf("%*s%p %-20s vis=%d rect=(%ld,%ld)-(%ld,%ld) ex=0x%08lx\n", depth * 2, "", (void*)h, cls,
           IsWindowVisible(h), r.left, r.top, r.right, r.bottom,
           (unsigned long)GetWindowLongW(h, GWL_EXSTYLE));
    if (depth >= maxDepth) return;
    for (HWND c = GetWindow(h, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
        DumpTree(c, depth + 1, maxDepth);
}

static BOOL CALLBACK DumpShellTop(HWND h, LPARAM) {
    char cls[64]{};
    GetClassNameA(h, cls, sizeof cls);
    if (!strcmp(cls, "Progman") || !strcmp(cls, "WorkerW")) DumpTree(h, 0, 2);
    return TRUE;
}

static BOOL CALLBACK FindDefViewHost(HWND h, LPARAM lp) {
    if (FindWindowExW(h, nullptr, L"SHELLDLL_DefView", nullptr)) {
        *reinterpret_cast<HWND*>(lp) = h;
        return FALSE;
    }
    return TRUE;
}

struct Target {
    HWND parent = nullptr;
    HWND insertAfter = nullptr;
    const char* mode = "none";
};

static Target FindTarget() {
    Target t;
    HWND progman = FindWindowW(L"Progman", nullptr);
    if (!progman) return t;

    // Undocumented: asks Explorer to split the wallpaper into its own WorkerW.
    DWORD_PTR r = 0;
    SendMessageTimeoutW(progman, 0x052C, 0xD, 0x1, SMTO_NORMAL, 1000, &r);

    HWND defView = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr);
    HWND innerWorker = FindWindowExW(progman, nullptr, L"WorkerW", nullptr);
    if (defView && innerWorker) {
        // 24H2+: Progman { SHELLDLL_DefView, WorkerW }. Go right below the icons.
        t.parent = progman;
        t.insertAfter = defView;
        t.mode = "24H2+ (child of Progman, below SHELLDLL_DefView)";
        return t;
    }

    // Classic: top-level window holding SHELLDLL_DefView, followed by the wallpaper WorkerW.
    HWND host = nullptr;
    EnumWindows(FindDefViewHost, reinterpret_cast<LPARAM>(&host));
    HWND worker = host ? FindWindowExW(nullptr, host, L"WorkerW", nullptr) : nullptr;
    if (worker) {
        t.parent = worker;
        t.insertAfter = HWND_TOP;
        t.mode = "classic (child of WorkerW behind icons)";
        return t;
    }

    t.parent = progman;
    t.insertAfter = defView ? defView : HWND_BOTTOM;
    t.mode = "fallback (child of Progman)";
    return t;
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        if (!g_opt.d3d) {
            HBRUSH b = CreateSolidBrush(RGB(0, 70, 160));
            FillRect(dc, &ps.rcPaint, b);
            DeleteObject(b);
            RECT rc;
            GetClientRect(h, &rc);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            DrawTextW(dc, L"ambi-lightin M0 spike (GDI)", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        EndPaint(h, &ps);
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--gdi")) g_opt.d3d = false;
        else if (!strcmp(argv[i], "--layered")) g_opt.layered = true;
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) g_opt.seconds = atoi(argv[++i]);
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_mainThread = GetCurrentThreadId();
    SetConsoleCtrlHandler(OnCtrl, TRUE);

    PrintOsBuild();
    printf("options: %s%s, %d s\n", g_opt.d3d ? "d3d" : "gdi", g_opt.layered ? " +layered" : "", g_opt.seconds);
    printf("--- shell windows BEFORE ---\n");
    EnumWindows(DumpShellTop, 0);

    Target t = FindTarget();
    if (!t.parent) {
        printf("FAIL: Progman not found\n");
        return 1;
    }
    printf("--- shell windows AFTER 0x052C ---\n");
    EnumWindows(DumpShellTop, 0);
    printf("target mode: %s\n  parent=%p insertAfter=%p\n", t.mode, (void*)t.parent, (void*)t.insertAfter);

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"AmbiLightinSpike";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);

    // Primary monitor in physical pixels (process is per-monitor DPI aware).
    const int cx = GetSystemMetrics(SM_CXSCREEN);
    const int cy = GetSystemMetrics(SM_CYSCREEN);

    DWORD ex = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (g_opt.layered ? WS_EX_LAYERED : 0);
    HWND hwnd = CreateWindowExW(ex, wc.lpszClassName, L"ambi-lightin spike", WS_POPUP, 0, 0, cx, cy,
                                nullptr, nullptr, inst, nullptr);
    if (!hwnd) {
        printf("FAIL: CreateWindowEx %lu\n", GetLastError());
        return 1;
    }
    if (g_opt.layered) SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);

    // Docs: switch WS_POPUP -> WS_CHILD before SetParent.
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    SetWindowLongPtrW(hwnd, GWL_STYLE, (style & ~WS_POPUP) | WS_CHILD);
    if (!SetParent(hwnd, t.parent)) {
        printf("FAIL: SetParent %lu\n", GetLastError());
        return 1;
    }
    POINT o{0, 0};
    ScreenToClient(t.parent, &o);
    SetWindowPos(hwnd, t.insertAfter, o.x, o.y, cx, cy, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_FRAMECHANGED);

    printf("--- after attach (parent subtree) ---\n");
    DumpTree(t.parent, 0, 1);

    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain1> sc;
    ComPtr<ID3D11RenderTargetView> rtv;
    if (g_opt.d3d) {
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                       nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        ComPtr<IDXGIDevice> dxgiDev;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        if (SUCCEEDED(hr)) hr = dev.As(&dxgiDev);
        if (SUCCEEDED(hr)) hr = dxgiDev->GetAdapter(&adapter);
        if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = cx;
        sd.Height = cy;
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        if (SUCCEEDED(hr)) hr = factory->CreateSwapChainForHwnd(dev.Get(), hwnd, &sd, nullptr, nullptr, &sc);
        ComPtr<ID3D11Texture2D> bb;
        if (SUCCEEDED(hr)) hr = sc->GetBuffer(0, IID_PPV_ARGS(&bb));
        if (SUCCEEDED(hr)) hr = dev->CreateRenderTargetView(bb.Get(), nullptr, &rtv);
        if (FAILED(hr)) {
            printf("D3D init failed hr=0x%08lx -> falling back to GDI\n", (unsigned long)hr);
            g_opt.d3d = false;
            InvalidateRect(hwnd, nullptr, TRUE);
        } else {
            printf("D3D11 flip-discard swap chain OK (%dx%d)\n", cx, cy);
        }
    }

    printf("running %d s (Ctrl+C to stop)...\n", g_opt.seconds);
    const ULONGLONG start = GetTickCount64();
    unsigned frames = 0;
    for (bool running = true; running;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) running = false;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const ULONGLONG elapsed = GetTickCount64() - start;
        if (elapsed > static_cast<ULONGLONG>(g_opt.seconds) * 1000) break;

        if (g_opt.d3d) {
            const float s = elapsed / 1000.0f;
            const float c[4] = {0.25f + 0.25f * sinf(s), 0.25f + 0.25f * sinf(s + 2.094f),
                                0.25f + 0.25f * sinf(s + 4.189f), 1.0f};
            ID3D11RenderTargetView* rt = rtv.Get();
            ctx->OMSetRenderTargets(1, &rt, nullptr);
            ctx->ClearRenderTargetView(rt, c);
            sc->Present(1, 0);
            ++frames;
        } else {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
        }
    }
    const double secs = (GetTickCount64() - start) / 1000.0;
    if (frames) printf("presented %u frames in %.1f s (%.1f fps)\n", frames, secs, frames / secs);

    rtv.Reset();
    sc.Reset();
    DestroyWindow(hwnd);
    RedrawWindow(t.parent, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    printf("detached, done\n");
    return 0;
}
