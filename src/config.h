#pragma once
#include <windows.h>
#include <string>
#include <vector>

struct Config {
    bool enabled = true;
    int fps = 60;                       // render rate while something changes
    float intensity = 1.0f;
    float radius = 140;                 // glow spread, px at 100% display scaling
    float inset = 24;                   // sampling depth inside window edges, px at 100%
    float saturation = 1.2f;
    float compression = 1.0f;           // tone compression of window colors, log2(k + 1) (0 = linear)
    float smoothingMs = 150;            // edge color smoothing time constant (0 = off)
    float fadeMs = 200;                 // fade a window's glow in/out when it appears/disappears (0 = off);
                                        // also the color smoothing time constant of moving windows
    bool contentSource = false;         // experiment (M13): source=content glows with whole window content
    std::vector<std::wstring> exclude;  // process names that never glow, e.g. L"obs64.exe"

    bool operator==(const Config&) const = default;
};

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
