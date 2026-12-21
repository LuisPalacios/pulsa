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
#include "pulsa/version.hpp"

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
constexpr wchar_t kTitle[] = L"Pulsa Settings";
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

constexpr int kIdImport = 160;
constexpr int kIdBack = 161;
constexpr int kIdDetails = 162;
constexpr int kIdSavedImports = 163;
constexpr int kClientWidth = 720;
constexpr int kFooter = 428;
constexpr int kClientHeight = kFooter + 54;
constexpr DWORD kWindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
constexpr DWORD kList = WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT;
constexpr DWORD kEdit = WS_TABSTOP | ES_AUTOHSCROLL;
constexpr DWORD kButton = WS_TABSTOP | BS_PUSHBUTTON;
constexpr DWORD kText = SS_LEFT | SS_NOPREFIX;
constexpr UINT_PTR kStateTimer = 1;

// Both pages keep their controls, including unsaved edits. Coordinates are logical pixels at 96 dpi.
enum class Page { sites, github, shared };

struct Control {
    Page page;
    int id;
    const wchar_t* window_class;
    const wchar_t* text;
    DWORD style;
    int x, y, width, height;
};

constexpr auto kControls = std::to_array<Control>({
    {Page::sites, kNoId, L"STATIC", L"Sites", kText, 22, 16, 212, 25},
    {Page::sites, kIdList, L"LISTBOX", L"", kList | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS, 27, 57, 202, 222},
    {Page::sites, kIdAdd, L"BUTTON", L"&Add", kButton, 22, 298, 84, 32},
    {Page::sites, kIdRemove, L"BUTTON", L"&Remove", kButton, 114, 298, 90, 32},
    {Page::sites, kIdDetails, L"STATIC", L"Site details", kText, 256, 16, 442, 25},
    {Page::sites, kNoId, L"STATIC", L"&Name", SS_LEFT, 256, 58, 112, 22},
    {Page::sites, kIdName, L"EDIT", L"", kEdit, 382, 58, 306, 20},
    {Page::sites, kNoId, L"STATIC", L"&Host", SS_LEFT, 256, 102, 112, 22},
    {Page::sites, kIdHost, L"EDIT", L"", kEdit, 382, 102, 306, 20},
    {Page::sites, kNoId, L"STATIC", L"&Open sequence", SS_LEFT, 256, 146, 112, 22},
    {Page::sites, kIdOpen, L"EDIT", L"", kEdit | ES_PASSWORD, 382, 146, 306, 20},
    {Page::sites, kNoId, L"STATIC", L"&Close sequence", SS_LEFT, 256, 190, 112, 22},
    {Page::sites, kIdClose, L"EDIT", L"", kEdit | ES_PASSWORD, 382, 190, 306, 20},
    {Page::sites, kIdShow, L"BUTTON", L"Sho&w the sequences", WS_TABSTOP | BS_AUTOCHECKBOX, 372, 221, 326, 22},
    {Page::sites, kNoId, L"STATIC", L"&Probe port", SS_LEFT, 256, 258, 112, 22},
    {Page::sites, kIdProbe, L"EDIT", L"", kEdit | ES_NUMBER, 382, 258, 306, 20},
    {Page::sites, IDOK, L"BUTTON", L"&Save", WS_TABSTOP | BS_DEFPUSHBUTTON, 522, 298, 84, 32},
    {Page::sites, IDCANCEL, L"BUTTON", L"Close", kButton, 614, 298, 84, 32},
    {Page::sites, kIdStatus, L"STATIC", L"", kText, 22, 334, 676, 36},
    {Page::sites, kIdImport, L"BUTTON", L"Import sites from &GitHub", kButton, 22, 372, 676, 42},

    {Page::github, kNoId, L"STATIC", L"Import sites from GitHub", kText, 22, 16, 676, 25},
    {Page::github, kNoId, L"STATIC", L"gh Accoun&t:", SS_LEFT, 22, 58, 106, 22},
    {Page::github, kIdAccount, L"EDIT", L"", kEdit, 144, 58, 544, 20},
    {Page::github, kNoId, L"STATIC", L"Raw Lin&k:", SS_LEFT, 22, 102, 106, 22},
    {Page::github, kIdLink, L"EDIT", L"", kEdit, 144, 102, 544, 20},
    {Page::github, kIdSourceStatus, L"STATIC", L"", kText, 22, 148, 570, 60},
    {Page::github, kIdSaveSource, L"BUTTON", L"&Import", kButton, 614, 140, 84, 32},
    {Page::github, kIdSavedImports, L"STATIC", L"Saved imports", kText, 22, 212, 676, 25},
    {Page::github, kIdSources, L"LISTBOX", L"", kList, 27, 251, 666, 98},
    {Page::github, kIdNewSource, L"BUTTON", L"&New", kButton, 22, 370, 84, 32},
    {Page::github, kIdRemoveSource, L"BUTTON", L"Remo&ve", kButton, 114, 370, 90, 32},
    {Page::github, kIdBack, L"BUTTON", L"Close", kButton, 614, 370, 84, 32},

    {Page::shared, kIdStartup, L"BUTTON", L"Start Pulsa when I sign &in", WS_TABSTOP | BS_AUTOCHECKBOX, 22, 444, 230, 22},
    {Page::shared, kIdStartupStatus, L"STATIC", L"", kText | SS_CENTERIMAGE, 256, 434, 442, 42},
});

struct App {
    HWND hwnd = nullptr;
    std::array<HWND, kControls.size()> controls{};
    HFONT font = nullptr;
    HFONT heading = nullptr;
    Page page = Page::sites;
    bool standard = false;
    bool contrast = false;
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
    if (!g.standard) return;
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
    set_text(kIdDetails, index ? "Site details" : "New site");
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
    EnableWindow(control(kIdBack), !g.checking);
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
    set_text(kIdSaveSource, chosen ? "&Update" : "&Import");
    if (!chosen) {
        set_text(kIdSourceStatus, "I'll use “gh” to download the link. Paste it exactly as shown in GitHub.");
    } else if (!entry.own) {
        set_text(kIdSourceStatus, entry.status + " It is written by hand in pulsa.yaml; change it there.");
    } else {
        set_text(kIdSourceStatus, entry.status);
    }
}

// Reads the file through gh on a thread of its own: gh can take a while, and the window keeps answering.
void on_save_source() {
    if (g.checking || !IsWindowEnabled(control(kIdSaveSource))) {
        return;
    }
    const std::string replacing = g.source && *g.source < g.editor->sources().size()
                                      ? g.editor->sources()[*g.source].name
                                      : std::string{};
    std::string account = get_text(kIdAccount);
    std::string link = get_text(kIdLink);
    const auto suffix = link.find_first_of("?#");
    if (suffix != std::string::npos) {
        link.resize(suffix);
        set_text(kIdLink, link);
    }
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

void change_page(Page page) {
    if (g.checking) return;
    g.page = page;
    for (std::size_t i = 0; i < kControls.size(); ++i) {
        const auto& c = kControls[i];
        if (c.page != Page::shared) {
            ShowWindow(g.controls[i], c.page == page ? SW_SHOWNA : SW_HIDE);
        }
    }
    SendMessageW(control(kIdShow), BM_SETCHECK, BST_UNCHECKED, 0);
    show_sequences(false);
    g.last_focus = page == Page::github ? control(kIdAccount) : control(kIdImport);
    SetFocus(g.last_focus);
    InvalidateRect(g.hwnd, nullptr, TRUE);
}

// Imports can shift indices. Preserve an editable draft by its original site name, never its position.
std::optional<std::string> selected_name() {
    if (!g.editing) return std::nullopt;
    return g.editor->entries()[*g.editing].name;
}

void refresh_sites(const std::optional<std::string>& name) {
    const auto index = name ? g.editor->index_of(*name) : std::nullopt;
    fill_list(index);
    if (!name || (index && g.editor->editable(index) && IsWindowEnabled(control(IDOK)))) {
        g.editing = index;
    } else {
        load_form(index);
    }
}

void on_source_checked(std::unique_ptr<pulsa::settings::SourceCheck> result) {
    const std::string account = get_text(kIdAccount);
    const std::string link = get_text(kIdLink);
    g.checking = false;
    const auto site = selected_name();
    const std::optional<std::string> problem = g.editor->load();
    refresh_sites(site);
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
    const auto site = selected_name();
    if (auto removed = g.editor->remove_source_at(*g.source); !removed) {
        set_text(kIdSourceStatus, removed.error());
        return;
    }
    refresh_sites(site);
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
        case kIdImport:
            change_page(Page::github);
            return;
        case kIdBack:
            change_page(Page::sites);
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
            if (g.page == Page::github) {
                on_save_source();
            } else if (IsWindowEnabled(control(IDOK))) {
                on_save();
            }
            return;
        case IDCANCEL:
            if (g.page == Page::github) {
                change_page(Page::sites);
            } else {
                DestroyWindow(g.hwnd);
            }
            return;
        default:
            return;
    }
}

int scaled(int value) { return MulDiv(value, static_cast<int>(g.dpi), USER_DEFAULT_SCREEN_DPI); }

constexpr COLORREF kTeal = RGB(19, 108, 114);
constexpr COLORREF kBorder = RGB(202, 211, 221);
constexpr COLORREF kMuted = RGB(245, 247, 250);
constexpr COLORREF kInk = RGB(24, 34, 51);

void rounded(HDC dc, RECT rect, COLORREF fill, COLORREF border, int radius = 6) {
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, fill);
    SetDCPenColor(dc, border);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, scaled(radius * 2), scaled(radius * 2));
}

void paint_form(HDC dc) {
    const int saved = SaveDC(dc);
    if (g.standard && !g.contrast) {
        RECT footer{0, scaled(kFooter), scaled(kClientWidth), scaled(kClientHeight)};
        SetDCBrushColor(dc, kMuted);
        FillRect(dc, &footer, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        footer.bottom = footer.top + 1;
        SetDCBrushColor(dc, kBorder);
        FillRect(dc, &footer, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
    for (const Control& c : kControls) {
        if (c.page != g.page) continue;
        const bool list = c.id == kIdList || c.id == kIdSources;
        if (!list && std::wstring_view{c.window_class} != L"EDIT") continue;
        const int x = list ? 5 : 10;
        const int y = list ? 5 : 6;
        RECT rect{scaled(c.x - x), scaled(c.y - y), scaled(c.x + c.width + x), scaled(c.y + c.height + y)};
        const auto edge = g.contrast ? GetSysColor(COLOR_WINDOWTEXT) : GetFocus() == control(c.id) ? kTeal : kBorder;
        rounded(dc, rect, GetSysColor(COLOR_WINDOW), edge);
    }
    RestoreDC(dc, saved);
}

void paint_site(const DRAWITEMSTRUCT& row) {
    if (row.itemID >= g.editor->entries().size()) return;
    const auto dc = row.hDC;
    const int saved = SaveDC(dc);
    const bool selected = (row.itemState & ODS_SELECTED) != 0;
    RECT rect = row.rcItem;
    FillRect(dc, &rect, GetSysColorBrush(COLOR_WINDOW));
    if (selected) {
        InflateRect(&rect, 0, -scaled(1));
        const auto color = g.contrast ? GetSysColor(COLOR_HIGHLIGHT) : RGB(223, 241, 240);
        rounded(dc, rect, color, color);
        if (!g.contrast) {
            RECT stripe{rect.left, rect.top + scaled(6), rect.left + scaled(3), rect.bottom - scaled(6)};
            rounded(dc, stripe, kTeal, kTeal, 2);
        }
    }
    const auto state = g.editor->state(row.itemID);
    using enum pulsa::settings::SiteState;
    const auto color = state == open ? RGB(39, 133, 92) : state == closed ? RGB(183, 93, 97) :
                       state == busy ? RGB(140, 191, 195) : RGB(130, 139, 151);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, g.contrast ? GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT) : kInk);
    SelectObject(dc, g.font);
    RECT text = row.rcItem;
    text.left += scaled(12);
    text.right -= scaled(12);
    if (g.contrast) {
        const wchar_t* status = state == open ? L"Open" : state == closed ? L"Closed" :
                                state == busy ? L"Busy" : L"Unknown";
        DrawTextW(dc, status, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
        text.right -= scaled(70);
    } else {
        const int mid = (text.top + text.bottom) / 2;
        const int r = scaled(5);
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, GetStockObject(NULL_PEN));
        SetDCBrushColor(dc, color);
        Ellipse(dc, text.right - 2 * r, mid - r, text.right + 1, mid + r + 1);
        text.right -= scaled(22);
    }
    const auto label = widen(g.editor->entries()[row.itemID].name);
    DrawTextW(dc, label.c_str(), -1, &text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    if ((row.itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS) DrawFocusRect(dc, &rect);
    RestoreDC(dc, saved);
}

// Keep native push buttons for keyboard navigation, default actions and accessibility.
LRESULT paint_button(const NMCUSTOMDRAW& draw) {
    const auto id = draw.hdr.idFrom;
    if (g.contrast || draw.dwDrawStage != CDDS_PREPAINT || id == kIdShow || id == kIdStartup) {
        return CDRF_DODEFAULT;
    }
    const HDC dc = draw.hdc;
    const int saved = SaveDC(dc);
    const bool active = IsWindowEnabled(draw.hdr.hwndFrom);
    const bool primary = (id == IDOK || id == kIdSaveSource) && active;
    const bool hot = (draw.uItemState & (CDIS_HOT | CDIS_SELECTED)) != 0;
    const auto fill = primary ? (hot ? RGB(14, 88, 94) : kTeal) :
                      hot ? RGB(230, 240, 244) : id == kIdImport ? kMuted : GetSysColor(COLOR_WINDOW);
    RECT rect = draw.rc;
    FillRect(dc, &rect, GetSysColorBrush(COLOR_WINDOW));
    rounded(dc, rect, fill, primary ? fill : kBorder);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, primary ? RGB(255, 255, 255) : active ? kInk : GetSysColor(COLOR_GRAYTEXT));
    SelectObject(dc, g.font);
    UINT format = DT_SINGLELINE | DT_VCENTER;
    if (SendMessageW(g.hwnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEACCEL) format |= DT_HIDEPREFIX;
    if (id == kIdImport) {
        const int y = (rect.top + rect.bottom) / 2;
        auto mark = [&](int x, int dy, bool start = false) {
            if (start) MoveToEx(dc, scaled(x), y + scaled(dy), nullptr);
            else LineTo(dc, scaled(x), y + scaled(dy));
        };
        SetDCPenColor(dc, kTeal);
        mark(23, -8, true); mark(23, 3);
        mark(18, -2, true); mark(23, 3); mark(29, -3);
        mark(16, 3, true); mark(16, 7); mark(30, 7); mark(30, 2);
        mark(652, -5, true); mark(657, 0); mark(651, 6);
        rect.left += scaled(44);
    } else {
        format |= DT_CENTER;
    }
    wchar_t text[80]{};
    GetWindowTextW(draw.hdr.hwndFrom, text, 80);
    DrawTextW(dc, text, -1, &rect, format);
    if ((draw.uItemState & CDIS_FOCUS) && !(SendMessageW(g.hwnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
        rect = draw.rc;
        InflateRect(&rect, -scaled(4), -scaled(4));
        DrawFocusRect(dc, &rect);
    }
    RestoreDC(dc, saved);
    return CDRF_SKIPDEFAULT;
}

void layout() {
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, g.dpi);
    HIGHCONTRASTW contrast{sizeof(contrast)};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0);
    g.contrast = (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
    metrics.lfMessageFont.lfHeight = -scaled(14);
    HFONT font = CreateFontIndirectW(&metrics.lfMessageFont);
    metrics.lfMessageFont.lfWeight = FW_SEMIBOLD;
    metrics.lfMessageFont.lfHeight = -scaled(18);
    HFONT heading = CreateFontIndirectW(&metrics.lfMessageFont);
    for (std::size_t i = 0; i < kControls.size(); ++i) {
        const Control& c = kControls[i];
        MoveWindow(g.controls[i], scaled(c.x), scaled(c.y), scaled(c.width), scaled(c.height), TRUE);
        const bool title = c.y == 16 || c.id == kIdSavedImports;
        SendMessageW(g.controls[i], WM_SETFONT, reinterpret_cast<WPARAM>(title ? heading : font), TRUE);
    }
    if (g.font != nullptr) {
        DeleteObject(g.font);
    }
    if (g.heading) DeleteObject(g.heading);
    g.heading = heading;
    g.font = font;
    SendMessageW(control(kIdList), LB_SETITEMHEIGHT, 0, scaled(38));
    InvalidateRect(g.hwnd, nullptr, TRUE);
}

void fit_window_to_client() {
    RECT frame{0, 0, scaled(kClientWidth), scaled(g.standard ? kClientHeight : kFooter)};
    AdjustWindowRectExForDpi(&frame, kWindowStyle, FALSE, 0, g.dpi);
    SetWindowPos(g.hwnd, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void create_controls(HINSTANCE instance) {
    for (std::size_t i = 0; i < kControls.size(); ++i) {
        const Control& c = kControls[i];
        const bool visible = c.page == g.page || (c.page == Page::shared && g.standard);
        const DWORD style = c.style | WS_CHILD | (visible ? WS_VISIBLE : 0U);
        g.controls[i] = CreateWindowExW(0, c.window_class, c.text, style, 0, 0, 0, 0, g.hwnd,
                                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(c.id)), instance, nullptr);
    }
    EnableWindow(control(kIdStartup), g.standard);
    SendMessageW(control(kIdAccount), EM_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(L"GitHub username"));
    SendMessageW(control(kIdLink), EM_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(L"GitHub file URL or raw link"));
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
            std::optional<std::size_t> first;
            if (!g.editor->entries().empty()) first = 0;
            fill_list(first);
            load_form(first);
            fill_sources(std::nullopt);
            SetTimer(hwnd, kStateTimer, 400, nullptr);
            load_source(std::nullopt);
            refresh_startup();
            if (problem) {
                set_text(kIdStatus, "The configuration has an error: " + *problem);
            }
            return 0;
        }
        case WM_MEASUREITEM:
            reinterpret_cast<MEASUREITEMSTRUCT*>(lparam)->itemHeight = static_cast<UINT>(scaled(38));
            return TRUE;
        case WM_DRAWITEM:
            if (wparam == kIdList) {
                paint_site(*reinterpret_cast<const DRAWITEMSTRUCT*>(lparam));
                return TRUE;
            }
            break;
        case WM_NOTIFY:
            if (reinterpret_cast<const NMHDR*>(lparam)->code == NM_CUSTOMDRAW) {
                return paint_button(*reinterpret_cast<const NMCUSTOMDRAW*>(lparam));
            }
            break;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            const HDC dc = BeginPaint(hwnd, &paint);
            paint_form(dc);
            EndPaint(hwnd, &paint);
            return 0;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            if (g.contrast) break;
            const auto dc = reinterpret_cast<HDC>(wparam);
            const int id = GetDlgCtrlID(reinterpret_cast<HWND>(lparam));
            const bool footer = id == kIdStartup || id == kIdStartupStatus;
            const auto bg = footer ? kMuted : GetSysColor(COLOR_WINDOW);
            SetBkColor(dc, bg);
            SetDCBrushColor(dc, bg);
            SetTextColor(dc, id == kIdStatus || id == kIdSourceStatus ? RGB(69, 84, 105) : kInk);
            return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        case WM_TIMER:
            if (wparam == kStateTimer && g.page == Page::sites && !IsIconic(hwnd) && g.editor->refresh_states()) {
                InvalidateRect(control(kIdList), nullptr, FALSE);
            }
            return 0;
        case kMsgSourceChecked:
            on_source_checked(std::unique_ptr<pulsa::settings::SourceCheck>(
                reinterpret_cast<pulsa::settings::SourceCheck*>(lparam)));
            return 0;
        case WM_COMMAND:
            if (HIWORD(wparam) == EN_SETFOCUS || HIWORD(wparam) == EN_KILLFOCUS) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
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
            SetFocus(g.last_focus && IsWindowVisible(g.last_focus) ? g.last_focus : control(g.page == Page::sites ? kIdList : kIdAccount));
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
    const auto standard = pulsa::config_folder();
    g.standard = standard && standard->is_absolute() &&
                 _wcsicmp(standard->lexically_normal().c_str(), folder->lexically_normal().c_str()) == 0;

    INITCOMMONCONTROLSEX classes{sizeof(classes), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&classes);

    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = instance;
    window_class.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(COLOR_WINDOW + 1));
    window_class.lpszClassName = kClassName;
    RegisterClassExW(&window_class);

    HWND hwnd = CreateWindowExW(0, kClassName, widen(pulsa::kSettingsTitle).c_str(), kWindowStyle | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, nullptr, nullptr, instance, nullptr);
    if (hwnd == nullptr) {
        return 1;
    }
    restore_place(hwnd);
    ShowWindow(hwnd, SW_SHOWNORMAL);

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_KEYDOWN && message.wParam == VK_RETURN &&
            (message.hwnd == control(kIdAccount) || message.hwnd == control(kIdLink))) {
            on_save_source();
            continue;
        }
        if (IsDialogMessageW(hwnd, &message)) {
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (g.font != nullptr) {
        DeleteObject(g.font);
    }
    if (g.heading) DeleteObject(g.heading);
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}
