// Pulsa settings prototype for Windows.
//
// This is a prototype, not product code. It answers one question of the design
// document (section 3.8): can the window that manages sites be a program of its
// own, started from the tray menu, with a native form, without elevation and
// without a third-party library?
//
// It sends no packet. The sites are invented. Its file is a throwaway format,
// one site per line with tabs between the fields: it is not the YAML of section 4.3.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <commctrl.h>
#include <shellapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Version 6 of the common controls: without it the form is drawn as in Windows 95.
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

constexpr wchar_t kClassName[] = L"PulsaSettingsPrototype";
constexpr wchar_t kMutexName[] = L"Local\\PulsaSettingsPrototype";
constexpr wchar_t kTitle[] = L"Pulsa settings prototype";

constexpr int kIdList = 100;
constexpr int kIdAdd = 101;
constexpr int kIdRemove = 102;
constexpr int kIdName = 110;
constexpr int kIdHost = 111;
constexpr int kIdSequence = 112;
constexpr int kIdShow = 113;
constexpr int kIdProbe = 114;
constexpr int kIdStatus = 120;
constexpr int kNoId = -1;

constexpr int kClientWidth = 560;
constexpr int kClientHeight = 278;
constexpr DWORD kWindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
constexpr size_t kMaxSites = 256;
constexpr size_t kMaxSteps = 32;

struct Site {
    std::wstring name;
    std::wstring host;
    std::wstring sequence;
    std::wstring probe;
};

// The form, in the order of the Tab key. Positions are for 96 dpi and are scaled.
struct Control {
    int id;
    const wchar_t* window_class;
    const wchar_t* text;
    DWORD style;
    DWORD ex_style;
    int x, y, width, height;
};

constexpr std::array<Control, 15> kControls{{
    {kIdList, L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, WS_EX_CLIENTEDGE, 12, 12, 180, 216},
    {kIdAdd, L"BUTTON", L"&Add", WS_TABSTOP | BS_PUSHBUTTON, 0, 12, 238, 86, 28},
    {kIdRemove, L"BUTTON", L"&Remove", WS_TABSTOP | BS_PUSHBUTTON, 0, 106, 238, 86, 28},
    {kNoId, L"STATIC", L"&Name", SS_LEFT, 0, 208, 16, 76, 20},
    {kIdName, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, 288, 12, 260, 24},
    {kNoId, L"STATIC", L"&Host", SS_LEFT, 0, 208, 48, 76, 20},
    {kIdHost, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, 288, 44, 260, 24},
    {kNoId, L"STATIC", L"Se&quence", SS_LEFT, 0, 208, 80, 76, 20},
    {kIdSequence, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, WS_EX_CLIENTEDGE, 288, 76, 260, 24},
    {kIdShow, L"BUTTON", L"Sho&w the sequence", WS_TABSTOP | BS_AUTOCHECKBOX, 0, 288, 104, 260, 20},
    {kNoId, L"STATIC", L"&Probe", SS_LEFT, 0, 208, 136, 76, 20},
    {kIdProbe, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, 288, 132, 260, 24},
    {kIdStatus, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, 0, 208, 166, 340, 60},
    {IDOK, L"BUTTON", L"&Save", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 372, 238, 84, 28},
    {IDCANCEL, L"BUTTON", L"Close", WS_TABSTOP | BS_PUSHBUTTON, 0, 464, 238, 84, 28},
}};

struct App {
    HWND hwnd = nullptr;
    std::array<HWND, kControls.size()> controls{};
    HFONT font = nullptr;
    HWND last_focus = nullptr;
    UINT dpi = USER_DEFAULT_SCREEN_DPI;
    wchar_t password_char = L'*';
    std::filesystem::path file;
    std::vector<Site> sites;
    int editing = -1;  // the site in the form, or -1 for a new one
    bool no_activate = false;
    std::ofstream log;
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

// The log names sites and counts steps. A host, a port or a sequence never reaches it.
void log_line(std::string_view text) {
    if (!g.log.is_open()) return;
    SYSTEMTIME now;
    GetLocalTime(&now);
    g.log << std::format("{:02}:{:02}:{:02}.{:03} {}\n", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, text);
    g.log.flush();
}

std::wstring trim(std::wstring_view text) {
    const auto is_space = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; };
    while (!text.empty() && is_space(text.front())) text.remove_prefix(1);
    while (!text.empty() && is_space(text.back())) text.remove_suffix(1);
    return std::wstring(text);
}

std::vector<std::wstring> words(std::wstring_view text) {
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start < text.size()) {
        const size_t end = std::min(text.find_first_of(L" \t", start), text.size());
        if (end > start) out.emplace_back(text.substr(start, end - start));
        start = end + 1;
    }
    return out;
}

// --- the file ------------------------------------------------------------------

std::vector<Site> read_file(const std::filesystem::path& file, int& ignored) {
    std::vector<Site> sites;
    ignored = 0;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;
        std::array<std::wstring, 4> fields;
        size_t start = 0;
        size_t count = 0;
        while (count < fields.size() && start <= line.size()) {
            const size_t tab = std::min(line.find('\t', start), line.size());
            fields[count++] = widen(std::string_view(line).substr(start, tab - start));
            start = tab + 1;
        }
        if (count < 3 || fields[0].empty() || sites.size() >= kMaxSites) {
            ++ignored;
            continue;
        }
        sites.push_back(Site{fields[0], fields[1], fields[2], fields[3]});
    }
    return sites;
}

// The whole file is written beside the old one and then takes its place, so a reader
// never finds half a file.
bool write_file(const std::vector<Site>& sites) {
    std::filesystem::path temporary = g.file;
    temporary += L".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << "# Pulsa prototype sites: name, host, sequence and probe, with tabs between them.\n";
        out << "# A throwaway format for the prototypes. It is not the format of the product.\n";
        for (const Site& site : sites) {
            out << narrow(site.name) << '\t' << narrow(site.host) << '\t' << narrow(site.sequence) << '\t' << narrow(site.probe) << '\n';
        }
        out.flush();
        if (!out.good()) return false;
    }
    const BOOL moved = MoveFileExW(temporary.c_str(), g.file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    log_line(std::format("file: saved sites={} replaced={}", sites.size(), moved));
    return moved != 0;
}

// --- validation, with the rules the loader of the product would apply ----------------

struct Problem {
    int field;
    std::wstring text;
};

// A step is "port/protocol". Returns what is wrong with it, or nothing.
std::wstring step_problem(std::wstring_view step) {
    const size_t slash = step.find(L'/');
    if (slash == std::wstring_view::npos) return L"write the protocol, as in 7000/udp";
    const std::wstring_view port = step.substr(0, slash);
    const std::wstring_view protocol = step.substr(slash + 1);
    const bool digits = !port.empty() && port.size() <= 5 && std::ranges::all_of(port, [](wchar_t c) { return c >= L'0' && c <= L'9'; });
    const int value = digits ? _wtoi(std::wstring(port).c_str()) : 0;
    if (value < 1 || value > 65535) return L"the port is a number from 1 to 65535";
    if (protocol != L"udp" && protocol != L"tcp") return L"the protocol is udp or tcp";
    return {};
}

// Checks a site and puts its sequence in one form: steps with one space between them.
std::optional<Problem> validate(Site& site, int editing) {
    const auto name_char = [](wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-'; };
    if (site.name.empty() || site.name.size() > 32 || !std::ranges::all_of(site.name, name_char)) {
        return Problem{kIdName, L"Name: 1 to 32 lower-case letters, digits or hyphens."};
    }
    for (size_t i = 0; i < g.sites.size(); ++i) {
        if (static_cast<int>(i) != editing && g.sites[i].name == site.name) {
            return Problem{kIdName, std::format(L"Name: a site called {} already exists.", site.name)};
        }
    }
    const auto host_char = [](wchar_t c) { return c > L' ' && c < 0x7F; };
    if (site.host.empty() || site.host.size() > 253 || !std::ranges::all_of(site.host, host_char)) {
        return Problem{kIdHost, L"Host: a name or an address, without spaces."};
    }
    const std::vector<std::wstring> steps = words(site.sequence);
    if (steps.empty() || steps.size() > kMaxSteps) {
        return Problem{kIdSequence, std::format(L"Sequence: 1 to {} steps, as in 7000/udp 8000/tcp.", kMaxSteps)};
    }
    site.sequence.clear();
    for (size_t i = 0; i < steps.size(); ++i) {
        const std::wstring wrong = step_problem(steps[i]);
        if (!wrong.empty()) return Problem{kIdSequence, std::format(L"Sequence, step {}: {}.", i + 1, wrong)};
        if (i > 0) site.sequence += L' ';
        site.sequence += steps[i];
    }
    if (!site.probe.empty() && (!step_problem(site.probe).empty() || !site.probe.ends_with(L"/tcp"))) {
        return Problem{kIdProbe, L"Probe: one TCP port, as in 22/tcp, or empty."};
    }
    return std::nullopt;
}

const char* field_name(int id) {
    switch (id) {
        case kIdName: return "name";
        case kIdHost: return "host";
        case kIdSequence: return "sequence";
        case kIdProbe: return "probe";
        default: return "?";
    }
}

// --- the form --------------------------------------------------------------------

HWND control(int id) { return GetDlgItem(g.hwnd, id); }

std::wstring get_text(int id) {
    HWND from = control(id);
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(from)), L'\0');
    if (!text.empty()) GetWindowTextW(from, text.data(), static_cast<int>(text.size()) + 1);
    return text;
}

void set_text(int id, std::wstring_view text) { SetWindowTextW(control(id), std::wstring(text).c_str()); }

void show_sequence(bool show) {
    HWND sequence = control(kIdSequence);
    SendMessageW(sequence, EM_SETPASSWORDCHAR, show ? 0 : static_cast<WPARAM>(g.password_char), 0);
    InvalidateRect(sequence, nullptr, TRUE);
}

void fill_list(int select) {
    HWND list = control(kIdList);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (const Site& site : g.sites) SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(site.name.c_str()));
    SendMessageW(list, LB_SETCURSEL, static_cast<WPARAM>(select), 0);
}

// Puts a site in the form, or empties it for a new one. The sequence is hidden again.
void load_form(int index) {
    g.editing = index >= 0 && static_cast<size_t>(index) < g.sites.size() ? index : -1;
    const Site site = g.editing >= 0 ? g.sites[static_cast<size_t>(g.editing)] : Site{};
    set_text(kIdName, site.name);
    set_text(kIdHost, site.host);
    set_text(kIdSequence, site.sequence);
    set_text(kIdProbe, site.probe);
    SendMessageW(control(kIdShow), BM_SETCHECK, BST_UNCHECKED, 0);
    show_sequence(false);
}

void on_save() {
    Site site{trim(get_text(kIdName)), trim(get_text(kIdHost)), get_text(kIdSequence), trim(get_text(kIdProbe))};
    std::optional<Problem> problem = validate(site, g.editing);
    if (!problem && g.editing < 0 && g.sites.size() >= kMaxSites) problem = Problem{kIdName, L"The list is full."};
    if (problem) {
        set_text(kIdStatus, problem->text);
        SetFocus(control(problem->field));
        log_line(std::format("form: rejected field={}", field_name(problem->field)));
        return;
    }
    const bool is_new = g.editing < 0;
    std::vector<Site> sites = g.sites;
    if (is_new) {
        sites.push_back(site);
    } else {
        sites[static_cast<size_t>(g.editing)] = site;
    }
    if (!write_file(sites)) {
        set_text(kIdStatus, L"The file could not be written. Nothing changed.");
        return;
    }
    g.sites = std::move(sites);
    const int index = is_new ? static_cast<int>(g.sites.size()) - 1 : g.editing;
    fill_list(index);
    load_form(index);
    set_text(kIdStatus, L"Saved.");
    log_line(std::format("site: saved name={} steps={} probe={} new={}", narrow(site.name), words(site.sequence).size(), !site.probe.empty(), is_new));
}

void on_remove() {
    if (g.editing < 0) {
        set_text(kIdStatus, L"Choose a site first.");
        return;
    }
    const std::wstring name = g.sites[static_cast<size_t>(g.editing)].name;
    const std::wstring question = std::format(L"Remove {}?", name);
    const int answer = MessageBoxW(g.hwnd, question.c_str(), kTitle, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    log_line(std::format("site: remove asked name={} answer={}", narrow(name), answer == IDYES ? "yes" : "no"));
    if (answer != IDYES) return;
    std::vector<Site> sites = g.sites;
    sites.erase(sites.begin() + g.editing);
    if (!write_file(sites)) {
        set_text(kIdStatus, L"The file could not be written. Nothing changed.");
        return;
    }
    g.sites = std::move(sites);
    fill_list(-1);
    load_form(-1);
    set_text(kIdStatus, L"Removed.");
}

void on_command(int id, int notification) {
    switch (id) {
        case kIdList:
            if (notification == LBN_SELCHANGE) {
                load_form(static_cast<int>(SendMessageW(control(kIdList), LB_GETCURSEL, 0, 0)));
                set_text(kIdStatus, L"");
            }
            return;
        case kIdAdd:
            fill_list(-1);
            load_form(-1);
            set_text(kIdStatus, L"New site: fill it in and save.");
            SetFocus(control(kIdName));
            return;
        case kIdRemove: on_remove(); return;
        case kIdShow: show_sequence(SendMessageW(control(kIdShow), BM_GETCHECK, 0, 0) == BST_CHECKED); return;
        case IDOK: on_save(); return;
        case IDCANCEL: DestroyWindow(g.hwnd); return;
        default: return;
    }
}

// --- layout, at the scale of the monitor that holds the window -------------------------

int scaled(int value) { return MulDiv(value, static_cast<int>(g.dpi), USER_DEFAULT_SCREEN_DPI); }

void layout() {
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, g.dpi);
    HFONT font = CreateFontIndirectW(&metrics.lfMessageFont);
    for (size_t i = 0; i < kControls.size(); ++i) {
        const Control& c = kControls[i];
        MoveWindow(g.controls[i], scaled(c.x), scaled(c.y), scaled(c.width), scaled(c.height), TRUE);
        SendMessageW(g.controls[i], WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    if (g.font != nullptr) DeleteObject(g.font);
    g.font = font;
    log_line(std::format("window: dpi={} client={}x{}", g.dpi, scaled(kClientWidth), scaled(kClientHeight)));
}

void fit_window_to_client() {
    RECT frame{0, 0, scaled(kClientWidth), scaled(kClientHeight)};
    AdjustWindowRectExForDpi(&frame, kWindowStyle, FALSE, 0, g.dpi);
    SetWindowPos(g.hwnd, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void create_controls(HINSTANCE instance) {
    for (size_t i = 0; i < kControls.size(); ++i) {
        const Control& c = kControls[i];
        g.controls[i] = CreateWindowExW(c.ex_style, c.window_class, c.text, c.style | WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, g.hwnd,
                                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(c.id)), instance, nullptr);
    }
    g.password_char = static_cast<wchar_t>(SendMessageW(control(kIdSequence), EM_GETPASSWORDCHAR, 0, 0));
    SendMessageW(control(kIdName), EM_SETLIMITTEXT, 32, 0);
    SendMessageW(control(kIdHost), EM_SETLIMITTEXT, 253, 0);
}

// --- commands from a second copy, and from the scripted checks ----------------------------

void bring_to_front() {
    if (IsIconic(g.hwnd)) ShowWindow(g.hwnd, SW_RESTORE);
    if (!g.no_activate) SetForegroundWindow(g.hwnd);
}

void run_text_command(std::string_view text) {
    log_line(std::format("command: {}", text));
    if (text == "front") {
        log_line("instance: a second copy asked for the window");
        bring_to_front();
    } else if (text.starts_with("dpi ")) {
        // What WM_DPICHANGED does, for a scale this session does not have.
        const int forced = std::atoi(std::string(text.substr(4)).c_str());
        g.dpi = forced > 0 ? static_cast<UINT>(forced) : GetDpiForWindow(g.hwnd);
        fit_window_to_client();
        layout();
    }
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

// --- the window ------------------------------------------------------------------

void log_identity() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    std::array<std::byte, 128> buffer{};
    DWORD integrity = 0;
    if (GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), static_cast<DWORD>(buffer.size()), &size)) {
        const auto* label = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer.data());
        integrity = *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1);
    }
    CloseHandle(token);
    // Integrity 0x2000 is medium, the level of a standard user's programs.
    log_line(std::format("start: elevated={} integrity={:#x}", elevation.TokenIsElevated, integrity));
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
        case WM_CREATE: {
            g.hwnd = hwnd;
            g.dpi = GetDpiForWindow(hwnd);
            create_controls(reinterpret_cast<const CREATESTRUCTW*>(lparam)->hInstance);
            fit_window_to_client();
            layout();
            fill_list(-1);
            load_form(-1);
            return 0;
        }
        case WM_COMMAND: on_command(LOWORD(wparam), HIWORD(wparam)); return 0;
        case WM_DPICHANGED: {
            g.dpi = HIWORD(wparam);
            const auto* suggested = reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            layout();
            return 0;
        }
        // A window that is not a dialog keeps track of the focus itself.
        case WM_ACTIVATE:
            if (LOWORD(wparam) == WA_INACTIVE) {
                HWND focus = GetFocus();
                if (focus != nullptr && IsChild(hwnd, focus)) g.last_focus = focus;
            }
            return 0;
        case WM_SETFOCUS: SetFocus(g.last_focus != nullptr ? g.last_focus : control(kIdList)); return 0;
        case WM_COPYDATA: {
            const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
            if (data == nullptr || data->lpData == nullptr || data->cbData > 64) return FALSE;
            run_text_command(std::string(static_cast<const char*>(data->lpData), data->cbData));
            return TRUE;
        }
        case WM_DESTROY:
            log_line("stop: closed");
            PostQuitMessage(0);
            return 0;
        default: break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring log_path;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view option = argv[i];
        if (option == L"--no-activate") {
            g.no_activate = true;
        } else if (i + 1 < argc) {
            const wchar_t* value = argv[++i];
            if (option == L"--send") return send_to_running_instance(value);
            if (option == L"--log") log_path = value;
            if (option == L"--sites-file") g.file = value;
        }
    }
    if (g.file.empty()) {
        std::array<wchar_t, MAX_PATH> own{};
        GetModuleFileNameW(nullptr, own.data(), static_cast<DWORD>(own.size()));
        g.file = std::filesystem::path(own.data()).parent_path() / L"sites.txt";
    }

    // One copy edits the file. A second one hands over to the first and leaves.
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (mutex == nullptr || GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND first = FindWindowW(kClassName, nullptr);
        if (first != nullptr && !g.no_activate) SetForegroundWindow(first);
        send_to_running_instance(L"front");
        return 3;
    }

    // The product declares this in its manifest; a prototype without one asks at run time.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX classes{sizeof(classes), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&classes);
    if (!log_path.empty()) g.log.open(std::filesystem::path(log_path), std::ios::app);
    log_identity();

    int ignored = 0;
    g.sites = read_file(g.file, ignored);
    log_line(std::format("file: loaded sites={} ignored_lines={}", g.sites.size(), ignored));

    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(COLOR_3DFACE + 1));
    window_class.lpszClassName = kClassName;
    RegisterClassExW(&window_class);

    HWND hwnd = CreateWindowExW(0, kClassName, kTitle, kWindowStyle, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, nullptr, nullptr, instance, nullptr);
    if (hwnd == nullptr) return 4;
    log_line(std::format("window: themed_controls={}", GetWindowTheme(GetDlgItem(hwnd, IDOK)) != nullptr));
    ShowWindow(hwnd, g.no_activate ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
    log_line(std::format("window: shown activate={}", !g.no_activate));

    // IsDialogMessage gives the form its keyboard: Tab, the Alt letters, Enter and Escape.
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(hwnd, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (g.font != nullptr) DeleteObject(g.font);
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}
