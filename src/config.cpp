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
    L"enabled=1\r\n"
    L"; render rate while something changes (10-240)\r\n"
    L"fps=60\r\n"
    L"; glow brightness (0-4)\r\n"
    L"intensity=1.0\r\n"
    L"; glow spread in px at 100% display scaling\r\n"
    L"radius=140\r\n"
    L"; how deep inside the window edge colors are sampled, px at 100%\r\n"
    L"inset=24\r\n"
    L"; color saturation boost (1 = as is)\r\n"
    L"saturation=1.2\r\n"
    L"; tone compression of window colors (0-6, 0 = linear): brightness is evened out toward middle gray;\r\n"
    L"; color * (1 + 0.18 k) / (1 + k * luminance) with k = 2^compression - 1\r\n"
    L"compression=1.0\r\n"
    L"; color smoothing time constant in ms (0 = none)\r\n"
    L"smoothing_ms=150\r\n"
    L"; fade time in ms when a window's glow appears or disappears (open, close, minimize; 0 = none);\r\n"
    L"; also how slowly the colors of a moving window follow it\r\n"
    L"fade_ms=200\r\n"
    L"; process names that never glow, comma separated (e.g. obs64.exe, vlc.exe)\r\n"
    L"exclude=\r\n";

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
    c.enabled = GetPrivateProfileIntW(kSection, L"enabled", 1, p) != 0;
    c.fps = std::clamp(static_cast<int>(GetPrivateProfileIntW(kSection, L"fps", c.fps, p)), 10, 240);
    c.intensity = ReadFloat(p, L"intensity", c.intensity, 0, 4);
    c.radius = ReadFloat(p, L"radius", c.radius, 10, 1000);
    c.inset = ReadFloat(p, L"inset", c.inset, 2, 200);
    c.saturation = ReadFloat(p, L"saturation", c.saturation, 0, 3);
    c.compression = ReadFloat(p, L"compression", c.compression, 0, 6);
    c.smoothingMs = ReadFloat(p, L"smoothing_ms", c.smoothingMs, 0, 5000);
    c.fadeMs = ReadFloat(p, L"fade_ms", c.fadeMs, 0, 5000);

    wchar_t buf[1024]{};
    GetPrivateProfileStringW(kSection, L"source", L"edges", buf, 64, p);  // hidden: experiment M13
    c.contentSource = _wcsicmp(buf, L"content") == 0;
    GetPrivateProfileStringW(kSection, L"exclude", L"", buf, 1024, p);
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
