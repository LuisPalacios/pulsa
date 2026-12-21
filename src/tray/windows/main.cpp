// pulsa-tray on Windows: a thin Win32 layer over the tray controller (design, section 4.2).
//
// - Shell_NotifyIcon version 4 on a hidden top-level window, identified by window and identifier.
// - The icon is added again when Explorer broadcasts TaskbarCreated.
// - The panel stays open across site actions and follows the controller while visible.
// - The controller calls the presenter on the core's thread: it stores the view and posts a message,
//   and the window applies it on the UI thread.
// - "Settings" starts pulsa-settings.exe from the tray's own folder and reloads the configuration
//   when it ends; the two share the configuration files and nothing else.
//
// Pulsa's headers come first: the shell's headers define `interface` as a macro, which would rewrite
// a member of the core's network state.
#include "pulsa/paths.hpp"
#include "pulsa/tray.hpp"
#include "pulsa/version.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "panel.hpp"
#include <commctrl.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using pulsa::tray::IconState;
namespace ui = pulsa::tray::windows;

constexpr wchar_t kClassName[] = L"PulsaTray";
constexpr wchar_t kMutexName[] = L"Local\\PulsaTray";
constexpr UINT kIconId = 1;
constexpr UINT_PTR kAnimationTimer = 1;
constexpr UINT kMsgTray = WM_APP + 1;  // the icon's callback message
constexpr UINT kMsgView = WM_APP + 2;  // the controller has a new view
constexpr UINT kMsgSettingsEnded = WM_APP + 3;

struct App {
    HWND hwnd = nullptr;
    UINT taskbar_created = 0;
    std::array<std::array<HICON, pulsa::tray::kIconFrames>, 4> icons{};
    unsigned frame = 0;
    int icon_size = 0;
    bool icon_added = false;
    IconState shown_icon = IconState::unknown;
    std::wstring shown_tip = L"Pulsa";

    std::mutex pending_mutex;
    std::optional<pulsa::tray::View> pending;  // written on the core's thread, read on the UI thread

    std::filesystem::path folder;
    HANDLE settings = nullptr;       // the settings program while it runs
    HANDLE settings_wait = nullptr;  // the wait that posts kMsgSettingsEnded

    std::unique_ptr<pulsa::Network> network;
    std::unique_ptr<pulsa::tray::TrayController> controller;
};

App g;

std::wstring widen(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

// --- icons, drawn at the size the taskbar asks for ---------------------------------

HICON make_icon(IconState state, int size, unsigned frame) {
    BITMAPV5HEADER header{};
    header.bV5Size = sizeof(header);
    header.bV5Width = size;
    header.bV5Height = -size;
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5RedMask = 0x00FF0000;
    header.bV5GreenMask = 0x0000FF00;
    header.bV5BlueMask = 0x000000FF;
    header.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP colour = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (colour == nullptr || bits == nullptr) {
        return nullptr;
    }
    // The shared renderer supplies straight ARGB. Windows uses premultiplied BGRA.
    const auto pixels = pulsa::tray::render_argb(state, size, frame);
    auto* out = static_cast<std::uint8_t*>(bits);
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        auto premultiply = [alpha = pixels[i]](unsigned channel) {
            return static_cast<std::uint8_t>((channel * alpha + 127) / 255);
        };
        out[i] = premultiply(pixels[i + 3]);
        out[i + 1] = premultiply(pixels[i + 2]);
        out[i + 2] = premultiply(pixels[i + 1]);
        out[i + 3] = pixels[i];
    }

    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO info{};
    info.fIcon = TRUE;
    info.hbmMask = mask;
    info.hbmColor = colour;
    HICON icon = CreateIconIndirect(&info);
    DeleteObject(mask);
    DeleteObject(colour);
    return icon;
}

void destroy_icons() {
    for (auto& frames : g.icons) {
        for (HICON& icon : frames) {
            if (icon != nullptr) {
                DestroyIcon(icon);
                icon = nullptr;
            }
        }
    }
}

void rebuild_icons(int size) {
    destroy_icons();
    for (std::size_t i = 0; i < g.icons.size(); ++i) {
        const auto state = static_cast<IconState>(i);
        const auto count = state == IconState::busy ? pulsa::tray::kIconFrames : 1U;
        for (unsigned frame = 0; frame < count; ++frame) {
            g.icons[i][frame] = make_icon(state, size, frame);
        }
    }
    g.icon_size = size;
}

// --- the notification icon -----------------------------------------------------------

NOTIFYICONDATAW icon_data(UINT flags) {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = g.hwnd;
    data.uID = kIconId;
    data.uFlags = flags;
    data.uCallbackMessage = kMsgTray;
    data.hIcon = g.icons[static_cast<std::size_t>(g.shown_icon)][g.frame];
    lstrcpynW(data.szTip, g.shown_tip.c_str(), ARRAYSIZE(data.szTip));
    return data;
}

bool icon_rect(RECT& rect) {
    NOTIFYICONIDENTIFIER id{};
    id.cbSize = sizeof(id);
    id.hWnd = g.hwnd;
    id.uID = kIconId;
    return SUCCEEDED(Shell_NotifyIconGetRect(&id, &rect));
}

UINT monitor_dpi(HMONITOR monitor) {
    UINT x = 0;
    UINT y = 0;
    return SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y)) ? x : GetDpiForSystem();
}

// The small-icon size of the monitor that holds the icon: 16 at 100 %, 24 at 150 %, 32 at 200 %.
int wanted_icon_size() {
    RECT rect{};
    UINT dpi = icon_rect(rect) ? monitor_dpi(MonitorFromRect(&rect, MONITOR_DEFAULTTOPRIMARY)) : GetDpiForSystem();
    return GetSystemMetricsForDpi(SM_CXSMICON, dpi);
}

void modify_icon() {
    if (!g.icon_added) {
        return;
    }
    NOTIFYICONDATAW data = icon_data(NIF_ICON | NIF_TIP | NIF_SHOWTIP);
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void fit_icon_to_monitor() {
    int size = wanted_icon_size();
    if (size != g.icon_size) {
        rebuild_icons(size);
        modify_icon();
    }
}

void add_icon() {
    if (g.icon_size == 0) {
        rebuild_icons(GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem()));
    }
    NOTIFYICONDATAW data = icon_data(NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP);
    BOOL added = Shell_NotifyIconW(NIM_ADD, &data);
    // A TaskbarCreated that finds the icon still there modifies it instead.
    BOOL modified = added ? FALSE : Shell_NotifyIconW(NIM_MODIFY, &data);
    data.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &data);
    g.icon_added = added || modified;
    fit_icon_to_monitor();
}

void apply(const pulsa::tray::View& view) {
    if (g.shown_icon != view.icon) {
        if (view.icon == IconState::busy) {
            SetTimer(g.hwnd, kAnimationTimer, pulsa::tray::kFrameMs, nullptr);
        } else if (g.shown_icon == IconState::busy) {
            KillTimer(g.hwnd, kAnimationTimer);
        }
        g.shown_icon = view.icon;
        g.frame = 0;
    }
    ui::update_panel(view);
    g.shown_tip = widen(view.tooltip);
    modify_icon();
}

void apply_pending() {
    std::optional<pulsa::tray::View> view;
    {
        std::scoped_lock lock{g.pending_mutex};
        view.swap(g.pending);
    }
    if (view) {
        apply(*view);
    }
}

void CALLBACK on_settings_ended(void* hwnd, BOOLEAN) { PostMessageW(static_cast<HWND>(hwnd), kMsgSettingsEnded, 0, 0); }

void settings_ended() {
    if (g.settings_wait != nullptr) {
        UnregisterWait(g.settings_wait);
        g.settings_wait = nullptr;
    }
    if (g.settings != nullptr) {
        CloseHandle(g.settings);
        g.settings = nullptr;
    }
    g.controller->reload();
}

// Starts pulsa-settings.exe beside this program, on the same folder. While one runs, a second start
// only brings its window forward: the settings program lets one copy run.
void start_settings() {
    std::array<wchar_t, 32768> own{};
    const DWORD length = GetModuleFileNameW(nullptr, own.data(), static_cast<DWORD>(own.size()));
    const std::filesystem::path program = std::filesystem::path{std::wstring_view{own.data(), length}}.parent_path() /
                                          L"pulsa-settings.exe";
    std::wstring command = L"\"" + program.wstring() + L"\" --config-dir \"" + g.folder.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    // The window may take the foreground: the user just chose the entry.
    AllowSetForegroundWindow(ASFW_ANY);
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        MessageBoxW(g.hwnd, L"pulsa-settings.exe could not be started. It should be in the same folder as pulsa-tray.exe.",
                    L"Pulsa", MB_OK | MB_ICONERROR);
        return;
    }
    CloseHandle(process.hThread);
    if (g.settings != nullptr) {
        // A copy already runs: the new one hands over to it and leaves; this one is still waited on.
        CloseHandle(process.hProcess);
        return;
    }
    g.settings = process.hProcess;
    RegisterWaitForSingleObject(&g.settings_wait, g.settings, on_settings_ended, g.hwnd, INFINITE,
                                WT_EXECUTEONLYONCE);
}

// Asks before a changed source is taken: it names the sites and fields, never a value.
void accept_change(const std::string& source) {
    const std::string changes = g.controller->describe_change(source);
    const std::wstring text = widen("The source " + source + " changed these sites:\n\n" + changes +
                                    "\nAccept the change? Pulsa will knock at the new hosts and sequences.");
    if (MessageBoxW(g.hwnd, text.c_str(), L"Pulsa", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
        g.controller->accept(source);
    }
}

HRESULT CALLBACK about_event(HWND window, UINT event, WPARAM, LPARAM, LONG_PTR) {
    if (event == TDN_HYPERLINK_CLICKED) {
        ShellExecuteW(window, L"open", widen(pulsa::kProjectUrl).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    return S_OK;
}

void show_about() {
    const auto title = widen(pulsa::kAppTitle);
    const auto url = widen(pulsa::kProjectUrl);
    const auto content = widen(pulsa::kCopyright) + L"\n<a href=\"" + url + L"\">" + url + L"</a>";
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize = sizeof(dialog);
    dialog.hwndParent = g.hwnd;
    dialog.hInstance = GetModuleHandleW(nullptr);
    dialog.dwFlags = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    dialog.dwCommonButtons = TDCBF_OK_BUTTON;
    dialog.pszWindowTitle = L"About Pulsa";
    dialog.pszMainIcon = MAKEINTRESOURCEW(1);
    dialog.pszMainInstruction = title.c_str();
    dialog.pszContent = content.c_str();
    dialog.pfCallback = about_event;
    if (FAILED(TaskDialogIndirect(&dialog, nullptr, nullptr, nullptr))) {
        const auto text = title + L"\n" + widen(pulsa::kCopyright) + L"\n" + url;
        MessageBoxW(g.hwnd, text.c_str(), L"About Pulsa", MB_OK);
    }
}

void choose(std::string id) {
    if (id == "quit") {
        DestroyWindow(g.hwnd);
        return;
    }
    if (id == "settings") {
        start_settings();
        return;
    }
    if (id == "about") {
        show_about();
        return;
    }
    if (id.starts_with("accept:")) {
        accept_change(id.substr(7));
        return;
    }
    g.controller->choose(id);
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == g.taskbar_created && message != 0) {
        // Explorer started again and lost every icon: put this one back.
        g.icon_added = false;
        add_icon();
        return 0;
    }
    switch (message) {
        case WM_TIMER:
            // KillTimer can leave a tick in the queue after the state changes.
            if (wparam == kAnimationTimer && g.shown_icon == IconState::busy) {
                g.frame = (g.frame + 1) % pulsa::tray::kIconFrames;
                modify_icon();
                ui::animate_panel(g.frame);
            }
            return 0;
        case kMsgTray: {
            // Version 4: the event is in the low word of lparam, the anchor in wparam.
            UINT event = LOWORD(lparam);
            POINT at{GET_X_LPARAM(wparam), GET_Y_LPARAM(wparam)};
            if (event == NIN_SELECT || event == NIN_KEYSELECT || event == WM_CONTEXTMENU) {
                RECT bounds{};
                if (icon_rect(bounds)) {
                    at = {(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
                } else if (event == WM_CONTEXTMENU || wparam == 0) {
                    GetCursorPos(&at);
                }
                if (g.controller) ui::show_panel(hwnd, at, g.controller->view(), choose);
            }
            return 0;
        }
        case kMsgView:
            apply_pending();
            return 0;
        case kMsgSettingsEnded:
            settings_ended();
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
        case WM_SETTINGCHANGE:
            fit_icon_to_monitor();
            return 0;
        case WM_DESTROY: {
            KillTimer(hwnd, kAnimationTimer);
            NOTIFYICONDATAW data = icon_data(0);
            Shell_NotifyIconW(NIM_DELETE, &data);
            g.icon_added = false;
            PostQuitMessage(0);
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void report(const std::wstring& text) { MessageBoxW(nullptr, text.c_str(), L"Pulsa", MB_OK | MB_ICONERROR); }

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::optional<std::filesystem::path> folder;
    for (int i = 1; argv != nullptr && i < argc; ++i) {
        std::wstring_view arg = argv[i];
        if (arg == L"--config-dir" && i + 1 < argc) {
            folder = std::filesystem::path{argv[++i]};
        } else {
            report(L"Usage: pulsa-tray [--config-dir FOLDER]");
            return 2;
        }
    }
    LocalFree(argv);

    // One tray per session: a second copy leaves at once.
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (mutex == nullptr || GetLastError() == ERROR_ALREADY_EXISTS) {
        return 0;
    }
    if (!folder) {
        auto standard = pulsa::config_folder();
        if (!standard) {
            report(L"No configuration folder: " + widen(standard.error()));
            return 1;
        }
        folder = *standard;
    }

    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = instance;
    window_class.lpszClassName = kClassName;
    RegisterClassExW(&window_class);

    // A hidden top-level window: a message-only window would not receive TaskbarCreated.
    g.taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    g.hwnd = CreateWindowExW(0, kClassName, L"Pulsa", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (g.hwnd == nullptr) {
        return 1;
    }
    add_icon();

    g.folder = *folder;
    g.network = pulsa::system_network();
    HWND hwnd = g.hwnd;
    g.controller = std::make_unique<pulsa::tray::TrayController>(
        *g.network, *folder, [hwnd](const pulsa::tray::View& view) {
            {
                std::scoped_lock lock{g.pending_mutex};
                g.pending = view;
            }
            PostMessageW(hwnd, kMsgView, 0, 0);
        });

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (ui::panel_input(message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (g.settings_wait != nullptr) {
        UnregisterWaitEx(g.settings_wait, INVALID_HANDLE_VALUE);
    }
    if (g.settings != nullptr) {
        CloseHandle(g.settings);
    }
    // The controller stops the core's thread and the monitor before the network goes.
    g.controller.reset();
    g.network.reset();
    destroy_icons();
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}
