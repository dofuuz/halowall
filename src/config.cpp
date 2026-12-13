#include "config.h"

#include <appmodel.h>
#include <shlobj.h>
#include <algorithm>
#include <cwchar>
#include <cwctype>

namespace {

constexpr wchar_t kSection[] = L"glow";

constexpr wchar_t kDefaultFile[] =
    L"; HaloWall settings. Changes apply as soon as the file is saved.\r\n"
    L"[glow]\r\n"
    L"; Brightness: glow strength (0-4)\r\n"
    L"brightness=1.0\r\n"
    L"; Spread: how far the glow reaches, px at 100% display scaling (10-1000)\r\n"
    L"spread=75\r\n"
    L"; Edge trim: width of the window border kept out of the light source, px at 100% display scaling (0 = off)\r\n"
    L"edge_trim=24\r\n"
    L"; Saturation: color saturation boost (0-3, 1 = as is)\r\n"
    L"saturation=1.0\r\n"
    L"; Compression: evens out bright and dark windows toward middle gray (0-6, 0 = off);\r\n"
    L";   color * (1 + 0.18 k) / (1 + k * luminance) with k = 2^compression - 1\r\n"
    L"compression=1.0\r\n"
    L"; Smoothing: how smoothly colors follow content changes, time constant in ms (0 = off)\r\n"
    L"smoothing_ms=150\r\n"
    L"; Fade: fade time in ms when a window appears or disappears (open, close, minimize; 0 = off)\r\n"
    L"fade_ms=200\r\n"
    L"; Frame rate: renders per second while something changes, at most the display's refresh rate (10-240)\r\n"
    L"frame_rate=60\r\n"
    L"; When GPU busy: while other programs keep the GPU busy (e.g. a game in a window), render at most this many\r\n"
    L";   frames per second, or pause the glow (off, 60, 30, 20, 15, pause)\r\n"
    L"gpu_busy=30\r\n"
    L"; Excluded apps: process names that never glow, comma separated (e.g. obs64.exe, vlc.exe)\r\n"
    L"excluded_apps=\r\n";

float ReadFloat(const wchar_t* path, const wchar_t* key, float fallback, float lo, float hi) {
    wchar_t buf[64]{};
    GetPrivateProfileStringW(kSection, key, L"", buf, 64, path);
    wchar_t* end = nullptr;
    const float v = wcstof(buf, &end);
    return end == buf ? fallback : std::clamp(v, lo, hi);
}

WIN32_FILE_ATTRIBUTE_DATA Attributes(const std::wstring& path) {  // zeroed if the file doesn't exist
    WIN32_FILE_ATTRIBUTE_DATA a{};
    GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a);
    return a;
}

}  // namespace

int ParseGpuBusy(const wchar_t* text, int fallback) {
    if (!_wcsicmp(text, L"off")) return kGpuBusyOff;
    if (!_wcsicmp(text, L"pause")) return kGpuBusyPause;
    wchar_t* end = nullptr;
    const long v = wcstol(text, &end, 10);
    return end == text ? fallback : std::clamp(static_cast<int>(v), 5, 240);
}

std::wstring FormatGpuBusy(int value) {
    return value == kGpuBusyOff ? L"off" : value == kGpuBusyPause ? L"pause" : std::to_wstring(value);
}

std::vector<std::wstring> ParseExclude(const wchar_t* text) {
    std::vector<std::wstring> names;
    std::wstring name;
    for (const wchar_t* s = text;; ++s) {
        if (*s == L',' || *s == 0) {
            const auto first = name.find_first_not_of(L" \t");
            if (first != std::wstring::npos) names.push_back(name.substr(first, name.find_last_not_of(L" \t") - first + 1));
            name.clear();
            if (*s == 0) return names;
        } else {
            name += *s;
        }
    }
}

std::wstring FormatExclude(const std::vector<std::wstring>& names) {
    std::wstring text;
    for (const std::wstring& n : names) text += (text.empty() ? L"" : L", ") + n;
    return text;
}

ConfigFile::~ConfigFile() {
    if (watch_ != INVALID_HANDLE_VALUE) FindCloseChangeNotification(watch_);
}

bool IsPackaged() {
    UINT32 len = 0;
    return GetCurrentPackageFullName(&len, nullptr) != APPMODEL_ERROR_NO_PACKAGE;
}

const wchar_t* EditionName() {
    return IsPackaged() ? L"Store version" : L"Portable version";
}

namespace {

std::wstring RoamingAppData(DWORD flags) {
    PWSTR p = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, flags, nullptr, &p))) dir = p;
    CoTaskMemFree(p);
    return dir;
}

}  // namespace

bool ConfigFile::Open() {
    // Packaged, AppData writes are redirected into the package's private folder. Use that folder by its real
    // path, so an outside editor ("Open settings file") and the change watch see the same file.
    const bool packaged = IsPackaged();
    const std::wstring appData = RoamingAppData(packaged ? KF_FLAG_RETURN_FILTER_REDIRECTION_TARGET : 0);
    if (appData.empty()) return false;
    dir_ = appData + L"\\HaloWall";
    path_ = dir_ + L"\\config.ini";
    CreateDirectoryW(dir_.c_str(), nullptr);

    // First packaged run: start from the portable version's settings, if any. Through the plain AppData path a
    // packaged app reads its private copy first, then the real file; ours doesn't exist yet, so this is the real one.
    if (packaged && GetFileAttributesW(path_.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const std::wstring portable = RoamingAppData(0) + L"\\HaloWall\\config.ini";
        if (_wcsicmp(portable.c_str(), path_.c_str()) != 0) CopyFileW(portable.c_str(), path_.c_str(), TRUE);
    }

    // UTF-16 with BOM, so the profile APIs read and write it as Unicode.
    HANDLE f = CreateFileW(path_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        const wchar_t bom = 0xFEFF;
        DWORD written = 0;
        WriteFile(f, &bom, sizeof bom, &written, nullptr);
        WriteFile(f, kDefaultFile, static_cast<DWORD>(wcslen(kDefaultFile) * sizeof(wchar_t)), &written, nullptr);
        CloseHandle(f);
    }
    lastWrite_ = Attributes(path_).ftLastWriteTime;
    watch_ = FindFirstChangeNotificationW(dir_.c_str(), FALSE,
                                          FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
    return true;
}

Config ConfigFile::Load() const {
    Config c;
    if (path_.empty()) return c;  // never fall back to win.ini
    const wchar_t* p = path_.c_str();
    c.fps = std::clamp(static_cast<int>(GetPrivateProfileIntW(kSection, L"frame_rate", c.fps, p)), 10, 240);
    c.intensity = ReadFloat(p, L"brightness", c.intensity, 0, 4);
    c.radius = ReadFloat(p, L"spread", c.radius, 10, 1000);
    c.inset = ReadFloat(p, L"edge_trim", c.inset, 0, 200);
    c.saturation = ReadFloat(p, L"saturation", c.saturation, 0, 3);
    c.compression = ReadFloat(p, L"compression", c.compression, 0, 6);
    c.smoothingMs = ReadFloat(p, L"smoothing_ms", c.smoothingMs, 0, 5000);
    c.fadeMs = ReadFloat(p, L"fade_ms", c.fadeMs, 0, 5000);
    wchar_t busy[32]{};
    GetPrivateProfileStringW(kSection, L"gpu_busy", L"", busy, 32, p);
    c.gpuBusy = ParseGpuBusy(busy, c.gpuBusy);

    wchar_t buf[1024]{};
    GetPrivateProfileStringW(kSection, L"excluded_apps", L"", buf, 1024, p);
    c.exclude = ParseExclude(buf);
    return c;
}

bool ConfigFile::Changed() {
    if (watch_ == INVALID_HANDLE_VALUE || WaitForSingleObject(watch_, 0) != WAIT_OBJECT_0) return false;
    FindNextChangeNotification(watch_);
    const WIN32_FILE_ATTRIBUTE_DATA a = Attributes(path_);
    if (!a.nFileSizeHigh && !a.nFileSizeLow) return false;  // an editor emptied or replaced it: the write follows
    if (CompareFileTime(&a.ftLastWriteTime, &lastWrite_) == 0) return false;  // some other file in the folder
    lastWrite_ = a.ftLastWriteTime;
    return true;
}

bool ConfigFile::Set(const wchar_t* key, const wchar_t* value) {
    return !path_.empty() && WritePrivateProfileStringW(kSection, key, value, path_.c_str());
}
