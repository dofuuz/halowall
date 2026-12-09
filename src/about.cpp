#include "about.h"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <atomic>
#include <string>
#include <thread>

#include "config.h"
#include "version.h"

namespace {

std::atomic<HWND> g_dialog{nullptr};
std::atomic<bool> g_open{false};

HRESULT CALLBACK Callback(HWND h, UINT msg, WPARAM, LPARAM l, LONG_PTR) {
    if (msg == TDN_CREATED) {
        g_dialog = h;
        SetForegroundWindow(h);
    } else if (msg == TDN_HYPERLINK_CLICKED) {
        ShellExecuteW(h, L"open", reinterpret_cast<const wchar_t*>(l), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (msg == TDN_DESTROYED) {
        g_dialog = nullptr;
    }
    return S_OK;
}

void Run() {
    const std::wstring heading = L"HaloWall " AMBI_VERSION_WSTRING;
    const std::wstring content = std::wstring(EditionName()) +
                                 L"\n\nCopyright (c) 2026 KEUM Myungchul\n"
                                 L"Released under the <a href=\"https://github.com/dofuuz/halowall/blob/main/LICENSE\">MIT License</a>."
                                 L"\n\nHomepage: <a href=\"https://github.com/dofuuz/halowall\">github.com/dofuuz/halowall</a>";

    HICON icon = nullptr;
    LoadIconWithScaleDown(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(AMBI_ICON_ID), GetSystemMetrics(SM_CXICON),
                          GetSystemMetrics(SM_CYICON), &icon);

    TASKDIALOGCONFIG cfg = {sizeof(cfg)};
    cfg.dwFlags = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW |
                  (icon ? TDF_USE_HICON_MAIN : 0);
    cfg.dwCommonButtons = TDCBF_OK_BUTTON;
    cfg.pszWindowTitle = L"About HaloWall";
    cfg.hMainIcon = icon;
    cfg.pszMainInstruction = heading.c_str();
    cfg.pszContent = content.c_str();
    cfg.pfCallback = Callback;
    TaskDialogIndirect(&cfg, nullptr, nullptr, nullptr);
    if (icon) DestroyIcon(icon);
    g_open = false;
}

}  // namespace

void ShowAbout() {
    if (g_open.exchange(true)) {
        if (HWND h = g_dialog) SetForegroundWindow(h);
        return;
    }
    std::thread(Run).detach();
}
