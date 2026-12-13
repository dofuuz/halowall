#include "settings_window.h"

#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "about.h"
#include "autostart.h"
#include "nvidia_overlay.h"
#include "resource.h"
#include "version.h"

namespace {

struct Slider {
    int id;
    const wchar_t* key;  // in config.ini
    float Config::*field;
    double min, max, step;
    const wchar_t* format;  // of the value text

    int ToPos(float v) const { return static_cast<int>(std::lround(std::clamp<double>(v, min, max) / step)); }
    float ToValue(int pos) const { return static_cast<float>(pos * step); }
};

constexpr Slider kSliders[] = {
    {IDC_INTENSITY, L"brightness", &Config::intensity, 0, 4, 0.05, L"%.2f"},
    {IDC_RADIUS, L"spread", &Config::radius, 10, 500, 5, L"%.0f px"},
    {IDC_INSET, L"edge_trim", &Config::inset, 0, 100, 1, L"%.0f px"},
    {IDC_SATURATION, L"saturation", &Config::saturation, 0, 3, 0.05, L"%.2f"},
    {IDC_COMPRESSION, L"compression", &Config::compression, 0, 6, 0.1, L"%.1f"},
    {IDC_SMOOTHING, L"smoothing_ms", &Config::smoothingMs, 0, 1000, 10, L"%.0f ms"},
    {IDC_FADE, L"fade_ms", &Config::fadeMs, 0, 1000, 10, L"%.0f ms"},
};

constexpr int kFps[] = {15, 20, 30, 60, 75, 90, 120, 144, 165, 240};
constexpr int kGpuBusy[] = {kGpuBusyOff, 60, 30, 20, 15, kGpuBusyPause};  // in order of strength

// Edits are written once they pause this long (a dragged slider would write on every step).
constexpr UINT_PTR kSaveTimer = 1;
constexpr UINT kSaveDelayMs = 300;

std::wstring Number(float v) {
    wchar_t buf[32];
    swprintf_s(buf, L"%g", v);
    return buf;
}

}  // namespace

void SettingsWindow::Open(HINSTANCE inst, ConfigFile& file, const Config& current, Preview preview) {
    if (!hwnd_) {
        file_ = &file;
        preview_ = std::move(preview);
        opened_ = initial_ = draft_ = current;
        const INITCOMMONCONTROLSEX controls{sizeof controls, ICC_BAR_CLASSES};  // trackbar
        InitCommonControlsEx(&controls);
        hwnd_ = CreateDialogParamW(inst, MAKEINTRESOURCEW(IDD_SETTINGS), nullptr, DialogProc, reinterpret_cast<LPARAM>(this));
        if (!hwnd_) return;
    }
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(GetLastActivePopup(hwnd_));  // the message box, if one is open
}

bool SettingsWindow::TryClose() {
    if (!hwnd_) return true;
    if (!IsWindowEnabled(hwnd_)) {  // a message box is open
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        SetForegroundWindow(GetLastActivePopup(hwnd_));
        return false;
    }
    Close();
    return true;
}

void SettingsWindow::Close() {
    if (!hwnd_) return;
    KillTimer(hwnd_, kSaveTimer);
    if (draft_ != initial_) Save();
    DestroyWindow(hwnd_);
}

Config SettingsWindow::FileChanged(const Config& loaded) {
    auto merge = [&](auto field) {
        if (loaded.*field != initial_.*field) draft_.*field = loaded.*field;
    };
    merge(&Config::fps);
    merge(&Config::gpuBusy);
    merge(&Config::exclude);
    for (const Slider& s : kSliders) merge(s.field);
    initial_ = loaded;
    UpdateControls();
    return draft_;
}

INT_PTR CALLBACK SettingsWindow::DialogProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_INITDIALOG) {
        SetWindowLongPtrW(h, DWLP_USER, l);
        reinterpret_cast<SettingsWindow*>(l)->hwnd_ = h;
    }
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(h, DWLP_USER));
    return self ? self->Handle(m, w, l) : FALSE;
}

INT_PTR SettingsWindow::Handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_INITDIALOG:
        SetWindowTextW(hwnd_, (std::wstring(L"HaloWall Settings (") + EditionName() + L")").c_str());
        InitControls();
        UpdateControls();
        UpdateAutostart();
        UpdateNvidiaOverlay();
        return TRUE;
    case WM_HSCROLL:
        if (l) SliderMoved(reinterpret_cast<HWND>(l));
        return TRUE;
    case WM_ACTIVATE:  // may have been changed in Windows Settings meanwhile
        if (LOWORD(w) != WA_INACTIVE) UpdateAutostart();
        return FALSE;
    case WM_CTLCOLORSTATIC:  // the version line in gray
        if (GetDlgCtrlID(reinterpret_cast<HWND>(l)) != IDC_VERSION) return FALSE;
        SetTextColor(reinterpret_cast<HDC>(w), GetSysColor(COLOR_GRAYTEXT));
        SetBkMode(reinterpret_cast<HDC>(w), TRANSPARENT);
        return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_BTNFACE));
    case WM_TIMER:
        if (w == kSaveTimer) {
            KillTimer(hwnd_, kSaveTimer);
            Save();
        }
        return TRUE;
    case WM_CLOSE:  // close button, Alt+F4
        Close();
        return TRUE;
    case WM_NCDESTROY:
        hwnd_ = nullptr;
        return FALSE;
    case WM_COMMAND:
        break;
    default:
        return FALSE;
    }

    const int id = LOWORD(w), code = HIWORD(w);
    const HWND control = reinterpret_cast<HWND>(l);
    switch (id) {
    case IDC_AUTOSTART:  // applies at once, not with OK / Apply
        ToggleAutostart(hwnd_);
        UpdateAutostart();
        break;
    case IDC_NVIDIA_OVERLAY:  // UAC prompt; the driver profile is shared by all users
        if (IsPackaged()) {   // no elevation from the Store version (Store policy): only says how
            MessageBoxW(hwnd_,
                        L"The Store version can't change NVIDIA driver settings: that needs administrator rights.\n\n"
                        L"Download the portable version from github.com/dofuuz/halowall/releases and run it once "
                        L"from a terminal opened as administrator:\n"
                        L"    halowall.exe --nvidia-overlay hide\n"
                        L"(\"default\" in place of \"hide\" undoes it). It applies to every copy of HaloWall, this "
                        L"Store version included.",
                        L"HaloWall", MB_ICONINFORMATION);
            break;
        }
        SetNvidiaOverlayHiddenElevated(hwnd_, IsDlgButtonChecked(hwnd_, id) != BST_CHECKED);
        UpdateNvidiaOverlay();
        break;
    case IDC_FPS:
        if (code != CBN_SELCHANGE) break;
        draft_.fps = static_cast<int>(SendMessageW(control, CB_GETITEMDATA, SendMessageW(control, CB_GETCURSEL, 0, 0), 0));
        Changed();
        break;
    case IDC_GPU_BUSY:
        if (code != CBN_SELCHANGE) break;
        draft_.gpuBusy =
            static_cast<int>(SendMessageW(control, CB_GETITEMDATA, SendMessageW(control, CB_GETCURSEL, 0, 0), 0));
        Changed();
        break;
    case IDC_EXCLUDE: {
        if (code != EN_CHANGE || updating_) break;
        wchar_t text[1024]{};
        GetDlgItemTextW(hwnd_, id, text, 1024);
        draft_.exclude = ParseExclude(text);
        Changed();
        break;
    }
    case IDC_DEFAULTS: {
        Config d;
        d.exclude = draft_.exclude;
        draft_ = d;
        UpdateControls();
        Changed();
        break;
    }
    case IDC_ABOUT:
        ShowAbout();
        break;
    case IDC_REVERT:
        draft_ = opened_;
        UpdateControls();
        Changed();
        break;
    case IDCANCEL:  // Esc (Enter, IDOK, does nothing)
        Close();
        break;
    default:
        return FALSE;
    }
    return TRUE;
}

void SettingsWindow::InitControls() {
    for (const auto& [metric, which] : {std::pair{SM_CXICON, ICON_BIG}, std::pair{SM_CXSMICON, ICON_SMALL}}) {
        const int px = GetSystemMetrics(metric);
        SendMessageW(hwnd_, WM_SETICON, which,
                     reinterpret_cast<LPARAM>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(AMBI_ICON_ID),
                                                         IMAGE_ICON, px, px, LR_SHARED)));
    }
    for (const Slider& s : kSliders) {
        SendDlgItemMessageW(hwnd_, s.id, TBM_SETRANGEMIN, FALSE, s.ToPos(static_cast<float>(s.min)));
        SendDlgItemMessageW(hwnd_, s.id, TBM_SETRANGEMAX, FALSE, s.ToPos(static_cast<float>(s.max)));
        SendDlgItemMessageW(hwnd_, s.id, TBM_SETPAGESIZE, 0, 10);
    }
    SetDlgItemTextW(hwnd_, IDC_VERSION, L"HaloWall " AMBI_VERSION_WSTRING);
    SendDlgItemMessageW(hwnd_, IDC_EXCLUDE, EM_LIMITTEXT, 1000, 0);  // ConfigFile::Load reads up to 1023 characters
}

void SettingsWindow::UpdateControls() {
    if (!hwnd_) return;
    updating_ = true;
    for (const Slider& s : kSliders) {
        const float v = draft_.*s.field;
        SendDlgItemMessageW(hwnd_, s.id, TBM_SETPOS, TRUE, s.ToPos(v));
        wchar_t text[32];
        swprintf_s(text, s.format, v);
        SetDlgItemTextW(hwnd_, s.id + IDC_VALUE_OFFSET, text);
    }
    // The usual rates, plus the configured one if it is none of them.
    std::vector<int> rates(std::begin(kFps), std::end(kFps));
    if (std::find(rates.begin(), rates.end(), draft_.fps) == rates.end()) rates.push_back(draft_.fps);
    std::sort(rates.begin(), rates.end());
    SendDlgItemMessageW(hwnd_, IDC_FPS, CB_RESETCONTENT, 0, 0);
    for (int fps : rates) {
        const std::wstring text = std::to_wstring(fps) + L" fps";
        const LRESULT i = SendDlgItemMessageW(hwnd_, IDC_FPS, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
        SendDlgItemMessageW(hwnd_, IDC_FPS, CB_SETITEMDATA, i, fps);
        if (fps == draft_.fps) SendDlgItemMessageW(hwnd_, IDC_FPS, CB_SETCURSEL, i, 0);
    }
    std::vector<int> busy(std::begin(kGpuBusy), std::end(kGpuBusy));
    if (std::find(busy.begin(), busy.end(), draft_.gpuBusy) == busy.end()) busy.insert(busy.end() - 1, draft_.gpuBusy);
    SendDlgItemMessageW(hwnd_, IDC_GPU_BUSY, CB_RESETCONTENT, 0, 0);
    for (int v : busy) {
        const std::wstring text = v == kGpuBusyOff     ? L"No change"
                                  : v == kGpuBusyPause ? L"Pause"
                                                       : std::to_wstring(v) + L" fps";
        const LRESULT i = SendDlgItemMessageW(hwnd_, IDC_GPU_BUSY, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
        SendDlgItemMessageW(hwnd_, IDC_GPU_BUSY, CB_SETITEMDATA, i, v);
        if (v == draft_.gpuBusy) SendDlgItemMessageW(hwnd_, IDC_GPU_BUSY, CB_SETCURSEL, i, 0);
    }

    wchar_t shown[1024]{};
    GetDlgItemTextW(hwnd_, IDC_EXCLUDE, shown, 1024);
    if (ParseExclude(shown) != draft_.exclude)  // don't disturb typing
        SetDlgItemTextW(hwnd_, IDC_EXCLUDE, FormatExclude(draft_.exclude).c_str());
    EnableWindow(GetDlgItem(hwnd_, IDC_REVERT), draft_ != opened_);
    updating_ = false;
}

void SettingsWindow::UpdateAutostart() {
    const AutostartState state = GetAutostart();
    CheckDlgButton(hwnd_, IDC_AUTOSTART, state.on ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(hwnd_, IDC_AUTOSTART), !state.locked);
    SetDlgItemTextW(hwnd_, IDC_AUTOSTART, !state.other ? L"Start with &Windows"
                                          : state.on   ? L"Start with &Windows (also set for another HaloWall copy)"
                                                       : L"Start with &Windows (set for another HaloWall copy)");
}

void SettingsWindow::UpdateNvidiaOverlay() {
    const std::optional<bool> hidden = NvidiaOverlayHidden();
    EnableWindow(GetDlgItem(hwnd_, IDC_NVIDIA_OVERLAY), hidden.has_value());
    SetDlgItemTextW(hwnd_, IDC_NVIDIA_OVERLAY, !hidden      ? L"&NVIDIA: no overlay, no G-SYNC (NVIDIA driver not found)"
                                               : IsPackaged() ? L"&NVIDIA: no overlay, no G-SYNC (set with the portable version)"
                                                              : L"&NVIDIA: no overlay, no G-SYNC");
    CheckDlgButton(hwnd_, IDC_NVIDIA_OVERLAY, hidden.value_or(false) ? BST_CHECKED : BST_UNCHECKED);
}

void SettingsWindow::SliderMoved(HWND slider) {
    const int id = GetDlgCtrlID(slider);
    for (const Slider& s : kSliders) {
        if (s.id != id) continue;
        const int pos = static_cast<int>(SendMessageW(slider, TBM_GETPOS, 0, 0));
        if (pos == s.ToPos(draft_.*s.field)) return;  // also a click without moving: keep the exact value
        draft_.*s.field = s.ToValue(pos);
        wchar_t text[32];
        swprintf_s(text, s.format, draft_.*s.field);
        SetDlgItemTextW(hwnd_, id + IDC_VALUE_OFFSET, text);
        Changed();
    }
}

void SettingsWindow::Changed() {
    EnableWindow(GetDlgItem(hwnd_, IDC_REVERT), draft_ != opened_);
    preview_(draft_);
    SetTimer(hwnd_, kSaveTimer, kSaveDelayMs, nullptr);  // restarts the wait
}

bool SettingsWindow::Save() {
    bool ok = true;
    auto set = [&](const wchar_t* key, const std::wstring& value) { ok = file_->Set(key, value.c_str()) && ok; };
    if (draft_.fps != initial_.fps) set(L"frame_rate", std::to_wstring(draft_.fps));
    if (draft_.gpuBusy != initial_.gpuBusy) set(L"gpu_busy", FormatGpuBusy(draft_.gpuBusy));
    if (draft_.exclude != initial_.exclude) set(L"excluded_apps", FormatExclude(draft_.exclude));
    for (const Slider& s : kSliders)
        if (draft_.*s.field != initial_.*s.field) set(s.key, Number(draft_.*s.field));
    if (!ok) {
        MessageBoxW(hwnd_, (L"Could not write " + file_->Path()).c_str(), L"HaloWall", MB_ICONERROR);
        return false;
    }
    initial_ = draft_ = file_->Load();  // what the file watcher will report: no change for FileChanged
    UpdateControls();
    preview_(draft_);
    return true;
}
