// A top-level popup with native buttons. The same button stays in place through a probe.
#include "pulsa/tray.hpp"
#include "pulsa/version.hpp"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "panel.hpp"

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace pulsa::tray::windows {
namespace {

constexpr wchar_t kPanelClass[] = L"PulsaPanel";
constexpr int kFirstId = 100;

struct Row {
    HWND window = nullptr;
    MenuItem item;
    std::wstring label;
    std::wstring progress;
    int top = 0;
    int height = 0;
};

struct Panel {
    HWND window = nullptr;
    HFONT font = nullptr;
    HFONT title = nullptr;
    HICON logo = nullptr;
    HWND hot = nullptr;
    ActionHandler choose = nullptr;
    std::vector<Row> rows;
    RECT work{};
    POINT anchor{};
    int dpi = 96;
    int scroll = 0;
    int current = -1;
    unsigned frame = 0;
    bool high_contrast = false;
    bool keyboard = false;

    int px(int logical) const { return MulDiv(logical, dpi, 96); }
};

Panel panel;

std::wstring widen(std::string_view text) {
    std::wstring out(text.size(), 0);
    int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(),
                                   static_cast<int>(out.size()));
    out.resize(static_cast<std::size_t>(size));
    return out;
}

void paint_switch(HDC dc, const RECT& box, SwitchState state, COLORREF background, COLORREF foreground) {
    // Downsample just the small switch so the track and thumb stay smooth at 100% scaling.
    constexpr int scale = 4;
    const int w = (box.right - box.left) * scale;
    const int h = (box.bottom - box.top) * scale;
    const bool busy = state == SwitchState::busy;
    const bool unknown = state == SwitchState::unknown;
    COLORREF track = state == SwitchState::on ? RGB(39, 133, 92) : state == SwitchState::off ? RGB(183, 93, 97)
                                               : busy ? RGB(140, 191, 195) : RGB(110, 117, 129);
    if (panel.high_contrast) {
        track = foreground;
    }
    HDC buffer = CreateCompatibleDC(dc);
    HBITMAP image = CreateCompatibleBitmap(dc, w, h);
    HGDIOBJ old = SelectObject(buffer, image);
    SelectObject(buffer, GetStockObject(NULL_PEN));
    SelectObject(buffer, GetStockObject(DC_BRUSH));
    SetDCBrushColor(buffer, background);
    Rectangle(buffer, 0, 0, w + 1, h + 1);
    SetDCBrushColor(buffer, track);
    RoundRect(buffer, 0, 0, w + 1, h + 1, h, h);
    SetDCBrushColor(buffer, panel.high_contrast ? background : RGB(255, 255, 255));
    if (unknown) {
        const int half = h / 4;
        RoundRect(buffer, w / 2 - half, h / 2 - h / 16, w / 2 + half, h / 2 + h / 16, h / 8, h / 8);
    } else {
        const int pad = h * 3 / 20;
        int offset = state == SwitchState::on ? w - h : 0;
        if (busy) {
            constexpr std::array<int, kIconFrames> positions{0, 15, 50, 85, 100, 85, 50, 15};
            offset = MulDiv(w - h, positions[panel.frame], 100);
        }
        Ellipse(buffer, offset + pad, pad, offset + h - pad + 1, h - pad + 1);
    }
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchBlt(dc, box.left, box.top, w / scale, h / scale, buffer, 0, 0, w, h, SRCCOPY);
    SelectObject(buffer, old);
    DeleteObject(image);
    DeleteDC(buffer);
}

void paint_row(const DRAWITEMSTRUCT& draw, const Row& row) {
    const auto& item = row.item;
    const bool header = draw.CtlID == kFirstId;
    const bool focused = panel.keyboard && (draw.itemState & ODS_FOCUS);
    const bool selected = item.enabled && !item.separator && (panel.hot == draw.hwndItem || focused);
    const bool busy = item.switch_state == SwitchState::busy;
    const auto background = selected && panel.high_contrast ? GetSysColor(COLOR_HIGHLIGHT) : GetSysColor(COLOR_MENU);
    COLORREF fill = background;
    if (selected && !panel.high_contrast) {
        fill = (draw.itemState & ODS_SELECTED) ? RGB(219, 230, 238) : RGB(230, 238, 245);
    }
    const auto foreground = GetSysColor(selected && panel.high_contrast ? COLOR_HIGHLIGHTTEXT :
                                        !item.enabled && !header && !busy ? COLOR_GRAYTEXT : COLOR_MENUTEXT);
    const HDC dc = draw.hDC;
    const int saved = SaveDC(dc);
    RECT bounds = draw.rcItem;
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, background);
    FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    const int mid = (bounds.top + bounds.bottom) / 2;
    if (item.separator) {
        SetDCBrushColor(dc, GetSysColor(COLOR_3DSHADOW));
        if (!panel.high_contrast) SetDCBrushColor(dc, RGB(211, 217, 224));
        Rectangle(dc, panel.px(12), mid, bounds.right - panel.px(12), mid + 2);
    } else {
        if (selected) {
            SetDCBrushColor(dc, fill);
            RoundRect(dc, panel.px(5), 1, bounds.right - panel.px(5), bounds.bottom, panel.px(14), panel.px(14));
        }
        SelectObject(dc, header ? panel.title : panel.font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, foreground);
        bounds.left += panel.px(17);
        bounds.right -= panel.px(17);
        if (header && panel.logo) {
            const int size = panel.px(23);
            DrawIconEx(dc, bounds.left, mid - size / 2, panel.logo, size, size, 0, nullptr, DI_NORMAL);
            bounds.left += size + panel.px(10);
        }
        constexpr UINT format = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS;
        if (item.switch_state != SwitchState::none) {
            const int h = panel.px(20);
            RECT track{bounds.right - panel.px(40), mid - h / 2, bounds.right, mid - h / 2 + h};
            paint_switch(dc, track, item.switch_state, fill, foreground);
            bounds.right = track.left - panel.px(12);
            if (!row.progress.empty()) {
                SIZE extent{};
                GetTextExtentPoint32W(dc, row.progress.c_str(), static_cast<int>(row.progress.size()), &extent);
                RECT progress = bounds;
                progress.left = std::max(bounds.left, bounds.right - extent.cx);
                if (!panel.high_contrast) SetTextColor(dc, RGB(57, 103, 110));
                DrawTextW(dc, row.progress.c_str(), -1, &progress, format | DT_RIGHT);
                SetTextColor(dc, foreground);
                bounds.right = progress.left - panel.px(12);
            }
        }
        DrawTextW(dc, row.label.c_str(), -1, &bounds, format);
        if (focused) {
            RECT focus = draw.rcItem;
            InflateRect(&focus, -panel.px(6), -1);
            DrawFocusRect(dc, &focus);
        }
    }
    RestoreDC(dc, saved);
}

void update_row(Row& row, const MenuItem& item) {
    row.item = item;
    row.label = widen(item.label);
    row.progress = widen(item.progress);
    // The accessible name describes the switch even when only its colour and position are visible.
    std::wstring text = row.label;
    switch (item.switch_state) {
        case SwitchState::on: text += L", open"; break;
        case SwitchState::off: text += L", closed"; break;
        case SwitchState::unknown: text += L", unknown"; break;
        case SwitchState::busy: text += L", " + row.progress; break;
        case SwitchState::none: break;
    }
    SetWindowTextW(row.window, text.c_str());
    if (!item.enabled && GetFocus() == row.window) SetFocus(panel.window);
    EnableWindow(row.window, item.enabled && !item.separator);
    InvalidateRect(row.window, nullptr, FALSE);
    NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, row.window, OBJID_CLIENT, CHILDID_SELF);
}

void scroll_to(int target) {
    SetScrollPos(panel.window, SB_VERT, target, TRUE);
    panel.scroll = GetScrollPos(panel.window, SB_VERT);
    RECT client{};
    GetClientRect(panel.window, &client);
    for (const Row& row : panel.rows) {
        MoveWindow(row.window, 0, row.top - panel.scroll, client.right, row.height, TRUE);
    }
}

void layout(const View& view) {
    panel.current = -1;
    panel.hot = nullptr;
    for (auto& row : panel.rows) DestroyWindow(row.window);
    panel.rows.clear();
    panel.rows.resize(view.menu.size());
    HDC dc = GetDC(panel.window);
    auto old = SelectObject(dc, panel.font);
    int width = panel.px(304);
    int height = panel.px(5);
    for (std::size_t i = 0; i < view.menu.size(); ++i) {
        const auto& item = view.menu[i];
        Row& row = panel.rows[i];
        row.top = height;
        row.height = panel.px(i == 0 ? 44 : item.separator ? 9 : 38);
        height += row.height;
        const bool button = !item.id.empty() && !item.separator;
        const DWORD style = button ? BS_OWNERDRAW | WS_TABSTOP : SS_OWNERDRAW;
        row.window = CreateWindowExW(0, button ? L"BUTTON" : L"STATIC", nullptr, WS_CHILD | WS_VISIBLE | style,
                                     0, 0, 0, 0, panel.window, reinterpret_cast<HMENU>(kFirstId + i),
                                     GetModuleHandleW(nullptr), nullptr);
        update_row(row, item);
        SIZE text{};
        GetTextExtentPoint32W(dc, row.label.c_str(), static_cast<int>(row.label.size()), &text);
        width = std::max<int>(width, text.cx + panel.px(item.switch_state == SwitchState::none ? 60 : 220));
    }
    SelectObject(dc, old);
    ReleaseDC(panel.window, dc);
    height += panel.px(5);
    const int outer_height = height + 2 * GetSystemMetricsForDpi(SM_CYBORDER, panel.dpi);
    const auto& work = panel.work;
    const int margin = panel.px(6);
    width = std::min<int>(width, std::min<int>(panel.px(540), work.right - work.left - margin * 2));
    const int visible = std::min<int>(outer_height, work.bottom - work.top - margin * 2);
    const int x = std::clamp<int>(panel.anchor.x - width / 2, work.left + margin, work.right - width - margin);
    const int y = std::clamp<int>(panel.anchor.y + visible < work.bottom ? panel.anchor.y : panel.anchor.y - visible,
                                  work.top + margin, work.bottom - visible - margin);
    SetWindowPos(panel.window, HWND_TOPMOST, x, y, width, visible, SWP_NOACTIVATE);
    RECT client{};
    GetClientRect(panel.window, &client);
    SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS, 0, height - 1, static_cast<UINT>(client.bottom), 0, 0};
    SetScrollInfo(panel.window, SB_VERT, &info, TRUE);
    scroll_to(0);
}

void activate(int index) {
    if (index < 0 || index >= static_cast<int>(panel.rows.size())) return;
    const auto& item = panel.rows[static_cast<std::size_t>(index)].item;
    if (!item.enabled || item.id.empty()) return;
    panel.current = index;
    const auto id = item.id;
    if (item.switch_state == SwitchState::none) ShowWindow(panel.window, SW_HIDE);
    panel.choose(id);
}

void navigate(int direction) {
    const int count = static_cast<int>(panel.rows.size());
    int index = panel.current;
    for (int step = 0; step < count; ++step) {
        index = index < 0 ? (direction < 0 ? count - 1 : 0) : (index + direction + count) % count;
        const Row& row = panel.rows[static_cast<std::size_t>(index)];
        if (!row.item.enabled || row.item.id.empty()) continue;
        RECT client{};
        GetClientRect(panel.window, &client);
        if (row.top < panel.scroll) scroll_to(row.top);
        if (row.top + row.height > panel.scroll + client.bottom) scroll_to(row.top + row.height - client.bottom);
        panel.current = index;
        panel.keyboard = true;
        SetFocus(row.window);
        return;
    }
}

LRESULT CALLBACK panel_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
        case WM_ACTIVATE:
            if (LOWORD(wparam) == WA_INACTIVE) ShowWindow(hwnd, SW_HIDE);
            return 0;
        case WM_CLOSE:
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        case WM_DRAWITEM: {
            const auto& draw = *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
            const auto index = draw.CtlID - kFirstId;
            if (index < panel.rows.size()) paint_row(draw, panel.rows[index]);
            return TRUE;
        }
        case WM_COMMAND:
            if (HIWORD(wparam) == BN_CLICKED && IsWindowVisible(hwnd)) {
                activate(LOWORD(wparam) - kFirstId);
            }
            return 0;
        case WM_MOUSEWHEEL:
            scroll_to(panel.scroll - GET_WHEEL_DELTA_WPARAM(wparam) * panel.px(76) / WHEEL_DELTA);
            return 0;
        case WM_VSCROLL: {
            SCROLLINFO info{sizeof(info), SIF_ALL};
            GetScrollInfo(hwnd, SB_VERT, &info);
            switch (LOWORD(wparam)) {
                case SB_LINEUP: scroll_to(panel.scroll - panel.px(38)); break;
                case SB_LINEDOWN: scroll_to(panel.scroll + panel.px(38)); break;
                case SB_PAGEUP: scroll_to(panel.scroll - static_cast<int>(info.nPage)); break;
                case SB_PAGEDOWN: scroll_to(panel.scroll + static_cast<int>(info.nPage)); break;
                case SB_THUMBTRACK: scroll_to(info.nTrackPos); break;
            }
            return 0;
        }
        case WM_DESTROY:
            DeleteObject(panel.font);
            DeleteObject(panel.title);
            if (panel.logo) DestroyIcon(panel.logo);
            panel = {};
            return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

}  // namespace

void show_panel(HWND owner, POINT anchor, const View& view, ActionHandler choose) {
    if (panel.window) {
        if (IsWindowVisible(panel.window)) {
            ShowWindow(panel.window, SW_HIDE);
            return;
        }
        DestroyWindow(panel.window);
    }
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.style = CS_DROPSHADOW;
    cls.lpszClassName = kPanelClass;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = GetSysColorBrush(COLOR_MENU);
    cls.lpfnWndProc = panel_proc;
    RegisterClassW(&cls);
    panel.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kPanelClass, widen(kAppTitle).c_str(),
                                   WS_POPUP | WS_BORDER | WS_CLIPCHILDREN, anchor.x, anchor.y, 1, 1,
                                   owner, nullptr, cls.hInstance, nullptr);
    if (!panel.window) return;
    panel.choose = choose;
    panel.anchor = anchor;
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor);
    panel.work = monitor.rcWork;
    panel.dpi = static_cast<int>(GetDpiForWindow(panel.window));
    HIGHCONTRASTW contrast{sizeof(contrast)};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0);
    panel.high_contrast = (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, panel.dpi);
    panel.font = CreateFontIndirectW(&metrics.lfMenuFont);
    metrics.lfMenuFont.lfWeight = FW_SEMIBOLD;
    metrics.lfMenuFont.lfHeight -= panel.px(2);
    panel.title = CreateFontIndirectW(&metrics.lfMenuFont);
    panel.logo = static_cast<HICON>(LoadImageW(cls.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                panel.px(23), panel.px(23), 0));
    layout(view);
    ShowWindow(panel.window, SW_SHOW);
    SetForegroundWindow(panel.window);
    SetFocus(panel.window);
}

void update_panel(const View& view) {
    if (!panel.window || !IsWindowVisible(panel.window)) return;
    // Rebuild only if entries were added, removed or reordered. Keep focus and scroll on a state change.
    if (!std::ranges::equal(panel.rows, view.menu, [](const Row& row, const MenuItem& item) {
            return row.item.label == item.label && row.item.separator == item.separator &&
                   (row.item.switch_state == SwitchState::none) == (item.switch_state == SwitchState::none);
        })) {
        layout(view);
        return;
    }
    for (std::size_t i = 0; i < view.menu.size(); ++i) {
        if (panel.rows[i].item != view.menu[i]) update_row(panel.rows[i], view.menu[i]);
    }
}

void animate_panel(unsigned frame) {
    if (!panel.window || !IsWindowVisible(panel.window)) return;
    panel.frame = frame;
    for (const auto& row : panel.rows) {
        if (row.item.switch_state == SwitchState::busy) InvalidateRect(row.window, nullptr, FALSE);
    }
}

bool panel_input(const MSG& message) {
    if (!panel.window || !IsWindowVisible(panel.window) ||
        (message.hwnd != panel.window && !IsChild(panel.window, message.hwnd))) {
        return false;
    }
    if (message.message == WM_MOUSEMOVE && panel.hot != message.hwnd) {
        if (panel.hot) InvalidateRect(panel.hot, nullptr, FALSE);
        panel.hot = message.hwnd;
        panel.keyboard = false;
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, panel.hot, 0};
        TrackMouseEvent(&tracking);
        InvalidateRect(panel.hot, nullptr, FALSE);
    } else if (message.message == WM_MOUSELEAVE && panel.hot == message.hwnd) {
        InvalidateRect(panel.hot, nullptr, FALSE);
        panel.hot = nullptr;
    }
    if (message.message != WM_KEYDOWN) return false;
    switch (message.wParam) {
        case VK_ESCAPE: ShowWindow(panel.window, SW_HIDE); break;
        case VK_UP: navigate(-1); break;
        case VK_DOWN: navigate(1); break;
        case VK_TAB: navigate((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1); break;
        case VK_RETURN:
        case VK_SPACE:
            if (!(message.lParam & (1L << 30))) activate(panel.current);
            break;
        default: return false;
    }
    return true;
}

}  // namespace pulsa::tray::windows
