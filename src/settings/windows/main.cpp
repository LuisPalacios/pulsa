// pulsa-settings on Windows: a thin Win32 form over the settings editor (design, section 3.8).
//
// - Standard controls with visual styles, laid out from 96-dpi positions at the scale of the monitor.
// - IsDialogMessage gives the form its keyboard: Tab, the Alt letters, Enter to save, Escape to close.
// - The sequences stay hidden until "Show the sequences" is ticked.
// - One copy runs: a second one brings the first to the front and leaves.
// - The window opens where it was last closed: its position lives in HKCU\Software\Pulsa.
// - Nothing typed in the form reaches a log: the program keeps none.
// - A source is checked through gh on a thread of its own; the result comes back as a window message.
//
// Pulsa's headers come first, as in the tray: the shell's headers define `interface` as a macro.
#include "pulsa/paths.hpp"
#include "pulsa/settings.hpp"
#include "pulsa/startup.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <commctrl.h>
#include <shellapi.h>

#include <array>
#include <filesystem>
#include <memory>
#include <thread>
#include <optional>
#include <string>
#include <string_view>

namespace {

using pulsa::settings::Field;
using pulsa::settings::Form;

constexpr wchar_t kClassName[] = L"PulsaSettings";
constexpr wchar_t kMutexName[] = L"Local\\PulsaSettings";
constexpr wchar_t kTitle[] = L"Pulsa settings";
constexpr wchar_t kPlaceKey[] = L"Software\\Pulsa";
constexpr wchar_t kPlaceValue[] = L"Settings window";

constexpr int kIdList = 100;
constexpr int kIdAdd = 101;
constexpr int kIdRemove = 102;
constexpr int kIdName = 110;
constexpr int kIdHost = 111;
constexpr int kIdOpen = 112;
constexpr int kIdClose = 113;
constexpr int kIdShow = 114;
constexpr int kIdProbe = 115;
constexpr int kIdStatus = 120;
constexpr int kIdAccount = 130;
constexpr int kIdLink = 131;
constexpr int kIdSaveSource = 132;
constexpr int kIdSources = 140;
constexpr int kIdNewSource = 141;
constexpr int kIdRemoveSource = 142;
constexpr int kIdSourceStatus = 143;
constexpr int kIdStartup = 150;
constexpr int kIdStartupStatus = 151;
// Sent by the thread that checked a source; lparam owns a SourceCheck.
constexpr UINT kMsgSourceChecked = WM_APP + 1;
constexpr int kNoId = -1;

constexpr int kClientWidth = 860;
constexpr int kClientHeight = 532;
constexpr DWORD kWindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

// The form, in the order of the Tab key. Positions are for 96 dpi and are scaled.
struct Control {
    int id;
    const wchar_t* window_class;
    const wchar_t* text;
    DWORD style;
    DWORD ex_style;
    int x, y, width, height;
};

constexpr std::array<Control, 31> kControls{{
    {kIdList, L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, WS_EX_CLIENTEDGE, 12, 12, 250, 258},
    {kIdAdd, L"BUTTON", L"&Add", WS_TABSTOP | BS_PUSHBUTTON, 0, 12, 280, 90, 28},
    {kIdRemove, L"BUTTON", L"&Remove", WS_TABSTOP | BS_PUSHBUTTON, 0, 112, 280, 90, 28},
    {kNoId, L"STATIC", L"&Name", SS_LEFT, 0, 278, 16, 110, 20},
    {kIdName, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, 390, 12, 458, 24},
    {kNoId, L"STATIC", L"&Host", SS_LEFT, 0, 278, 48, 110, 20},
    {kIdHost, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, 390, 44, 458, 24},
    {kNoId, L"STATIC", L"&Open sequence", SS_LEFT, 0, 278, 80, 110, 20},
    {kIdOpen, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, WS_EX_CLIENTEDGE, 390, 76, 458, 24},
    {kNoId, L"STATIC", L"&Close sequence", SS_LEFT, 0, 278, 112, 110, 20},
    {kIdClose, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, WS_EX_CLIENTEDGE, 390, 108, 458, 24},
    {kIdShow, L"BUTTON", L"Sho&w the sequences", WS_TABSTOP | BS_AUTOCHECKBOX, 0, 390, 136, 458, 20},
    {kNoId, L"STATIC", L"&Probe port", SS_LEFT, 0, 278, 168, 110, 20},
    {kIdProbe, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_NUMBER, WS_EX_CLIENTEDGE, 390, 164, 458, 24},
    {kIdStatus, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, 0, 278, 198, 570, 72},
    {IDOK, L"BUTTON", L"&Save", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 664, 280, 88, 28},
    {IDCANCEL, L"BUTTON", L"Close", WS_TABSTOP | BS_PUSHBUTTON, 0, 760, 280, 88, 28},
    // Sources from GitHub: a list, and the gh account and the link of the one chosen.
    {kNoId, L"STATIC", L"", SS_ETCHEDHORZ, 0, 12, 320, 836, 2},
    {kNoId, L"STATIC", L"Sources from GitHub", SS_LEFT | SS_NOPREFIX, 0, 12, 330, 250, 20},
    {kIdSources, L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, WS_EX_CLIENTEDGE, 12, 352, 250, 84},
    {kIdNewSource, L"BUTTON", L"N&ew", WS_TABSTOP | BS_PUSHBUTTON, 0, 12, 446, 90, 28},
    {kIdRemoveSource, L"BUTTON", L"Remo&ve", WS_TABSTOP | BS_PUSHBUTTON, 0, 112, 446, 90, 28},
    {kNoId, L"STATIC", L"Accoun&t", SS_LEFT, 0, 278, 356, 110, 20},
    {kIdAccount, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, 390, 352, 458, 24},
    {kNoId, L"STATIC", L"Lin&k", SS_LEFT, 0, 278, 388, 110, 20},
    {kIdLink, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, 390, 384, 458, 24},
    {kIdSourceStatus, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, 0, 278, 412, 476, 62},
    {kIdSaveSource, L"BUTTON", L"Save so&urce", WS_TABSTOP | BS_PUSHBUTTON, 0, 760, 446, 88, 28},
    {kNoId, L"STATIC", L"", SS_ETCHEDHORZ, 0, 12, 486, 836, 2},
    {kIdStartup, L"BUTTON", L"Start Pulsa when I sign &in", WS_TABSTOP | BS_AUTOCHECKBOX, 0, 12, 498, 250, 22},
    {kIdStartupStatus, L"STATIC", L"", SS_LEFT | SS_NOPREFIX | SS_CENTERIMAGE, 0, 278, 498, 570, 22},
}};

struct App {
    HWND hwnd = nullptr;
    std::array<HWND, kControls.size()> controls{};
    HFONT font = nullptr;
    HWND last_focus = nullptr;
    UINT dpi = USER_DEFAULT_SCREEN_DPI;
    wchar_t password_char = L'*';
    std::optional<pulsa::settings::Editor> editor;
    std::optional<std::size_t> editing;  // the site in the form; none for a new one
    std::optional<std::size_t> source;   // the source in its fields; none for a new one
    bool checking = false;               // a source is being checked through gh
};

App g;

std::string narrow(std::wstring_view text) {
    if (text.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring widen(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

HWND control(int id) { return GetDlgItem(g.hwnd, id); }

std::string get_text(int id) {
    HWND from = control(id);
    std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(from)), L'\0');
    if (!text.empty()) {
        GetWindowTextW(from, text.data(), static_cast<int>(text.size()) + 1);
    }
    return narrow(text);
}

void set_text(int id, std::string_view text) { SetWindowTextW(control(id), widen(text).c_str()); }

void refresh_startup(std::optional<bool> enable = std::nullopt) {
    auto state = pulsa::settings::startup(g.editor->folder(), enable);
    set_text(kIdStartupStatus, state ? "" : state.error());
    if (!state && enable.has_value()) {
        // A failed change must not leave the checkbox in the requested state.
        state = pulsa::settings::startup(g.editor->folder());
    }
    SendMessageW(control(kIdStartup), BM_SETCHECK, state.value_or(false) ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(control(kIdStartup), state.has_value());
}

void show_sequences(bool show) {
    for (int id : {kIdOpen, kIdClose}) {
        SendMessageW(control(id), EM_SETPASSWORDCHAR, show ? 0 : static_cast<WPARAM>(g.password_char), 0);
        InvalidateRect(control(id), nullptr, TRUE);
    }
}

int field_control(Field field) {
    switch (field) {
        case Field::name: return kIdName;
        case Field::host: return kIdHost;
        case Field::open: return kIdOpen;
        case Field::close: return kIdClose;
        case Field::probe: return kIdProbe;
        case Field::none: break;
    }
    return kIdName;
}

void fill_list(std::optional<std::size_t> select) {
    HWND list = control(kIdList);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (const pulsa::settings::Entry& entry : g.editor->entries()) {
        std::wstring label = widen(pulsa::settings::entry_label(entry));
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    SendMessageW(list, LB_SETCURSEL, select ? static_cast<WPARAM>(*select) : static_cast<WPARAM>(-1), 0);
}

// Puts a site in the form, or empties it for a new one. The sequences are hidden again.
void load_form(std::optional<std::size_t> index) {
    g.editing = index;
    const Form form = g.editor->form(index);
    set_text(kIdName, form.name);
    set_text(kIdHost, form.host);
    set_text(kIdOpen, form.open);
    set_text(kIdClose, form.close);
    set_text(kIdProbe, form.probe);
    SendMessageW(control(kIdShow), BM_SETCHECK, BST_UNCHECKED, 0);
    show_sequences(false);
    const bool editable = g.editor->editable(index);
    for (int id : {kIdName, kIdHost, kIdOpen, kIdClose, kIdProbe}) {
        SendMessageW(control(id), EM_SETREADONLY, editable ? FALSE : TRUE, 0);
    }
    EnableWindow(control(IDOK), editable ? TRUE : FALSE);
    EnableWindow(control(kIdRemove), index && editable ? TRUE : FALSE);
    set_text(kIdStatus, g.editor->note(index));
}

void on_save() {
    const Form form{get_text(kIdName), get_text(kIdHost), get_text(kIdOpen), get_text(kIdClose), get_text(kIdProbe)};
    auto saved = g.editor->save(g.editing, form);
    if (!saved) {
        set_text(kIdStatus, saved.error().message);
        SetFocus(control(field_control(saved.error().field)));
        return;
    }
    const std::optional<std::size_t> index = g.editor->index_of(*saved);
    fill_list(index);
    load_form(index);
    set_text(kIdStatus, "Saved.");
}

void on_remove() {
    if (!g.editing) {
        set_text(kIdStatus, "Choose a site first.");
        return;
    }
    const std::wstring question = L"Remove " + widen(g.editor->entries()[*g.editing].name) + L"?";
    if (MessageBoxW(g.hwnd, question.c_str(), kTitle, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
    }
    auto removed = g.editor->remove(*g.editing);
    if (!removed) {
        set_text(kIdStatus, removed.error());
        return;
    }
    fill_list(std::nullopt);
    load_form(std::nullopt);
    set_text(kIdStatus, "Removed.");
}

void fill_sources(std::optional<std::size_t> select) {
    HWND list = control(kIdSources);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (const pulsa::settings::SourceEntry& entry : g.editor->sources()) {
        std::wstring label = widen(pulsa::settings::source_label(entry));
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    SendMessageW(list, LB_SETCURSEL, select ? static_cast<WPARAM>(*select) : static_cast<WPARAM>(-1), 0);
}

// What the Sources section lets me do: nothing while gh is checking, nothing but New on a source of
// pulsa.yaml.
void enable_source_controls() {
    const bool chosen = g.source && *g.source < g.editor->sources().size();
    const bool own = !chosen || g.editor->sources()[*g.source].own;
    for (int id : {kIdAccount, kIdLink}) {
        SendMessageW(control(id), EM_SETREADONLY, own && !g.checking ? FALSE : TRUE, 0);
    }
    EnableWindow(control(kIdSaveSource), own && !g.checking ? TRUE : FALSE);
    EnableWindow(control(kIdRemoveSource), chosen && own && !g.checking ? TRUE : FALSE);
    EnableWindow(control(kIdNewSource), g.checking ? FALSE : TRUE);
    EnableWindow(control(kIdSources), g.checking ? FALSE : TRUE);
}

// Puts a source in its fields, or empties them for a new one, and says how it stands.
void load_source(std::optional<std::size_t> index) {
    g.source = index;
    const bool chosen = index && *index < g.editor->sources().size();
    const pulsa::settings::SourceEntry entry = chosen ? g.editor->sources()[*index] : pulsa::settings::SourceEntry{};
    set_text(kIdAccount, entry.account);
    set_text(kIdLink, entry.link);
    enable_source_controls();
    if (!chosen) {
        set_text(kIdSourceStatus, "New source: the gh account that can open the file, and the link to it as GitHub shows it.");
    } else if (!entry.own) {
        set_text(kIdSourceStatus, entry.status + " It is written by hand in pulsa.yaml; change it there.");
    } else {
        set_text(kIdSourceStatus, entry.status);
    }
}

// Reads the file through gh on a thread of its own: gh can take a while, and the window keeps answering.
void on_save_source() {
    if (g.checking) {
        return;
    }
    const std::string replacing = g.source && *g.source < g.editor->sources().size()
                                      ? g.editor->sources()[*g.source].name
                                      : std::string{};
    std::string account = get_text(kIdAccount);
    std::string link = get_text(kIdLink);
    g.checking = true;
    enable_source_controls();
    set_text(kIdSourceStatus, "Checking with gh\u2026");
    std::thread([hwnd = g.hwnd, folder = g.editor->folder(), replacing, account = std::move(account),
                 link = std::move(link)] {
        pulsa::GhFetcher fetcher;
        auto result = std::make_unique<pulsa::settings::SourceCheck>(
            pulsa::settings::check_source(folder, replacing, account, link, fetcher));
        if (PostMessageW(hwnd, kMsgSourceChecked, 0, reinterpret_cast<LPARAM>(result.get()))) {
            result.release();
        }
    }).detach();
}

void on_source_checked(std::unique_ptr<pulsa::settings::SourceCheck> result) {
    const std::string account = get_text(kIdAccount);
    const std::string link = get_text(kIdLink);
    g.checking = false;
    const std::optional<std::string> problem = g.editor->load();
    fill_list(std::nullopt);
    load_form(std::nullopt);
    const std::optional<std::size_t> index =
        result->ok ? g.editor->source_index(result->name) : g.source;
    fill_sources(index);
    load_source(index);
    if (!result->ok) {
        // Keep what was typed, so it can be corrected.
        set_text(kIdAccount, account);
        set_text(kIdLink, link);
        SetFocus(control(account.empty() ? kIdAccount : kIdLink));
    }
    set_text(kIdSourceStatus, problem ? "The configuration has an error: " + *problem : result->message);
}

void on_remove_source() {
    if (!g.source) {
        return;
    }
    const pulsa::settings::SourceEntry entry = g.editor->sources()[*g.source];
    const std::wstring question = L"Remove the source " + widen(entry.name) + L"? Its sites leave Pulsa.";
    if (MessageBoxW(g.hwnd, question.c_str(), kTitle, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
    }
    if (auto removed = g.editor->remove_source_at(*g.source); !removed) {
        set_text(kIdSourceStatus, removed.error());
        return;
    }
    fill_list(std::nullopt);
    load_form(std::nullopt);
    fill_sources(std::nullopt);
    load_source(std::nullopt);
    set_text(kIdSourceStatus, "Removed the source " + entry.name + ".");
}

void on_command(int id, int notification) {
    switch (id) {
        case kIdList:
            if (notification == LBN_SELCHANGE) {
                const auto selected = SendMessageW(control(kIdList), LB_GETCURSEL, 0, 0);
                load_form(selected == LB_ERR ? std::nullopt : std::optional<std::size_t>{static_cast<std::size_t>(selected)});
            }
            return;
        case kIdAdd:
            fill_list(std::nullopt);
            load_form(std::nullopt);
            set_text(kIdStatus, "New site: fill it in and save.");
            SetFocus(control(kIdName));
            return;
        case kIdRemove:
            on_remove();
            return;
        case kIdSources:
            if (notification == LBN_SELCHANGE && !g.checking) {
                const auto selected = SendMessageW(control(kIdSources), LB_GETCURSEL, 0, 0);
                load_source(selected == LB_ERR ? std::nullopt : std::optional<std::size_t>{static_cast<std::size_t>(selected)});
            }
            return;
        case kIdNewSource:
            fill_sources(std::nullopt);
            load_source(std::nullopt);
            SetFocus(control(kIdAccount));
            return;
        case kIdRemoveSource:
            on_remove_source();
            return;
        case kIdSaveSource:
            on_save_source();
            return;
        case kIdShow:
            show_sequences(SendMessageW(control(kIdShow), BM_GETCHECK, 0, 0) == BST_CHECKED);
            return;
        case kIdStartup:
            if (notification == BN_CLICKED && IsWindowEnabled(control(kIdStartup))) {
                refresh_startup(SendMessageW(control(kIdStartup), BM_GETCHECK, 0, 0) == BST_CHECKED);
            }
            return;
        case IDOK:
            // Enter adds the source when the focus is in its row, and saves the site anywhere else.
            if (GetFocus() == control(kIdAccount) || GetFocus() == control(kIdLink)) {
                on_save_source();
            } else {
                on_save();
            }
            return;
        case IDCANCEL:
            DestroyWindow(g.hwnd);
            return;
        default:
            return;
    }
}

int scaled(int value) { return MulDiv(value, static_cast<int>(g.dpi), USER_DEFAULT_SCREEN_DPI); }

void layout() {
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, g.dpi);
    HFONT font = CreateFontIndirectW(&metrics.lfMessageFont);
    for (std::size_t i = 0; i < kControls.size(); ++i) {
        const Control& c = kControls[i];
        MoveWindow(g.controls[i], scaled(c.x), scaled(c.y), scaled(c.width), scaled(c.height), TRUE);
        SendMessageW(g.controls[i], WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    if (g.font != nullptr) {
        DeleteObject(g.font);
    }
    g.font = font;
}

void fit_window_to_client() {
    RECT frame{0, 0, scaled(kClientWidth), scaled(kClientHeight)};
    AdjustWindowRectExForDpi(&frame, kWindowStyle, FALSE, 0, g.dpi);
    SetWindowPos(g.hwnd, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void create_controls(HINSTANCE instance) {
    for (std::size_t i = 0; i < kControls.size(); ++i) {
        const Control& c = kControls[i];
        g.controls[i] = CreateWindowExW(c.ex_style, c.window_class, c.text, c.style | WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, g.hwnd,
                                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(c.id)), instance, nullptr);
    }
    g.password_char = static_cast<wchar_t>(SendMessageW(control(kIdOpen), EM_GETPASSWORDCHAR, 0, 0));
    SendMessageW(control(kIdName), EM_SETLIMITTEXT, pulsa::kMaxNameLength, 0);
    SendMessageW(control(kIdHost), EM_SETLIMITTEXT, pulsa::kMaxHostLength, 0);
    SendMessageW(control(kIdProbe), EM_SETLIMITTEXT, 5, 0);
    SendMessageW(control(kIdAccount), EM_SETLIMITTEXT, 100, 0);
    SendMessageW(control(kIdLink), EM_SETLIMITTEXT, 2048, 0);
}

// The window's last position, as the left and top of its normal place in workspace coordinates.
struct Place {
    LONG left;
    LONG top;
};

void save_place(HWND hwnd) {
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    if (!GetWindowPlacement(hwnd, &placement)) {
        return;
    }
    const Place place{placement.rcNormalPosition.left, placement.rcNormalPosition.top};
    RegSetKeyValueW(HKEY_CURRENT_USER, kPlaceKey, kPlaceValue, REG_BINARY, &place, sizeof(place));
}

// Moves the window, at its own size, to where it was last closed. Windows brings it back on screen
// when that place is on no monitor any more, and a monitor with another scale resizes it.
void restore_place(HWND hwnd) {
    Place place{};
    DWORD size = sizeof(place);
    DWORD type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kPlaceKey, kPlaceValue, RRF_RT_REG_BINARY, &type, &place, &size) != ERROR_SUCCESS ||
        size != sizeof(place)) {
        return;
    }
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    if (!GetWindowPlacement(hwnd, &placement)) {
        return;
    }
    RECT& normal = placement.rcNormalPosition;
    OffsetRect(&normal, place.left - normal.left, place.top - normal.top);
    placement.showCmd = SW_HIDE;
    SetWindowPlacement(hwnd, &placement);
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
        case WM_CREATE: {
            g.hwnd = hwnd;
            g.dpi = GetDpiForWindow(hwnd);
            create_controls(reinterpret_cast<const CREATESTRUCTW*>(lparam)->hInstance);
            fit_window_to_client();
            layout();
            const std::optional<std::string> problem = g.editor->load();
            fill_list(std::nullopt);
            load_form(std::nullopt);
            fill_sources(std::nullopt);
            load_source(std::nullopt);
            refresh_startup();
            if (problem) {
                set_text(kIdStatus, "The configuration has an error: " + *problem);
            }
            return 0;
        }
        case kMsgSourceChecked:
            on_source_checked(std::unique_ptr<pulsa::settings::SourceCheck>(
                reinterpret_cast<pulsa::settings::SourceCheck*>(lparam)));
            return 0;
        case WM_COMMAND:
            on_command(LOWORD(wparam), HIWORD(wparam));
            return 0;
        case WM_DPICHANGED: {
            g.dpi = HIWORD(wparam);
            const auto* suggested = reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            layout();
            return 0;
        }
        // A window that is not a dialog keeps track of the focus itself.
        case WM_ACTIVATE:
            if (LOWORD(wparam) == WA_INACTIVE) {
                HWND focus = GetFocus();
                if (focus != nullptr && IsChild(hwnd, focus)) {
                    g.last_focus = focus;
                }
            } else {
                refresh_startup();
            }
            return 0;
        case WM_SETFOCUS:
            SetFocus(g.last_focus != nullptr ? g.last_focus : control(kIdList));
            return 0;
        case WM_DESTROY:
            save_place(hwnd);
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void report(const std::wstring& text) { MessageBoxW(nullptr, text.c_str(), kTitle, MB_OK | MB_ICONERROR); }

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
            report(L"Usage: pulsa-settings [--config-dir FOLDER]");
            return 2;
        }
    }
    LocalFree(argv);

    // One copy edits the files. A second one brings the first to the front and leaves.
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (mutex == nullptr || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND first = FindWindowW(kClassName, nullptr); first != nullptr) {
            if (IsIconic(first)) {
                ShowWindow(first, SW_RESTORE);
            }
            SetForegroundWindow(first);
        }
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
    g.editor.emplace(*folder);

    INITCOMMONCONTROLSEX classes{sizeof(classes), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&classes);

    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(COLOR_3DFACE + 1));
    window_class.lpszClassName = kClassName;
    RegisterClassExW(&window_class);

    HWND hwnd = CreateWindowExW(0, kClassName, kTitle, kWindowStyle, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, nullptr,
                                nullptr, instance, nullptr);
    if (hwnd == nullptr) {
        return 1;
    }
    restore_place(hwnd);
    ShowWindow(hwnd, SW_SHOWNORMAL);

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(hwnd, &message)) {
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (g.font != nullptr) {
        DeleteObject(g.font);
    }
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}
