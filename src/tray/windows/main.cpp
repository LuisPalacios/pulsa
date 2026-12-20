// pulsa-tray on Windows: a thin Win32 layer over the tray controller (design, section 4.2).
//
// - Shell_NotifyIcon version 4 on a hidden top-level window, identified by window and identifier.
// - The icon is added again when Explorer broadcasts TaskbarCreated.
// - Any click, or the keyboard, opens the menu, rebuilt from the controller's view each time.
// - The controller calls the presenter on the core's thread: it stores the view and posts a message,
//   and the window applies it on the UI thread.
// - "Settings" starts pulsa-settings.exe from the tray's own folder and reloads the configuration
//   when it ends; the two share the configuration files and nothing else.
//
// Pulsa's headers come first: the shell's headers define `interface` as a macro, which would rewrite
// a member of the core's network state.
#include "pulsa/paths.hpp"
#include "pulsa/tray.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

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

constexpr wchar_t kClassName[] = L"PulsaTray";
constexpr wchar_t kMutexName[] = L"Local\\PulsaTray";
constexpr UINT kIconId = 1;
constexpr UINT kMsgTray = WM_APP + 1;  // the icon's callback message
constexpr UINT kMsgView = WM_APP + 2;  // the controller has a new view
constexpr UINT kMsgSettingsEnded = WM_APP + 3;

struct App {
    HWND hwnd = nullptr;
    UINT taskbar_created = 0;
    std::array<HICON, 4> icons{};
    int icon_size = 0;
    bool icon_added = false;
    bool menu_open = false;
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

// A menu shows "&" as an underline under the next letter; a label shows it as it is.
std::wstring menu_text(std::string_view text) {
    std::wstring out;
    for (wchar_t c : widen(text)) {
        out += c;
        if (c == L'&') {
            out += L'&';
        }
    }
    return out;
}

// --- icons, drawn at the size the taskbar asks for ---------------------------------

struct Rgb {
    std::uint8_t r, g, b;
};

Rgb icon_colour(IconState state) {
    switch (state) {
        case IconState::unknown:
            return {0x8C, 0x8C, 0x8C};
        case IconState::closed:
            return {0xD9, 0x4F, 0x45};
        case IconState::busy:
            return {0xE8, 0xA3, 0x17};
        case IconState::open:
            return {0x2E, 0xB6, 0x5C};
    }
    return {0, 0, 0};
}

// Each state has its own shape, so colour is never the only signal.
bool inside_shape(IconState state, double x, double y) {
    double dx = x - 0.5;
    double dy = y - 0.5;
    double r2 = dx * dx + dy * dy;
    auto within = [r2](double radius) { return r2 <= radius * radius; };
    switch (state) {
        case IconState::open:
            return within(0.44);
        case IconState::closed:
            return within(0.44) && !within(0.27);
        case IconState::busy:
            return within(0.44) && !(dx > 0 && dy < 0);
        case IconState::unknown:
            return (within(0.44) && !within(0.32)) || within(0.13);
    }
    return false;
}

// Premultiplied BGRA, top-down, with 4x4 samples per pixel.
std::vector<std::uint32_t> render_pixels(IconState state, int size) {
    constexpr int samples = 4;
    Rgb colour = icon_colour(state);
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
    for (int py = 0; py < size; ++py) {
        for (int px = 0; px < size; ++px) {
            int hits = 0;
            for (int sy = 0; sy < samples; ++sy) {
                for (int sx = 0; sx < samples; ++sx) {
                    double x = (px + (sx + 0.5) / samples) / size;
                    double y = (py + (sy + 0.5) / samples) / size;
                    hits += inside_shape(state, x, y) ? 1 : 0;
                }
            }
            auto alpha = static_cast<std::uint32_t>(hits * 255 / (samples * samples));
            std::uint32_t red = colour.r * alpha / 255;
            std::uint32_t green = colour.g * alpha / 255;
            std::uint32_t blue = colour.b * alpha / 255;
            pixels[static_cast<std::size_t>(py) * static_cast<std::size_t>(size) + static_cast<std::size_t>(px)] =
                (alpha << 24) | (red << 16) | (green << 8) | blue;
        }
    }
    return pixels;
}

HICON make_icon(IconState state, int size) {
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
    std::vector<std::uint32_t> pixels = render_pixels(state, size);
    std::ranges::copy(pixels, static_cast<std::uint32_t*>(bits));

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
    for (HICON& icon : g.icons) {
        if (icon != nullptr) {
            DestroyIcon(icon);
        }
        icon = nullptr;
    }
}

void rebuild_icons(int size) {
    destroy_icons();
    for (std::size_t i = 0; i < g.icons.size(); ++i) {
        g.icons[i] = make_icon(static_cast<IconState>(i), size);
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
    data.hIcon = g.icons[static_cast<std::size_t>(g.shown_icon)];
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

// The small-icon size of the monitor that holds the icon: 16 at 100 %, 24 at 150 %, 32 at 200 %.
int wanted_icon_size() {
    UINT dpi = GetDpiForSystem();
    RECT rect{};
    if (icon_rect(rect)) {
        UINT dpi_x = 0;
        UINT dpi_y = 0;
        HMONITOR monitor = MonitorFromRect(&rect, MONITOR_DEFAULTTOPRIMARY);
        if (SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y))) {
            dpi = dpi_x;
        }
    }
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
    g.shown_icon = view.icon;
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

// --- the menu ----------------------------------------------------------------------------

// Appends the entries; every entry with an identifier gets the next command number.
void append(HMENU menu, const std::vector<pulsa::tray::MenuItem>& items, std::vector<std::string>& ids) {
    for (const auto& item : items) {
        if (item.separator) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        std::wstring text = menu_text(item.label);
        if (!item.detail.empty()) {
            text += L"\t" + menu_text(item.detail);
        }
        UINT flags = MF_STRING | (item.enabled ? 0U : MF_GRAYED);
        if (!item.children.empty()) {
            HMENU sub = CreatePopupMenu();
            append(sub, item.children, ids);
            AppendMenuW(menu, flags | MF_POPUP, reinterpret_cast<UINT_PTR>(sub), text.c_str());
            continue;
        }
        UINT command = 0;
        if (!item.id.empty()) {
            ids.push_back(item.id);
            command = static_cast<UINT>(ids.size());
        }
        AppendMenuW(menu, flags, command, text.c_str());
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

void show_menu(POINT at) {
    if (g.menu_open || !g.controller) {
        return;
    }
    g.menu_open = true;
    // The view is built now, so an estimate of time left is current.
    pulsa::tray::View view = g.controller->view();
    apply(view);
    std::vector<std::string> ids;
    HMENU menu = CreatePopupMenu();
    append(menu, view.menu, ids);
    // Without this the menu does not close when the user clicks elsewhere.
    SetForegroundWindow(g.hwnd);
    UINT align = GetSystemMetrics(SM_MENUDROPALIGNMENT) != 0 ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    auto command = static_cast<UINT>(
        TrackPopupMenuEx(menu, align | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, g.hwnd, nullptr));
    PostMessageW(g.hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    g.menu_open = false;
    if (command == 0 || command > ids.size()) {
        return;
    }
    const std::string& id = ids[command - 1];
    if (id == "quit") {
        DestroyWindow(g.hwnd);
        return;
    }
    if (id == "settings") {
        start_settings();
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
        case kMsgTray: {
            // Version 4: the event is in the low word of lparam, the anchor in wparam.
            UINT event = LOWORD(lparam);
            POINT at{GET_X_LPARAM(wparam), GET_Y_LPARAM(wparam)};
            if (event == NIN_SELECT || event == NIN_KEYSELECT || event == WM_CONTEXTMENU) {
                show_menu(at);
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
