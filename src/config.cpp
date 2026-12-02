#include "config.h"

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
    L"; inv_square | exp\r\n"
    L"falloff=inv_square\r\n"
    L"; how deep inside the window edge colors are sampled, px at 100%\r\n"
    L"inset=24\r\n"
    L"; color saturation boost (1 = as is)\r\n"
    L"saturation=1.2\r\n"
    L"; tone compression of bright light: light / (1 + compression * light) (0 = linear)\r\n"
    L"compression=1.0\r\n"
    L"; color smoothing time constant in ms (0 = none)\r\n"
    L"smoothing_ms=150\r\n"
    L"; fade time in ms when a window's glow appears or disappears (open, close, minimize; 0 = none)\r\n"
    L"fade_ms=200\r\n"
    L"; during Window Peek (taskbar thumbnail hover): fade = glow fades out, freeze = glow stays with held colors\r\n"
    L"peek=fade\r\n"
    L"; process names that never glow, comma separated (e.g. obs64.exe, vlc.exe)\r\n"
    L"exclude=\r\n";

float ReadFloat(const wchar_t* path, const wchar_t* key, float fallback, float lo, float hi) {
    wchar_t buf[64]{};
    GetPrivateProfileStringW(kSection, key, L"", buf, 64, path);
    wchar_t* end = nullptr;
    const float v = wcstof(buf, &end);
    return end == buf ? fallback : std::clamp(v, lo, hi);
}

FILETIME LastWrite(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a);
    return a.ftLastWriteTime;
}

}  // namespace

ConfigFile::~ConfigFile() {
    if (watch_ != INVALID_HANDLE_VALUE) FindCloseChangeNotification(watch_);
}

bool ConfigFile::Open() {
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData))) return false;
    dir_ = std::wstring(appData) + L"\\HaloWall";
    const std::wstring oldDir = std::wstring(appData) + L"\\Ambi-Lightin";  // the app's name before 0.1.0
    CoTaskMemFree(appData);
    path_ = dir_ + L"\\config.ini";
    CreateDirectoryW(dir_.c_str(), nullptr);

    // Carry settings over from the old name once; the old folder goes away if nothing else is in it.
    const std::wstring oldPath = oldDir + L"\\config.ini";
    if (GetFileAttributesW(path_.c_str()) == INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW(oldPath.c_str()) != INVALID_FILE_ATTRIBUTES && MoveFileW(oldPath.c_str(), path_.c_str()))
        RemoveDirectoryW(oldDir.c_str());

    // UTF-16 with BOM, so the profile APIs read and write it as Unicode.
    HANDLE f = CreateFileW(path_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        const wchar_t bom = 0xFEFF;
        DWORD written = 0;
        WriteFile(f, &bom, sizeof bom, &written, nullptr);
        WriteFile(f, kDefaultFile, static_cast<DWORD>(wcslen(kDefaultFile) * sizeof(wchar_t)), &written, nullptr);
        CloseHandle(f);
    }
    lastWrite_ = LastWrite(path_);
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
    c.compression = ReadFloat(p, L"compression", c.compression, 0, 10);
    c.smoothingMs = ReadFloat(p, L"smoothing_ms", c.smoothingMs, 0, 5000);
    c.fadeMs = ReadFloat(p, L"fade_ms", c.fadeMs, 0, 5000);

    wchar_t buf[1024]{};
    GetPrivateProfileStringW(kSection, L"falloff", L"inv_square", buf, 64, p);
    c.expFalloff = _wcsicmp(buf, L"exp") == 0;

    GetPrivateProfileStringW(kSection, L"peek", L"fade", buf, 64, p);
    c.peekFade = _wcsicmp(buf, L"freeze") != 0;

    GetPrivateProfileStringW(kSection, L"exclude", L"", buf, 1024, p);
    std::wstring name;
    for (const wchar_t* s = buf;; ++s) {
        if (*s == L',' || *s == 0) {
            const auto first = name.find_first_not_of(L" \t");
            if (first != std::wstring::npos) c.exclude.push_back(name.substr(first, name.find_last_not_of(L" \t") - first + 1));
            name.clear();
            if (*s == 0) break;
        } else {
            name += *s;
        }
    }
    return c;
}

bool ConfigFile::Changed() {
    if (watch_ == INVALID_HANDLE_VALUE || WaitForSingleObject(watch_, 0) != WAIT_OBJECT_0) return false;
    FindNextChangeNotification(watch_);
    const FILETIME t = LastWrite(path_);
    if (CompareFileTime(&t, &lastWrite_) == 0) return false;  // some other file in the folder
    lastWrite_ = t;
    return true;
}

void ConfigFile::Set(const wchar_t* key, const wchar_t* value) {
    if (!path_.empty()) WritePrivateProfileStringW(kSection, key, value, path_.c_str());
}
