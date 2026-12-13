#pragma once
#include <windows.h>
#include <string>
#include <vector>

struct Config {
    int fps = 60;                       // render rate while something changes
    int gpuBusy = 30;                   // render rate while other programs keep the GPU busy (kGpuBusy* below)
    float intensity = 1.0f;
    float radius = 75;                  // glow spread, px at 100% display scaling
    float inset = 24;                   // band along window edges left out of the colors, px at 100% (0 = none)
    float saturation = 1.0f;
    float compression = 1.0f;           // tone compression of window colors, log2(k + 1) (0 = linear)
    float smoothingMs = 150;            // window color smoothing time constant (0 = off)
    float fadeMs = 200;                 // fade a window's glow in/out when it appears/disappears (0 = off)
    std::vector<std::wstring> exclude;  // process names that never glow, e.g. L"obs64.exe"

    bool operator==(const Config&) const = default;
};

// Config::gpuBusy values besides a render rate.
constexpr int kGpuBusyOff = 0;     // no change
constexpr int kGpuBusyPause = -1;  // glow fades out, capture stops
// "off", "pause" or the rate <-> Config::gpuBusy.
int ParseGpuBusy(const wchar_t* text, int fallback);
std::wstring FormatGpuBusy(int value);

// Comma-separated list <-> process names.
std::vector<std::wstring> ParseExclude(const wchar_t* text);
std::wstring FormatExclude(const std::vector<std::wstring>& names);

// True when running from an MSIX package (Microsoft Store).
bool IsPackaged();
// L"Store version" or L"Portable version", for the tray menu and settings window.
const wchar_t* EditionName();

// %APPDATA%\HaloWall\config.ini, created with defaults and watched for edits. Packaged: the same under the
// package's private AppData folder, starting as a copy of the portable version's file if there is one.
class ConfigFile {
public:
    ConfigFile() = default;
    ConfigFile(const ConfigFile&) = delete;
    ConfigFile& operator=(const ConfigFile&) = delete;
    ~ConfigFile();

    bool Open();
    Config Load() const;
    bool Changed();  // true once per modification of the file
    bool Set(const wchar_t* key, const wchar_t* value);
    HANDLE WaitHandle() const { return watch_; }  // signaled on changes in the config folder
    const std::wstring& Path() const { return path_; }

private:
    std::wstring dir_;
    std::wstring path_;
    HANDLE watch_ = INVALID_HANDLE_VALUE;
    FILETIME lastWrite_{};
};
