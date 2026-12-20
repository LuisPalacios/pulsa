// Pulsa tray prototype for Windows.
//
// This is a prototype, not product code. It answers one question of the design
// document (section 4.2): does a thin native backend on Shell_NotifyIcon give
// Pulsa the tray it needs, without elevation and without a third-party library?
//
// It sends no packet. The sites are invented and their states are simulated.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>

#include <iphlpapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr wchar_t kClassName[] = L"PulsaTrayPrototype";
constexpr wchar_t kMutexName[] = L"Local\\PulsaTrayPrototype";
constexpr UINT kIconId = 1;

constexpr UINT kMsgTray = WM_APP + 1;
constexpr UINT kMsgNetwork = WM_APP + 2;
constexpr UINT kMsgShowMenu = WM_APP + 3;
constexpr UINT kMsgSettingsEnded = WM_APP + 4;

constexpr UINT_PTR kTimerStates = 1;
constexpr UINT_PTR kTimerNetwork = 2;
constexpr UINT kStateTickMs = 250;
constexpr UINT kNetworkQuietMs = 1500;

constexpr UINT kCmdQuit = 1;
constexpr UINT kCmdAddSite = 2;
constexpr UINT kCmdRemoveSite = 3;
constexpr UINT kCmdSimulateNetwork = 4;
constexpr UINT kCmdSettings = 5;
constexpr UINT kCmdSiteBase = 100;
constexpr UINT kActionsPerSite = 8;

enum class Action : UINT { Open = 0, Close = 1, KnockAgain = 2, Check = 3 };
enum class SiteState { Unknown, Closed, Knocking, Verifying, Open };
enum class IconState { Unknown, Closed, Busy, Open };

struct Site {
    std::wstring name;
    SiteState state = SiteState::Unknown;
    SiteState target = SiteState::Unknown;
    int ticks_left = 0;
};

struct App {
    HWND hwnd = nullptr;
    UINT taskbar_created = 0;
    std::vector<Site> sites;
    std::ofstream log;
    std::array<HICON, 4> icons{};
    int icon_size = 0;
    int forced_dpi = 0;
    IconState shown_icon = IconState::Unknown;
    std::wstring shown_tip;
    bool icon_added = false;
    bool menu_open = false;
    int network_raw_events = 0;
    int next_demo_site = 1;
    HANDLE address_notification = nullptr;
    HANDLE route_notification = nullptr;
    HPOWERNOTIFY power_notification = nullptr;
    std::filesystem::path sites_file;    // when set, the sites come from this file
    std::filesystem::path settings_exe;  // the program that edits it
    std::wstring settings_args;
    HANDLE settings_process = nullptr;
    HANDLE settings_wait = nullptr;
};

App g;

// --- text and log ------------------------------------------------------------

std::string narrow(std::wstring_view text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring widen(std::string_view text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

void log_line(std::string_view text) {
    if (!g.log.is_open()) return;
    SYSTEMTIME now;
    GetLocalTime(&now);
    g.log << std::format("{:02}:{:02}:{:02}.{:03} {}\n", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, text);
    g.log.flush();
}

const char* state_name(SiteState state) {
    switch (state) {
        case SiteState::Unknown: return "unknown";
        case SiteState::Closed: return "closed";
        case SiteState::Knocking: return "knocking";
        case SiteState::Verifying: return "verifying";
        case SiteState::Open: return "open";
    }
    return "?";
}

const char* icon_name(IconState state) {
    switch (state) {
        case IconState::Unknown: return "unknown";
        case IconState::Closed: return "closed";
        case IconState::Busy: return "busy";
        case IconState::Open: return "open";
    }
    return "?";
}

bool is_busy(SiteState state) { return state == SiteState::Knocking || state == SiteState::Verifying; }

// --- icons, drawn at the size the taskbar asks for -----------------------------

struct Rgb {
    std::uint8_t r, g, b;
};

Rgb icon_colour(IconState state) {
    switch (state) {
        case IconState::Unknown: return {0x8C, 0x8C, 0x8C};
        case IconState::Closed: return {0xD9, 0x4F, 0x45};
        case IconState::Busy: return {0xE8, 0xA3, 0x17};
        case IconState::Open: return {0x2E, 0xB6, 0x5C};
    }
    return {0, 0, 0};
}

// Each state has its own shape, so colour is never the only signal.
bool inside_shape(IconState state, double x, double y) {
    const double dx = x - 0.5;
    const double dy = y - 0.5;
    const double r2 = dx * dx + dy * dy;
    const auto within = [r2](double radius) { return r2 <= radius * radius; };
    switch (state) {
        case IconState::Open: return within(0.44);
        case IconState::Closed: return within(0.44) && !within(0.27);
        case IconState::Busy: return within(0.44) && !(dx > 0 && dy < 0);
        case IconState::Unknown: return (within(0.44) && !within(0.32)) || within(0.13);
    }
    return false;
}

// Premultiplied BGRA, top-down, with 4x4 samples per pixel.
std::vector<std::uint32_t> render_pixels(IconState state, int size) {
    constexpr int samples = 4;
    const Rgb colour = icon_colour(state);
    std::vector<std::uint32_t> pixels(static_cast<size_t>(size) * static_cast<size_t>(size));
    for (int py = 0; py < size; ++py) {
        for (int px = 0; px < size; ++px) {
            int hits = 0;
            for (int sy = 0; sy < samples; ++sy) {
                for (int sx = 0; sx < samples; ++sx) {
                    const double x = (px + (sx + 0.5) / samples) / size;
                    const double y = (py + (sy + 0.5) / samples) / size;
                    if (inside_shape(state, x, y)) ++hits;
                }
            }
            const std::uint32_t alpha = static_cast<std::uint32_t>(hits * 255 / (samples * samples));
            const std::uint32_t red = colour.r * alpha / 255;
            const std::uint32_t green = colour.g * alpha / 255;
            const std::uint32_t blue = colour.b * alpha / 255;
            pixels[static_cast<size_t>(py) * static_cast<size_t>(size) + static_cast<size_t>(px)] =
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
    if (colour == nullptr || bits == nullptr) return nullptr;

    const std::vector<std::uint32_t> pixels = render_pixels(state, size);
    std::copy(pixels.begin(), pixels.end(), static_cast<std::uint32_t*>(bits));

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

void rebuild_icons(int size) {
    for (HICON& icon : g.icons) {
        if (icon != nullptr) DestroyIcon(icon);
        icon = nullptr;
    }
    for (size_t i = 0; i < g.icons.size(); ++i) g.icons[i] = make_icon(static_cast<IconState>(i), size);
    g.icon_size = size;
}

// Writes the four states at 16, 24 and 32 pixels (100 %, 150 % and 200 %) over a
// dark and a light taskbar colour, as one 24-bit bitmap, so they can be looked at.
bool write_icon_sheet(const std::filesystem::path& file) {
    constexpr int cell = 40;
    constexpr std::array<int, 3> sizes{16, 24, 32};
    constexpr std::array<Rgb, 2> backgrounds{Rgb{0x20, 0x20, 0x20}, Rgb{0xF3, 0xF3, 0xF3}};
    const int width = cell * 4;
    const int height = cell * static_cast<int>(sizes.size() * backgrounds.size());
    std::vector<std::uint8_t> image(static_cast<size_t>(width) * static_cast<size_t>(height) * 3);

    for (size_t b = 0; b < backgrounds.size(); ++b) {
        for (size_t s = 0; s < sizes.size(); ++s) {
            const int row = static_cast<int>(b * sizes.size() + s);
            for (int column = 0; column < 4; ++column) {
                const int size = sizes[s];
                const std::vector<std::uint32_t> pixels = render_pixels(static_cast<IconState>(column), size);
                const int offset = (cell - size) / 2;
                for (int y = 0; y < cell; ++y) {
                    for (int x = 0; x < cell; ++x) {
                        std::uint32_t pixel = 0;
                        const int ix = x - offset;
                        const int iy = y - offset;
                        if (ix >= 0 && iy >= 0 && ix < size && iy < size) {
                            pixel = pixels[static_cast<size_t>(iy) * static_cast<size_t>(size) + static_cast<size_t>(ix)];
                        }
                        const std::uint32_t alpha = pixel >> 24;
                        const Rgb bg = backgrounds[b];
                        const auto blend = [alpha](std::uint32_t premultiplied, std::uint8_t under) {
                            return static_cast<std::uint8_t>(premultiplied + under * (255 - alpha) / 255);
                        };
                        const int out_x = column * cell + x;
                        const int out_y = height - 1 - (row * cell + y);  // bitmaps are bottom-up
                        const size_t at = (static_cast<size_t>(out_y) * static_cast<size_t>(width) + static_cast<size_t>(out_x)) * 3;
                        image[at + 0] = blend(pixel & 0xFF, bg.b);
                        image[at + 1] = blend((pixel >> 8) & 0xFF, bg.g);
                        image[at + 2] = blend((pixel >> 16) & 0xFF, bg.r);
                    }
                }
            }
        }
    }

    BITMAPFILEHEADER file_header{};
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = width;
    info.biHeight = height;
    info.biPlanes = 1;
    info.biBitCount = 24;
    info.biCompression = BI_RGB;
    file_header.bfType = 0x4D42;
    file_header.bfOffBits = sizeof(file_header) + sizeof(info);
    file_header.bfSize = file_header.bfOffBits + static_cast<DWORD>(image.size());

    std::ofstream out(file, std::ios::binary);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(&file_header), sizeof(file_header));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
    return out.good();
}

// --- the notification icon ---------------------------------------------------

IconState aggregate_icon() {
    bool any_open = false;
    bool any_unknown = false;
    for (const Site& site : g.sites) {
        if (is_busy(site.state)) return IconState::Busy;
        any_open = any_open || site.state == SiteState::Open;
        any_unknown = any_unknown || site.state == SiteState::Unknown;
    }
    if (any_open) return IconState::Open;
    if (any_unknown || g.sites.empty()) return IconState::Unknown;
    return IconState::Closed;
}

std::wstring summary() {
    int open = 0;
    int closed = 0;
    int unknown = 0;
    int busy = 0;
    for (const Site& site : g.sites) {
        switch (site.state) {
            case SiteState::Open: ++open; break;
            case SiteState::Closed: ++closed; break;
            case SiteState::Unknown: ++unknown; break;
            default: ++busy; break;
        }
    }
    std::wstring text = std::format(L"Pulsa prototype: {} open, {} closed, {} unknown", open, closed, unknown);
    if (busy > 0) text += std::format(L", {} working", busy);
    return text;
}

NOTIFYICONDATAW icon_data(UINT flags) {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = g.hwnd;
    data.uID = kIconId;
    data.uFlags = flags;
    data.uCallbackMessage = kMsgTray;
    data.hIcon = g.icons[static_cast<size_t>(g.shown_icon)];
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
int wanted_icon_size(UINT& dpi_out) {
    UINT dpi = GetDpiForSystem();
    RECT rect{};
    if (icon_rect(rect)) {
        UINT dpi_x = 0;
        UINT dpi_y = 0;
        HMONITOR monitor = MonitorFromRect(&rect, MONITOR_DEFAULTTOPRIMARY);
        if (SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y))) dpi = dpi_x;
    }
    if (g.forced_dpi > 0) dpi = static_cast<UINT>(g.forced_dpi);
    dpi_out = dpi;
    return GetSystemMetricsForDpi(SM_CXSMICON, dpi);
}

void refresh(bool force = false) {
    const IconState icon = aggregate_icon();
    const std::wstring tip = summary();
    if (!force && icon == g.shown_icon && tip == g.shown_tip) return;
    g.shown_icon = icon;
    g.shown_tip = tip;
    if (!g.icon_added) return;
    NOTIFYICONDATAW data = icon_data(NIF_ICON | NIF_TIP | NIF_SHOWTIP);
    const BOOL ok = Shell_NotifyIconW(NIM_MODIFY, &data);
    log_line(std::format("icon: state={} modify={} tip=\"{}\"", icon_name(icon), ok, narrow(tip)));
}

void fit_icon_to_monitor(bool announce = false) {
    UINT dpi = 0;
    const int size = wanted_icon_size(dpi);
    if (size != g.icon_size) {
        rebuild_icons(size);
        announce = true;
        refresh(true);
    }
    if (announce) log_line(std::format("icon: drawn at {}x{} for {} dpi", size, size, dpi));
}

void add_icon(std::string_view reason) {
    if (g.icon_size == 0) rebuild_icons(GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem()));
    g.shown_icon = aggregate_icon();
    g.shown_tip = summary();
    NOTIFYICONDATAW data = icon_data(NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP);
    const BOOL added = Shell_NotifyIconW(NIM_ADD, &data);
    // A simulated TaskbarCreated finds the icon still there: modify it then.
    const BOOL modified = added ? FALSE : Shell_NotifyIconW(NIM_MODIFY, &data);
    data.uVersion = NOTIFYICON_VERSION_4;
    const BOOL versioned = Shell_NotifyIconW(NIM_SETVERSION, &data);
    g.icon_added = added || modified;
    log_line(std::format("icon: add reason={} added={} modified={} version4={}", reason, added, modified, versioned));
    fit_icon_to_monitor(true);
    NOTIFYICONIDENTIFIER id{};
    id.cbSize = sizeof(id);
    id.hWnd = g.hwnd;
    id.uID = kIconId;
    RECT rect{};
    const HRESULT located = Shell_NotifyIconGetRect(&id, &rect);
    log_line(std::format("icon: rect hr={:#x} at={},{} size={}x{}", static_cast<unsigned long>(located), rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top));
}

// --- sites, with simulated states ----------------------------------------------

void arm_state_timer() {
    const bool busy = std::ranges::any_of(g.sites, [](const Site& site) { return is_busy(site.state); });
    if (busy) {
        SetTimer(g.hwnd, kTimerStates, kStateTickMs, nullptr);
    } else {
        KillTimer(g.hwnd, kTimerStates);
    }
}

void start_action(size_t index, Action action) {
    if (index >= g.sites.size()) return;
    Site& site = g.sites[index];
    if (is_busy(site.state)) return;
    switch (action) {
        case Action::Open:
        case Action::KnockAgain:
            site.target = SiteState::Open;
            site.state = SiteState::Knocking;
            break;
        case Action::Close:
            site.target = SiteState::Closed;
            site.state = SiteState::Knocking;
            break;
        case Action::Check:
            site.target = site.state == SiteState::Open ? SiteState::Open : SiteState::Closed;
            site.state = SiteState::Verifying;
            break;
    }
    site.ticks_left = 3;
    log_line(std::format("site: {} -> {}", narrow(site.name), state_name(site.state)));
    arm_state_timer();
    refresh();
}

void tick_states() {
    for (Site& site : g.sites) {
        if (!is_busy(site.state) || --site.ticks_left > 0) continue;
        if (site.state == SiteState::Knocking) {
            site.state = SiteState::Verifying;
            site.ticks_left = 3;
        } else {
            site.state = site.target;  // the simulated probe answered
        }
        log_line(std::format("site: {} -> {}", narrow(site.name), state_name(site.state)));
    }
    arm_state_timer();
    refresh();
}

void add_site(std::wstring name) {
    if (name.empty()) name = std::format(L"demo-{}", g.next_demo_site++);
    log_line(std::format("sites: added {} (now {})", narrow(name), g.sites.size() + 1));
    g.sites.push_back(Site{.name = std::move(name)});
    refresh();
}

void remove_site(std::wstring_view name) {
    if (g.sites.empty()) return;
    auto found = g.sites.end() - 1;
    if (!name.empty()) {
        found = std::ranges::find_if(g.sites, [name](const Site& site) { return site.name == name; });
        if (found == g.sites.end()) return;
    }
    log_line(std::format("sites: removed {} (now {})", narrow(found->name), g.sites.size() - 1));
    g.sites.erase(found);
    arm_state_timer();
    refresh();
}

void forget_states(std::string_view reason) {
    for (Site& site : g.sites) {
        site.state = SiteState::Unknown;
        site.ticks_left = 0;
    }
    log_line(std::format("sites: all unknown, reason={}", reason));
    arm_state_timer();
    refresh();
}

// --- the settings program: a process of its own, which shares only the sites file -----------

// The first field of each line is the name of a site. The tray needs nothing else from the file.
std::vector<std::wstring> read_site_names() {
    std::vector<std::wstring> names;
    std::ifstream in(g.sites_file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line.front() == '#' || line.front() == '\r') continue;
        const std::string name = line.substr(0, line.find_first_of("\t\r"));
        if (!name.empty()) names.push_back(widen(name));
    }
    return names;
}

// Sites that are still in the file keep their state. New ones start as unknown.
void reload_sites(std::string_view reason) {
    if (g.sites_file.empty()) return;
    std::vector<Site> sites;
    int added = 0;
    for (std::wstring& name : read_site_names()) {
        const auto known = std::ranges::find_if(g.sites, [&name](const Site& site) { return site.name == name; });
        if (known != g.sites.end()) {
            sites.push_back(*known);
        } else {
            sites.push_back(Site{.name = std::move(name)});
            ++added;
        }
    }
    const int removed = static_cast<int>(g.sites.size()) - (static_cast<int>(sites.size()) - added);
    g.sites = std::move(sites);
    log_line(std::format("sites: reloaded count={} added={} removed={} reason={}", g.sites.size(), added, removed, reason));
    arm_state_timer();
    refresh();
}

// Runs on a thread of the system's pool: it only posts a message to the window.
void CALLBACK on_settings_exit(PVOID context, BOOLEAN) { PostMessageW(static_cast<HWND>(context), kMsgSettingsEnded, 0, 0); }

void start_settings() {
    if (!std::filesystem::exists(g.settings_exe)) {
        log_line("settings: program not found");
        return;
    }
    // One copy edits the file: a second one hands over to the first and leaves. So when it
    // is already running the tray starts it again only to bring its window forward.
    const bool running = g.settings_process != nullptr;
    std::wstring command = std::format(L"\"{}\"", g.settings_exe.wstring());
    if (!g.sites_file.empty()) command += std::format(L" --sites-file \"{}\"", g.sites_file.wstring());
    if (!g.settings_args.empty()) command += L" " + g.settings_args;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        log_line(std::format("settings: start failed error={}", GetLastError()));
        return;
    }
    CloseHandle(process.hThread);
    if (running) {
        CloseHandle(process.hProcess);
        log_line("settings: already running, asked for its window");
        return;
    }
    g.settings_process = process.hProcess;
    const BOOL waiting = RegisterWaitForSingleObject(&g.settings_wait, g.settings_process, on_settings_exit, g.hwnd, INFINITE, WT_EXECUTEONLYONCE);
    log_line(std::format("settings: started waiting={}", waiting));
}

void forget_settings_process() {
    if (g.settings_wait != nullptr) UnregisterWait(g.settings_wait);
    if (g.settings_process != nullptr) CloseHandle(g.settings_process);
    g.settings_wait = nullptr;
    g.settings_process = nullptr;
}

void on_settings_ended() {
    if (g.settings_process == nullptr) return;
    DWORD code = 0;
    GetExitCodeProcess(g.settings_process, &code);
    forget_settings_process();
    log_line(std::format("settings: ended exit={}", code));
    reload_sites("settings ended");
}

// --- the menu, rebuilt from the sites each time it opens -------------------------

UINT site_command(size_t index, Action action) {
    return kCmdSiteBase + static_cast<UINT>(index) * kActionsPerSite + static_cast<UINT>(action);
}

HMENU build_menu(int& entries) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, summary().c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    entries = 0;
    for (size_t i = 0; i < g.sites.size(); ++i) {
        const Site& site = g.sites[i];
        HMENU actions = CreatePopupMenu();
        if (is_busy(site.state)) {
            AppendMenuW(actions, MF_STRING | MF_GRAYED, 0, L"Working\u2026");
        } else if (site.state == SiteState::Open) {
            AppendMenuW(actions, MF_STRING, site_command(i, Action::Close), L"Close");
            AppendMenuW(actions, MF_STRING, site_command(i, Action::KnockAgain), L"Knock again");
            AppendMenuW(actions, MF_STRING, site_command(i, Action::Check), L"Check now");
        } else {
            AppendMenuW(actions, MF_STRING, site_command(i, Action::Open), L"Open");
            AppendMenuW(actions, MF_STRING, site_command(i, Action::Check), L"Check now");
        }
        const std::wstring label = std::format(L"{}\t{}", site.name, widen(state_name(site.state)));
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(actions), label.c_str());
        ++entries;
    }
    if (!g.sites.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU prototype = CreatePopupMenu();
    AppendMenuW(prototype, MF_STRING, kCmdAddSite, L"Add a site");
    AppendMenuW(prototype, MF_STRING | (g.sites.empty() ? MF_GRAYED : 0U), kCmdRemoveSite, L"Remove the last site");
    AppendMenuW(prototype, MF_STRING, kCmdSimulateNetwork, L"Simulate a network change");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(prototype), L"Prototype");
    AppendMenuW(menu, MF_STRING, kCmdSettings, L"Settings\u2026");
    AppendMenuW(menu, MF_STRING, kCmdQuit, L"Quit");
    return menu;
}

void run_command(UINT command) {
    switch (command) {
        case kCmdQuit: DestroyWindow(g.hwnd); return;
        case kCmdAddSite: add_site({}); return;
        case kCmdRemoveSite: remove_site({}); return;
        case kCmdSimulateNetwork: forget_states("simulated network change"); return;
        case kCmdSettings: start_settings(); return;
        default: break;
    }
    if (command >= kCmdSiteBase) {
        const UINT offset = command - kCmdSiteBase;
        start_action(offset / kActionsPerSite, static_cast<Action>(offset % kActionsPerSite));
    }
}

void show_menu(POINT at, std::string_view reason) {
    if (g.menu_open) {
        log_line(std::format("menu: already open, ignored reason={}", reason));
        return;
    }
    g.menu_open = true;
    int entries = 0;
    HMENU menu = build_menu(entries);
    // Without this the menu does not close when the user clicks elsewhere.
    const BOOL foreground = SetForegroundWindow(g.hwnd);
    log_line(std::format("menu: open reason={} at={},{} foreground={} sites={}", reason, at.x, at.y, foreground, entries));
    const UINT align = GetSystemMetrics(SM_MENUDROPALIGNMENT) != 0 ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    const UINT command = static_cast<UINT>(TrackPopupMenuEx(menu, align | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, g.hwnd, nullptr));
    PostMessageW(g.hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    g.menu_open = false;
    log_line(std::format("menu: closed command={}", command));
    if (command != 0) run_command(command);
}

// --- network and power ---------------------------------------------------------

// These two run on a system thread: they only post a message to the window.
void WINAPI on_address_change(PVOID context, PMIB_UNICASTIPADDRESS_ROW, MIB_NOTIFICATION_TYPE type) {
    PostMessageW(static_cast<HWND>(context), kMsgNetwork, 1, static_cast<LPARAM>(type));
}

void WINAPI on_route_change(PVOID context, PMIB_IPFORWARD_ROW2, MIB_NOTIFICATION_TYPE type) {
    PostMessageW(static_cast<HWND>(context), kMsgNetwork, 2, static_cast<LPARAM>(type));
}

void start_monitors() {
    const DWORD address = NotifyUnicastIpAddressChange(AF_UNSPEC, on_address_change, g.hwnd, TRUE, &g.address_notification);
    const DWORD route = NotifyRouteChange2(AF_UNSPEC, on_route_change, g.hwnd, FALSE, &g.route_notification);
    g.power_notification = RegisterSuspendResumeNotification(g.hwnd, DEVICE_NOTIFY_WINDOW_HANDLE);
    log_line(std::format("monitor: address={} route={} power={}", address, route, g.power_notification != nullptr));
}

void stop_monitors() {
    if (g.address_notification != nullptr) CancelMibChangeNotify2(g.address_notification);
    if (g.route_notification != nullptr) CancelMibChangeNotify2(g.route_notification);
    if (g.power_notification != nullptr) UnregisterSuspendResumeNotification(g.power_notification);
}

void on_network_message(WPARAM source, LPARAM type) {
    if (type == MibInitialNotification) {
        log_line("monitor: initial notification received");
        return;
    }
    ++g.network_raw_events;
    log_line(std::format("monitor: raw event source={} type={}", source == 1 ? "address" : "route", static_cast<int>(type)));
    SetTimer(g.hwnd, kTimerNetwork, kNetworkQuietMs, nullptr);  // restarts the quiet period
}

void on_network_quiet() {
    KillTimer(g.hwnd, kTimerNetwork);
    log_line(std::format("monitor: network changed, {} raw events coalesced into one", g.network_raw_events));
    g.network_raw_events = 0;
    forget_states("network change");
}

void on_power(WPARAM event) {
    switch (event) {
        case PBT_APMSUSPEND: log_line("power: suspend"); break;
        case PBT_APMRESUMEAUTOMATIC:
            log_line("power: resume");
            forget_states("resume");
            break;
        case PBT_APMRESUMESUSPEND: log_line("power: resume, user present"); break;
        default: break;
    }
}

// --- commands from a second instance, for scripted checks --------------------------

void run_text_command(std::string_view text) {
    const size_t space = text.find(' ');
    const std::string_view verb = text.substr(0, space);
    const std::wstring argument = space == std::string_view::npos ? std::wstring{} : widen(text.substr(space + 1));
    log_line(std::format("command: {}", text));
    const auto index_of = [&argument]() {
        const auto found = std::ranges::find_if(g.sites, [&argument](const Site& site) { return site.name == argument; });
        return static_cast<size_t>(found - g.sites.begin());
    };
    if (verb == "add") {
        add_site(argument);
    } else if (verb == "remove") {
        remove_site(argument);
    } else if (verb == "open") {
        start_action(index_of(), Action::Open);
    } else if (verb == "close") {
        start_action(index_of(), Action::Close);
    } else if (verb == "check") {
        start_action(index_of(), Action::Check);
    } else if (verb == "network") {
        forget_states("simulated network change");
    } else if (verb == "settings") {
        start_settings();
    } else if (verb == "menu") {
        PostMessageW(g.hwnd, kMsgShowMenu, 0, 0);
    } else if (verb == "taskbar") {
        PostMessageW(g.hwnd, g.taskbar_created, 0, 0);
    } else if (verb == "dpi") {
        g.forced_dpi = _wtoi(argument.c_str());
        fit_icon_to_monitor();
    } else if (verb == "quit") {
        PostMessageW(g.hwnd, WM_CLOSE, 0, 0);
    }
}

void show_menu_at_icon() {
    POINT at{};
    RECT rect{};
    if (icon_rect(rect)) {
        at = {(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
    } else {
        GetCursorPos(&at);
    }
    show_menu(at, "command");
}

// --- the window ------------------------------------------------------------------

void log_identity() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return;
    TOKEN_ELEVATION elevation{};
    TOKEN_ELEVATION_TYPE type{};
    DWORD size = 0;
    GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size);
    std::array<std::byte, 128> buffer{};
    DWORD integrity = 0;
    if (GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), static_cast<DWORD>(buffer.size()), &size)) {
        const auto* label = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer.data());
        integrity = *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1);
    }
    CloseHandle(token);
    // Integrity 0x2000 is medium, the level of a standard user's programs.
    log_line(std::format("start: elevated={} elevation_type={} integrity={:#x}", elevation.TokenIsElevated, static_cast<int>(type), integrity));
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == g.taskbar_created && message != 0) {
        // Explorer started again and lost every icon: put this one back.
        g.icon_added = false;
        add_icon("TaskbarCreated");
        return 0;
    }
    switch (message) {
        case kMsgTray: {
            // Version 4: the event is in the low word of lparam, the anchor in wparam.
            const UINT event = LOWORD(lparam);
            const POINT at{GET_X_LPARAM(wparam), GET_Y_LPARAM(wparam)};
            if (event == NIN_SELECT) show_menu(at, "click");
            if (event == NIN_KEYSELECT) show_menu(at, "keyboard");
            if (event == WM_CONTEXTMENU) show_menu(at, "context-menu");
            return 0;
        }
        case kMsgShowMenu: show_menu_at_icon(); return 0;
        case kMsgNetwork: on_network_message(wparam, lparam); return 0;
        case kMsgSettingsEnded: on_settings_ended(); return 0;
        case WM_TIMER:
            if (wparam == kTimerStates) tick_states();
            if (wparam == kTimerNetwork) on_network_quiet();
            return 0;
        case WM_POWERBROADCAST: on_power(wparam); return TRUE;
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
        case WM_SETTINGCHANGE:
            fit_icon_to_monitor();
            return 0;
        case WM_COPYDATA: {
            const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
            if (data == nullptr || data->lpData == nullptr || data->cbData > 256) return FALSE;
            run_text_command(std::string(static_cast<const char*>(data->lpData), data->cbData));
            return TRUE;
        }
        case WM_DESTROY: {
            stop_monitors();
            forget_settings_process();  // the settings program is its own: it stays open
            NOTIFYICONDATAW data = icon_data(0);
            Shell_NotifyIconW(NIM_DELETE, &data);
            log_line("stop: icon deleted");
            PostQuitMessage(0);
            return 0;
        }
        default: break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

int send_to_running_instance(std::wstring_view text) {
    HWND target = FindWindowW(kClassName, nullptr);
    if (target == nullptr) return 2;
    std::string utf8 = narrow(text);
    COPYDATASTRUCT data{};
    data.cbData = static_cast<DWORD>(utf8.size());
    data.lpData = utf8.data();
    DWORD_PTR result = 0;
    const LRESULT sent = SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 3000, &result);
    return sent != 0 && result != 0 ? 0 : 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring log_path;
    std::wstring sites = L"home-ssh,lab-vpn,office";
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::wstring_view option = argv[i];
        if (option == L"--send") return send_to_running_instance(argv[i + 1]);
        if (option == L"--render") return write_icon_sheet(argv[i + 1]) ? 0 : 1;
        if (option == L"--log") log_path = argv[i + 1];
        if (option == L"--sites") sites = argv[i + 1];
        if (option == L"--sites-file") g.sites_file = argv[i + 1];
        if (option == L"--settings") g.settings_exe = argv[i + 1];
        if (option == L"--settings-args") g.settings_args = argv[i + 1];
    }
    if (g.settings_exe.empty()) {
        // The settings prototype, as its own build leaves it beside this one.
        std::array<wchar_t, MAX_PATH> own{};
        GetModuleFileNameW(nullptr, own.data(), static_cast<DWORD>(own.size()));
        g.settings_exe = std::filesystem::path(own.data()).parent_path() / L"..\\..\\settings-windows\\build\\pulsa-settings-prototype.exe";
    }

    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (mutex == nullptr || GetLastError() == ERROR_ALREADY_EXISTS) return 3;

    // The product declares this in its manifest; a prototype without one asks at run time.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!log_path.empty()) g.log.open(std::filesystem::path(log_path), std::ios::app);
    log_identity();

    size_t start = 0;
    while (g.sites_file.empty() && start <= sites.size()) {
        const size_t comma = std::min(sites.find(L',', start), sites.size());
        if (comma > start) g.sites.push_back(Site{.name = sites.substr(start, comma - start)});
        start = comma + 1;
    }
    for (std::wstring& name : read_site_names()) g.sites.push_back(Site{.name = std::move(name)});
    if (!g.sites_file.empty()) log_line(std::format("sites: loaded count={} from the file", g.sites.size()));

    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = instance;
    window_class.lpszClassName = kClassName;
    RegisterClassExW(&window_class);

    // A hidden top-level window: a message-only window would not receive TaskbarCreated.
    g.taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    g.hwnd = CreateWindowExW(0, kClassName, L"Pulsa tray prototype", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (g.hwnd == nullptr) return 4;

    add_icon("start");
    start_monitors();

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    for (HICON icon : g.icons) {
        if (icon != nullptr) DestroyIcon(icon);
    }
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}
