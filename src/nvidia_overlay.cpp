#include "nvidia_overlay.h"

#include <shellapi.h>

#include <cstdint>
#include <cwchar>
#include <string>

#include "log.h"

// NVAPI through nvapi_QueryInterface, without the SDK. Function IDs, struct layouts and status codes are those of the
// NVAPI SDK (MIT, github.com/NVIDIA/nvapi: nvapi_interface.h, nvapi.h, nvapi_lite_common.h).
namespace {

using NvStatus = int;
constexpr NvStatus kOk = 0, kSettingNotFound = -160, kProfileNameInUse = -164, kExecutableNotFound = -166;
using Session = void*;
using Profile = void*;
using UnicodeString = uint16_t[2048];

constexpr uint32_t Version(size_t size, uint32_t ver) { return static_cast<uint32_t>(size) | ver << 16; }

struct DrsProfile {  // NVDRS_PROFILE_V1
    uint32_t version;
    UnicodeString profileName;
    uint32_t gpuSupport;
    uint32_t isPredefined, numOfApps, numOfSettings;
};
struct DrsApplication {  // NVDRS_APPLICATION_V4
    uint32_t version;
    uint32_t isPredefined;
    UnicodeString appName, userFriendlyName, launcher, fileInFolder;
    uint32_t flags;  // isMetro:1, isCommandLine:1
    UnicodeString commandLine;
};
#pragma pack(push, 4)
struct DrsSetting {  // NVDRS_SETTING_V1
    uint32_t version;
    UnicodeString settingName;
    uint32_t settingId, settingType, settingLocation, isCurrentPredefined, isPredefinedValid;
    union {
        uint32_t u32;
        uint8_t binary[4 + 4096];  // NVDRS_BINARY_SETTING
        UnicodeString wsz;
        uint64_t u64;
    } predefined, current;
};
#pragma pack(pop)
static_assert(sizeof(DrsProfile) == 4116 && sizeof(DrsApplication) == 20492 && sizeof(DrsSetting) == 12320);

// The DWORD settings the profile holds: {setting ID, value}.
constexpr struct {
    uint32_t id, value;
} kSettings[] = {
    {0x809D5F60, 0x10000000},  // undocumented (used by Special K's SKIF for the same purpose): keeps the overlay out
    {0x10A879CF, 1},           // VRR_APP_OVERRIDE (G-SYNC per application) = FORCE_OFF
};
constexpr wchar_t kExe[] = L"halowall.exe";
constexpr wchar_t kProfileName[] = L"HaloWall";

class Nvapi {
public:
    Nvapi() {
        lib_ = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib_) return;
        query_ = reinterpret_cast<Query>(GetProcAddress(lib_, "nvapi_QueryInterface"));
        if (!query_ || Call<NvStatus (*)()>(0x0150e828) != kOk) return;  // NvAPI_Initialize
        if (Call<NvStatus (*)(Session*)>(0x0694d52e, &session_) != kOk) return;  // DRS_CreateSession
        ok_ = Call<NvStatus (*)(Session)>(0x375dbd6b, session_) == kOk;          // DRS_LoadSettings
    }
    ~Nvapi() {
        if (session_) Call<NvStatus (*)(Session)>(0xdad9cff8, session_);  // DRS_DestroySession
        if (lib_) FreeLibrary(lib_);
    }
    bool Ok() const { return ok_; }

    // NVAPI_EXECUTABLE_NOT_FOUND if no profile holds the exe.
    NvStatus FindApplication(Profile* profile) {
        DrsApplication app{};
        app.version = Version(sizeof app, 4);
        return Call<NvStatus (*)(Session, const wchar_t*, Profile*, DrsApplication*)>(0xeee566b2, session_, kExe,
                                                                                        profile, &app);
    }
    NvStatus CreateProfile(Profile* profile) {
        DrsProfile p{};
        p.version = Version(sizeof p, 1);
        wcscpy_s(reinterpret_cast<wchar_t*>(p.profileName), 2048, kProfileName);
        NvStatus s = Call<NvStatus (*)(Session, DrsProfile*, Profile*)>(0xcc176068, session_, &p, profile);
        if (s == kProfileNameInUse)  // DRS_FindProfileByName
            s = Call<NvStatus (*)(Session, const wchar_t*, Profile*)>(0x7e4a9a0b, session_, kProfileName, profile);
        if (s != kOk) return s;
        DrsApplication app{};
        app.version = Version(sizeof app, 4);
        wcscpy_s(reinterpret_cast<wchar_t*>(app.appName), 2048, kExe);
        wcscpy_s(reinterpret_cast<wchar_t*>(app.userFriendlyName), 2048, kProfileName);
        return Call<NvStatus (*)(Session, Profile, DrsApplication*)>(0x4347a9de, session_, *profile, &app);
    }
    NvStatus GetSetting(Profile profile, uint32_t id, uint32_t* value) {
        DrsSetting s{};
        s.version = Version(sizeof s, 1);
        const NvStatus st =
            Call<NvStatus (*)(Session, Profile, uint32_t, DrsSetting*)>(0x73bf8338, session_, profile, id, &s);
        *value = s.current.u32;
        return st;
    }
    NvStatus SetSetting(Profile profile, uint32_t id, uint32_t value) {
        DrsSetting s{};
        s.version = Version(sizeof s, 1);
        s.settingId = id;
        s.settingType = 0;  // NVDRS_DWORD_TYPE
        s.current.u32 = value;
        return Call<NvStatus (*)(Session, Profile, DrsSetting*)>(0x577dd202, session_, profile, &s);
    }
    // Back to the driver default; a setting the profile doesn't hold counts as done.
    NvStatus DeleteSetting(Profile profile, uint32_t id) {
        const NvStatus s = Call<NvStatus (*)(Session, Profile, uint32_t)>(0xe4a26362, session_, profile, id);
        return s == kSettingNotFound ? kOk : s;
    }
    bool Has(Profile profile, uint32_t id, uint32_t value) {
        uint32_t v = 0;
        return GetSetting(profile, id, &v) == kOk && v == value;
    }
    NvStatus Save() { return Call<NvStatus (*)(Session)>(0xfcbc7e14, session_); }  // DRS_SaveSettings

private:
    using Query = void* (*)(uint32_t);
    template <class Fn, class... Args>
    NvStatus Call(uint32_t id, Args... args) {
        auto fn = reinterpret_cast<Fn>(query_(id));
        return fn ? fn(args...) : -3;  // NVAPI_NO_IMPLEMENTATION
    }

    HMODULE lib_ = nullptr;
    Query query_ = nullptr;
    Session session_ = nullptr;
    bool ok_ = false;
};

}  // namespace

std::optional<bool> NvidiaOverlayHidden() {
    Nvapi nv;
    if (!nv.Ok()) return std::nullopt;
    Profile profile = nullptr;
    if (nv.FindApplication(&profile) != kOk) return false;
    for (const auto& [id, value] : kSettings)
        if (!nv.Has(profile, id, value)) return false;
    return true;
}

bool SetNvidiaOverlayHidden(bool hide) {
    Nvapi nv;
    if (!nv.Ok()) return false;
    Profile profile = nullptr;
    NvStatus s = nv.FindApplication(&profile);
    if (s == kExecutableNotFound) {
        if (!hide) return true;  // nothing to undo
        s = nv.CreateProfile(&profile);
    }
    for (const auto& [id, value] : kSettings)
        if (s == kOk) s = hide ? nv.SetSetting(profile, id, value) : nv.DeleteSetting(profile, id);
    if (s == kOk) s = nv.Save();
    Log("nvidia overlay: %s -> status %d", hide ? "hide" : "default", s);
    return s == kOk;
}

bool SetNvidiaOverlayHiddenElevated(HWND owner, bool hide) {
    wchar_t exe[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return false;
    const std::wstring args = std::wstring(kNvidiaOverlayArg) + (hide ? L" hide" : L" default");
    SHELLEXECUTEINFOW sei{sizeof sei};
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        Log("nvidia overlay: elevated start failed (%lu)", GetLastError());
        return false;
    }
    WaitForSingleObject(sei.hProcess, 30000);
    DWORD code = 1;
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    return code == 0;
}
