#pragma once
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

// Tells the monitors when their GPU is saturated (M22), e.g. by a game in a window: they lower the render rate or
// pause then. Read from PDH `\GPU Engine(*engtype_3D)\Utilization Percentage` (the counters Task Manager shows),
// every 2 s, per adapter: the busiest 3D engine, all processes summed. Busy at ≥ 95%, calm below 85%, a few samples
// in a row change the state. Us and dwm aren't left out: on a capable GPU the desktop alone stays far below (11-15%
// on an RTX 5070 Ti), and our lower rate doesn't take a GPU-bound program below the calm line. Weak GPUs (N100: the
// desktop alone near 90% in drags) are out of scope.
class GpuLoad {
public:
    GpuLoad() = default;
    ~GpuLoad() { Stop(); }
    GpuLoad(const GpuLoad&) = delete;
    GpuLoad& operator=(const GpuLoad&) = delete;

    void Start();  // no-op when running
    void Stop();   // every adapter calm again
    // Samples in a row below the calm line before a busy adapter turns calm (longer for a pause: the glow coming back
    // and going again is more visible than a rate change).
    void SetCalmSamples(int n) { calmSamples_ = n; }

    // Any thread. False while not running or without counters.
    static bool Busy(const LUID& adapter);

private:
    void Run();

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    std::atomic<int> calmSamples_ = 2;
};
