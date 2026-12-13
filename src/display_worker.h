#pragma once
#include <windows.h>
#include <atomic>
#include <mutex>
#include <thread>

#include "config.h"
#include "desktop_capture.h"
#include "renderer.h"
#include "wallpaper_host.h"
#include "window_tracker.h"

// Debug flag --bench (cost split measurements): capture = Desktop Duplication only (frames acquired and released, no
// upload, render or present); nopresent = everything but the present (the GPU work is flushed instead).
enum class BenchMode { Normal, CaptureOnly, NoPresent };
extern BenchMode g_benchMode;
extern int g_benchFps;  // debug flag --fps: overrides frame_rate when > 0

// One monitor: its own thread, D3D11 device (on the adapter driving the monitor), Desktop Duplication,
// wallpaper window and renderer. Monitors run independently: an idle one sleeps in AcquireNextFrame,
// a busy one never delays another. Windows glow only on the monitors they are on.
class DisplayWorker {
public:
    DisplayWorker(int index, HMONITOR monitor, const Config& config, bool suspended);
    ~DisplayWorker();  // stops the thread and tears everything down
    DisplayWorker(const DisplayWorker&) = delete;
    DisplayWorker& operator=(const DisplayWorker&) = delete;

    // Called from the main thread.
    void SetConfig(const Config& config);
    void SetSuspended(bool suspended);  // locked or display off: capture released
    void RequestRebuild();              // e.g. Explorer restarted

private:
    void Run();
    bool Build();
    void Teardown();
    void ApplyConfig();
    void Wait(DWORD ms);
    void WaitPrecise(double ms);  // not rounded to the 15.6 ms system timer tick

    const int index_;
    const HMONITOR monitor_;
    HANDLE timer_ = nullptr;
    HANDLE wake_ = nullptr;  // auto-reset: state or config changed, or stop
    std::atomic<bool> stop_{false};
    std::atomic<bool> suspended_;
    std::atomic<bool> rebuild_{false};
    std::mutex configMutex_;
    Config newConfig_;               // guarded by configMutex_
    std::atomic<unsigned> configVersion_{1};

    // Worker thread only.
    Config config_;
    unsigned seenConfigVersion_ = 0;
    WallpaperHost host_;
    DesktopCapture capture_;
    Renderer renderer_;
    WindowTracker tracker_;
    GlowSettings glow_;
    RECT output_{};
    float dpiScale_ = 1;
    bool built_ = false;
    bool desktopHidden_ = false; // windows cover the whole monitor: capture is stopped
    bool forceUpload_ = true;    // treat the next frame as changed
    bool restyle_ = false;       // settings changed: re-render even without a new frame
    bool peek_ = false;          // Window Peek or Snap Layouts open (or just closed): colors frozen
    bool gpuBusy_ = false;       // other programs keep this monitor's GPU busy (GpuLoad)
    bool gpuPause_ = false;      // ... and gpu_busy=pause: the glow fades out
    bool gpuAsleep_ = false;     // faded out: capture stopped until the GPU is calm

    std::thread thread_;  // last: starts once everything above is initialized
};
