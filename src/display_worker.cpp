#include "display_worker.h"

#include <psapi.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "log.h"

namespace {

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::duration<double, std::milli>;

// Our own wallpaper shows up in the capture too; only changes inside windows matter.
bool DirtyTouchesWindows(const std::vector<RECT>& dirty, const WindowTracker::Slots& slots) {
    RECT overlap;
    for (const RECT& d : dirty)
        for (const WindowSlot& s : slots)
            if (s.hwnd && IntersectRect(&overlap, &d, &s.rect)) return true;
    return false;
}

}  // namespace

DisplayWorker::DisplayWorker(int index, HMONITOR monitor, const Config& config, bool enabled, bool suspended)
    : index_(index), monitor_(monitor), enabled_(enabled), suspended_(suspended), newConfig_(config) {
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    thread_ = std::thread(&DisplayWorker::Run, this);
}

DisplayWorker::~DisplayWorker() {
    stop_ = true;
    SetEvent(wake_);
    if (thread_.joinable()) thread_.join();
    CloseHandle(wake_);
}

void DisplayWorker::SetConfig(const Config& config) {
    {
        std::lock_guard lock(configMutex_);
        newConfig_ = config;
    }
    ++configVersion_;
    SetEvent(wake_);
}

void DisplayWorker::SetState(bool enabled, bool suspended) {
    enabled_ = enabled;
    suspended_ = suspended;
    SetEvent(wake_);
}

void DisplayWorker::RequestRebuild() {
    rebuild_ = true;
    SetEvent(wake_);
}

void DisplayWorker::Wait(DWORD ms) {
    // Also wakes for messages: the wallpaper window belongs to this thread.
    MsgWaitForMultipleObjects(1, &wake_, FALSE, ms, QS_ALLINPUT);
}

bool DisplayWorker::Build() {
    if (!capture_.Init(monitor_)) {
        Log("[%d] build: no D3D11 device / output for this monitor", index_);
        capture_ = DesktopCapture{};
        return false;
    }
    output_ = capture_.OutputRect();
    if (!host_.Attach(output_)) {
        Log("[%d] build: could not attach to the desktop wallpaper layer", index_);
        capture_ = DesktopCapture{};
        return false;
    }
    if (!renderer_.Init(capture_.Device(), capture_.Context(), host_.Window(), output_)) {
        Log("[%d] build: renderer init failed", index_);
        Teardown();
        return false;
    }
    renderer_.EnableProfiling(LogEnabled());
    shown_ = enabled_;
    host_.Show(shown_);

    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(monitor_, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    dpiScale_ = dpiX / 96.0f;
    tracker_ = WindowTracker{};  // new atlas: every slot starts fresh
    ApplyConfig();
    desktopHidden_ = false;
    forceUpload_ = true;
    Log("[%d] built: %s, output %ld,%ld %ldx%ld, dpi scale %.2f", index_, host_.Mode(), output_.left, output_.top,
        output_.right - output_.left, output_.bottom - output_.top, dpiScale_);
    return true;
}

void DisplayWorker::Teardown() {
    renderer_.Shutdown();
    renderer_ = Renderer{};
    host_.Detach();
    capture_ = DesktopCapture{};
    built_ = false;
}

void DisplayWorker::ApplyConfig() {
    glow_.radius = config_.radius * dpiScale_;
    glow_.inset = config_.inset * dpiScale_;
    glow_.intensity = config_.intensity;
    glow_.saturation = config_.saturation;
    glow_.compression = config_.compression;
    glow_.expFalloff = config_.expFalloff;
    const double frameMs = 1000.0 / config_.fps;
    auto alpha = [&](double tauMs) { return tauMs > 0 ? static_cast<float>(1.0 - std::exp(-frameMs / tauMs)) : 1.0f; };
    glow_.emaAlpha = alpha(config_.smoothingMs);
    const double dragTau = std::max(config_.smoothingMs, config_.dragSmoothingMs);
    glow_.emaAlphaMoving = alpha(dragTau);
    glow_.movingHoldMs = static_cast<unsigned>(glow_.settleMs + 5 * dragTau);  // until the catch-up has converged
    tracker_.SetExclude(config_.exclude);
    restyle_ = true;
    forceUpload_ = true;  // edge samples depend on settings (inset), and are only taken from new frames
}

void DisplayWorker::Run() {
    const auto start = Clock::now();
    auto lastRender = start - std::chrono::seconds(1);
    auto settleUntil = start;
    auto lastStats = start;
    auto nextBuild = start;
    bool haveFrame = false;    // the renderer holds a desktop frame
    bool pending = false;      // the glow is out of date
    bool probeWanted = false;  // window content may have changed; ask the GPU
    bool resampleAfterMove = false;  // a window moved: sample the first frame after it has settled
    auto lastMove = start;
    unsigned content = 0, uploads = 0, probes = 0, probeHits = 0, renders = 0;
    std::vector<RECT> dirty;

    // Render now, then keep rendering for a while so the color smoothing converges
    // (after moves: until the window has settled and the drag smoothing has caught up).
    auto invalidate = [&](bool moved) {
        pending = true;
        const double ms = moved ? glow_.settleMs + 5.0 * std::max(config_.smoothingMs, config_.dragSmoothingMs)
                                : 5.0 * config_.smoothingMs;
        settleUntil = std::max(settleUntil, Clock::now() + std::chrono::duration_cast<Clock::duration>(Ms(ms)));
    };

    while (!stop_) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        auto now = Clock::now();

        if (const unsigned v = configVersion_; v != seenConfigVersion_) {
            {
                std::lock_guard lock(configMutex_);
                config_ = newConfig_;
            }
            seenConfigVersion_ = v;
            ApplyConfig();
        }

        const bool enabled = enabled_;
        if (enabled != shown_) {
            shown_ = enabled;
            if (built_) host_.Show(enabled);
            forceUpload_ = true;
        }

        // (Re)build: after Explorer restarts, a lost device, or when the wallpaper window died with Explorer.
        const bool rebuild = rebuild_.exchange(false);
        if (built_ && (rebuild || !IsWindow(host_.Window()))) {
            Log("[%d] rebuilding: %s", index_, rebuild ? "shell or device reset" : "wallpaper window lost");
            Teardown();
            nextBuild = now;
        }
        if (!built_) {
            if (now >= nextBuild) {
                built_ = Build();
                nextBuild = now + std::chrono::seconds(1);
                haveFrame = pending = probeWanted = false;
            }
            if (!built_) {
                Wait(250);
                continue;
            }
        }

        if (!enabled || suspended_) {
            capture_.ResetDuplication();
            forceUpload_ = true;
            Wait(500);
            continue;
        }

        // Nothing of this monitor's desktop visible (maximized/fullscreen apps): capture stays off; just watch the windows.
        if (desktopHidden_) {
            tracker_.Update(output_);
            if (!tracker_.DesktopVisible(output_)) {
                Wait(250);
                continue;
            }
            desktopHidden_ = false;
            forceUpload_ = true;
            Log("[%d] desktop visible again: resuming", index_);
        }

        if (restyle_) {  // new settings: re-render the frame we have
            restyle_ = false;
            if (haveFrame) invalidate(false);
        }

        if (!capture_.HasDuplication() && !capture_.Duplicate()) {
            forceUpload_ = true;
            Wait(500);
            continue;
        }

        // Samples taken while a window moved were skipped; take a clean one once it has settled.
        if (resampleAfterMove && now - lastMove >= std::chrono::milliseconds(glow_.settleMs)) {
            resampleAfterMove = false;
            forceUpload_ = true;
        }

        // Wait for a new desktop frame, but not past the next render slot or a probe result.
        const Ms interval(1000.0 / config_.fps);
        UINT timeout = 100;
        if (renderer_.ProbePending()) {
            timeout = 1;
        } else if (haveFrame && (pending || now < settleUntil)) {
            const double left = (interval - (now - lastRender)).count();
            timeout = left > 0 ? static_cast<UINT>(std::ceil(left)) : 0;
        }

        if (capture_.Acquire(timeout, dirty) == DesktopCapture::Result::Content) {
            ++content;
            const bool moved = tracker_.Update(output_);
            if (moved) {
                lastMove = Clock::now();
                resampleAfterMove = true;
            }
            if (moved && !tracker_.DesktopVisible(output_)) {
                desktopHidden_ = true;
                capture_.ResetDuplication();
                Log("[%d] desktop covered: pausing capture", index_);
                continue;
            }
            if (moved || forceUpload_) {
                renderer_.UploadFrame(capture_.Frame(), tracker_.Get(), glow_);
                haveFrame = true;
                forceUpload_ = false;
                invalidate(moved);
                ++uploads;
            } else if (DirtyTouchesWindows(dirty, tracker_.Get())) {
                // Dirty rects also cover our own wallpaper, so they only say "maybe".
                renderer_.UploadFrame(capture_.Frame(), tracker_.Get(), glow_);
                haveFrame = probeWanted = true;
                ++uploads;
            }
        } else if (!capture_.HasDuplication()) {
            forceUpload_ = true;  // lost (mode change, secure desktop); recreated next iteration
        }
        capture_.Release();

        if (const auto changed = renderer_.PollProbe()) {
            ++probes;
            if (*changed) {
                ++probeHits;
                invalidate(false);
            }
        }
        if (probeWanted && !renderer_.ProbePending()) {
            renderer_.Probe();
            probeWanted = false;
        }

        now = Clock::now();
        if (haveFrame && (pending || now < settleUntil) && now - lastRender >= interval) {
            renderer_.Render(tracker_.Get(), glow_);
            const HRESULT hr = renderer_.Present();
            if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) rebuild_ = true;
            tracker_.MarkRendered();
            lastRender = now;
            pending = false;
            ++renders;
        }

        if (LogEnabled() && now - lastStats >= std::chrono::seconds(2)) {
            const GpuTimeStats up = renderer_.TakeUploadTimes();
            const GpuTimeStats rd = renderer_.TakeRenderTimes();
            const SampleDiagStats sd = renderer_.TakeSampleDiag();
            if (sd.movedPairs)
                Log("[%d] samples: moved %u (changed %u, max diff %.1f) | still %u (changed %u)", index_, sd.movedPairs,
                    sd.movedChanged, sd.movedMaxDiff, sd.stillPairs, sd.stillChanged);
            PROCESS_MEMORY_COUNTERS_EX mem{};
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof mem);
            Log("[%d] 2s: content=%u uploads=%u probes=%u hits=%u renders=%u windows=%d | gpu upload %.3f/%.3f "
                "render %.3f/%.3f ms (avg/max) | process mem ws %.1f private %.1f MB",
                index_, content, uploads, probes, probeHits, renders, tracker_.Count(), up.avgMs, up.maxMs, rd.avgMs,
                rd.maxMs, mem.WorkingSetSize / 1048576.0, mem.PrivateUsage / 1048576.0);
            content = uploads = probes = probeHits = renders = 0;
            lastStats = now;
        }
    }
    Teardown();
}
