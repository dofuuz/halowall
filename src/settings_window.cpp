#include "settings_window.h"

#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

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
    {IDC_INTENSITY, L"intensity", &Config::intensity, 0, 4, 0.05, L"%.2f"},
    {IDC_RADIUS, L"radius", &Config::radius, 10, 500, 5, L"%.0f px"},
    {IDC_INSET, L"inset", &Config::inset, 2, 100, 1, L"%.0f px"},
    {IDC_SATURATION, L"saturation", &Config::saturation, 0, 3, 0.05, L"%.2f"},
    {IDC_COMPRESSION, L"compression", &Config::compression, 0, 5, 0.1, L"%.1f"},
    {IDC_SMOOTHING, L"smoothing_ms", &Config::smoothingMs, 0, 1000, 10, L"%.0f ms"},
    {IDC_FADE, L"fade_ms", &Config::fadeMs, 0, 1000, 10, L"%.0f ms"},
};

constexpr int kFps[] = {15, 20, 30, 60, 75, 90, 120, 144, 165, 240};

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
        initial_ = draft_ = current;
        const INITCOMMONCONTROLSEX controls{sizeof controls, ICC_BAR_CLASSES};  // trackbar
        InitCommonControlsEx(&controls);
        hwnd_ = CreateDialogParamW(inst, MAKEINTRESOURCEW(IDD_SETTINGS), nullptr, DialogProc, reinterpret_cast<LPARAM>(this));
        if (!hwnd_) return;
    }
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(GetLastActivePopup(hwnd_));  // the message box, if one is open
}

bool SettingsWindow::AskClose() {
    if (!hwnd_) return true;
    const bool asking = !IsWindowEnabled(hwnd_);  // a message box is open
    if (asking || draft_ != initial_) {
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        SetForegroundWindow(GetLastActivePopup(hwnd_));
        if (asking) return false;
        const int answer = MessageBoxW(hwnd_, L"Apply the changes before closing?", L"HaloWall Settings",
                                       MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer == IDYES) {
            if (!Save()) return false;
        } else if (answer == IDNO) {
            preview_(initial_);
        } else {
            return false;
        }
    }
    Close();
    return true;
}

void SettingsWindow::Close() {
    if (hwnd_) DestroyWindow(hwnd_);
}

Config SettingsWindow::FileChanged(const Config& loaded) {
    auto merge = [&](auto field) {
        if (loaded.*field != initial_.*field) draft_.*field = loaded.*field;
    };
    merge(&Config::enabled);
    merge(&Config::fps);
    merge(&Config::expFalloff);
    merge(&Config::exclude);
    for (const Slider& s : kSliders) merge(s.field);
    initial_ = loaded;
    UpdateControls();
    return draft_;
}

void SettingsWindow::Sync(const Config& applied) {
    if (!hwnd_) return;
    draft_ = applied;
    UpdateControls();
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
        InitControls();
        UpdateControls();
        return TRUE;
    case WM_HSCROLL:
        if (l) SliderMoved(reinterpret_cast<HWND>(l));
        return TRUE;
    case WM_CLOSE:  // close button, Alt+F4
        AskClose();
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
    case IDC_ENABLED:
        draft_.enabled = IsDlgButtonChecked(hwnd_, id) == BST_CHECKED;
        Changed();
        break;
    case IDC_FALLOFF:
        if (code != CBN_SELCHANGE) break;
        draft_.expFalloff = SendMessageW(control, CB_GETCURSEL, 0, 0) == 1;
        Changed();
        break;
    case IDC_FPS:
        if (code != CBN_SELCHANGE) break;
        draft_.fps = static_cast<int>(SendMessageW(control, CB_GETITEMDATA, SendMessageW(control, CB_GETCURSEL, 0, 0), 0));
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
        d.enabled = draft_.enabled;
        d.exclude = draft_.exclude;
        draft_ = d;
        UpdateControls();
        Changed();
        break;
    }
    case IDC_APPLY:
        Save();
        break;
    case IDOK:
        if (Save()) DestroyWindow(hwnd_);
        break;
    case IDCANCEL:  // also Esc
        if (draft_ != initial_) preview_(initial_);
        DestroyWindow(hwnd_);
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
    for (const wchar_t* text : {L"Inverse square", L"Exponential"})
        SendDlgItemMessageW(hwnd_, IDC_FALLOFF, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    SendDlgItemMessageW(hwnd_, IDC_EXCLUDE, EM_LIMITTEXT, 1000, 0);  // ConfigFile::Load reads up to 1023 characters
}

void SettingsWindow::UpdateControls() {
    if (!hwnd_) return;
    updating_ = true;
    CheckDlgButton(hwnd_, IDC_ENABLED, draft_.enabled ? BST_CHECKED : BST_UNCHECKED);
    for (const Slider& s : kSliders) {
        const float v = draft_.*s.field;
        SendDlgItemMessageW(hwnd_, s.id, TBM_SETPOS, TRUE, s.ToPos(v));
        wchar_t text[32];
        swprintf_s(text, s.format, v);
        SetDlgItemTextW(hwnd_, s.id + IDC_VALUE_OFFSET, text);
    }
    SendDlgItemMessageW(hwnd_, IDC_FALLOFF, CB_SETCURSEL, draft_.expFalloff ? 1 : 0, 0);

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

    wchar_t shown[1024]{};
    GetDlgItemTextW(hwnd_, IDC_EXCLUDE, shown, 1024);
    if (ParseExclude(shown) != draft_.exclude)  // don't disturb typing
        SetDlgItemTextW(hwnd_, IDC_EXCLUDE, FormatExclude(draft_.exclude).c_str());
    EnableWindow(GetDlgItem(hwnd_, IDC_APPLY), draft_ != initial_);
    updating_ = false;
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
    EnableWindow(GetDlgItem(hwnd_, IDC_APPLY), draft_ != initial_);
    preview_(draft_);
}

bool SettingsWindow::Save() {
    bool ok = true;
    auto set = [&](const wchar_t* key, const std::wstring& value) { ok = file_->Set(key, value.c_str()) && ok; };
    if (draft_.enabled != initial_.enabled) set(L"enabled", draft_.enabled ? L"1" : L"0");
    if (draft_.fps != initial_.fps) set(L"fps", std::to_wstring(draft_.fps));
    if (draft_.expFalloff != initial_.expFalloff) set(L"falloff", draft_.expFalloff ? L"exp" : L"inv_square");
    if (draft_.exclude != initial_.exclude) set(L"exclude", FormatExclude(draft_.exclude));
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
