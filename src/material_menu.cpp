#include "language.hpp"
#include "material_menu.hpp"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <string>
#include <vector>

namespace qp {
namespace {

constexpr UINT ready = WM_APP + 51;
constexpr UINT navigate = WM_APP + 52;
constexpr int row_id = 600;

struct Item {
    UINT command = 0;
    std::wstring name;
    HMENU child = nullptr;
    bool separator = false, enabled = true, checked = false;
    RECT bounds{};
    HWND button = nullptr;
};

struct Menu {
    POINT anchor;
    const Palette& palette;
    const wchar_t* name;
    bool align_right;
    const std::array<COLORREF, 4>* swatches;
    std::vector<HMENU> path;
    std::vector<Item> items;
    HWND window = nullptr;
    HFONT font = nullptr;
    int current = -1, pressed = -1;
    UINT dpi = 96;
    bool closing = false, reloading = false, was_active = false;

    int px(int value) const { return MulDiv(value, dpi, 96); }
    bool active(int index) const {
        return index >= 0 && static_cast<std::size_t>(index) < items.size() && items[index].enabled &&
               !items[index].separator;
    }
    void load();
    void select(int row, bool focus);
    void key(WPARAM value);
    void choose(int row);
    int hit(POINT point) const;
    void close(UINT id);
    void paint(HDC dc) const;
    void paint_row(const DRAWITEMSTRUCT& data) const;
};

LRESULT CALLBACK row_proc(HWND button, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR, DWORD_PTR data) {
    const auto parent = reinterpret_cast<HWND>(data);
    if (message == BM_CLICK) {
        if (IsWindowEnabled(button))
            SendMessageW(parent, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(button), BN_CLICKED), reinterpret_cast<LPARAM>(button));
        return 0;
    }
    if (message == WM_GETDLGCODE && lparam) {
        const auto* key = reinterpret_cast<const MSG*>(lparam);
        if (key->message == WM_KEYDOWN && (key->wParam == VK_UP || key->wParam == VK_DOWN ||
            key->wParam == VK_HOME || key->wParam == VK_END || key->wParam == VK_RETURN ||
            key->wParam == VK_LEFT || key->wParam == VK_RIGHT || key->wParam == VK_ESCAPE))
            return DLGC_WANTMESSAGE;
    }
    if (message == WM_KEYDOWN) {
        switch (wparam) {
        case VK_UP: case VK_DOWN: case VK_HOME: case VK_END: case VK_RETURN:
        case VK_LEFT: case VK_RIGHT: case VK_ESCAPE:
            SendMessageW(parent, navigate, wparam, GetDlgCtrlID(button) - row_id);
            return 0;
        default: break;
        }
    }
    return DefSubclassProc(button, message, wparam, lparam);
}

void Menu::load() {
    reloading = true;
    for (const auto& item : items)
        if (item.button) DestroyWindow(item.button);
    items.clear();
    current = pressed = -1;
    if (path.size() > 1)
        items.push_back({0, qp::tr(L"Back")});
    const HMENU list = path.back();
    const int count = GetMenuItemCount(list);
    for (int i = 0; i < count; ++i) {
        wchar_t label[256]{};
        MENUITEMINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING;
        info.dwTypeData = label;
        info.cch = static_cast<UINT>(std::size(label) - 1);
        if (GetMenuItemInfoW(list, static_cast<UINT>(i), TRUE, &info)) {
            items.push_back({info.wID, label, info.hSubMenu, (info.fType & MFT_SEPARATOR) != 0,
                (info.fState & (MFS_DISABLED | MFS_GRAYED)) == 0, (info.fState & MFS_CHECKED) != 0});
        }
    }
    int widest = px(170);
    const auto dc = GetDC(window);
    const auto previous = SelectObject(dc, font);
    for (const auto& item : items) {
        SIZE text{};
        GetTextExtentPoint32W(dc, item.name.c_str(), static_cast<int>(item.name.size()), &text);
        widest = std::max(widest, static_cast<int>(text.cx) + px(56));
    }
    SelectObject(dc, previous);
    ReleaseDC(window, dc);
    int height = px(5);
    for (auto& item : items) {
        const int row = px(item.separator ? 8 : 24);
        item.bounds = {px(5), height, widest - px(5), height + row};
        height += row;
    }
    height += px(5);
    MONITORINFO area{};
    area.cbSize = sizeof(area);
    GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &area);
    const int top = std::max<int>(area.rcWork.top, area.rcWork.bottom - height);
    const int left = std::max<int>(area.rcWork.left, area.rcWork.right - widest);
    const int x = std::clamp<int>(align_right ? anchor.x - widest : anchor.x, area.rcWork.left, left);
    const int y = std::clamp<int>(anchor.y + height <= area.rcWork.bottom ? anchor.y : anchor.y - height,
                                  area.rcWork.top, top);
    SetWindowPos(window, HWND_TOPMOST, x, y, widest, height, SWP_NOACTIVATE);
    if (const auto region = CreateRoundRectRgn(0, 0, widest + 1, height + 1, px(26), px(26)))
        if (!SetWindowRgn(window, region, TRUE)) DeleteObject(region);
    const auto instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(window, GWLP_HINSTANCE));
    int checked = -1;
    for (std::size_t i = 0; i < items.size(); ++i) {
        auto& item = items[i];
        if (item.separator)
            continue;
        const auto r = item.bounds;
        item.button = CreateWindowExW(0, WC_BUTTONW, item.name.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW | (item.enabled ? 0 : WS_DISABLED),
            r.left, r.top, r.right - r.left, r.bottom - r.top, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(row_id + i)), instance, nullptr);
        if (item.button)
            SetWindowSubclass(item.button, row_proc, 1, reinterpret_cast<DWORD_PTR>(window));
        if (item.enabled && item.checked && checked < 0)
            checked = static_cast<int>(i);
    }
    if (active(checked))
        select(checked, true);
    else
        key(VK_HOME);
    reloading = false;
    InvalidateRect(window, nullptr, TRUE);
}

void Menu::select(int row, bool focus) {
    if (!active(row))
        row = -1;
    if (row != current) {
        const int old = current;
        current = row;
        if (active(old) && items[old].button) InvalidateRect(items[old].button, nullptr, FALSE);
        if (active(row) && items[row].button) InvalidateRect(items[row].button, nullptr, FALSE);
    }
    if (focus && active(row) && items[row].button)
        SetFocus(items[row].button);
}

void Menu::key(WPARAM value) {
    if (value == VK_RETURN || value == VK_RIGHT) {
        if (active(current) && (value == VK_RETURN || items[current].child))
            choose(current);
        return;
    }
    if (value == VK_ESCAPE || value == VK_LEFT) {
        if (path.size() > 1) {
            path.pop_back();
            load();
        } else if (value == VK_ESCAPE) {
            close(0);
        }
        return;
    }
    if (items.empty())
        return;
    const auto size = static_cast<int>(items.size());
    const int step = value == VK_UP || value == VK_END ? -1 : 1;
    int row = value == VK_HOME ? -1 : value == VK_END ? size : current;
    if (row < 0 && step < 0)
        row = size;
    for (int i = 0; i < size; ++i) {
        row = (row + step + size) % size;
        if (active(row)) {
            select(row, true);
            return;
        }
    }
}

void Menu::choose(int row) {
    if (!active(row))
        return;
    const auto& item = items[row];
    if (item.child) {
        path.push_back(item.child);
        load();
    } else if (item.command) {
        close(item.command);
    } else if (path.size() > 1) {
        path.pop_back();
        load();
    }
}

int Menu::hit(POINT point) const {
    for (std::size_t i = 0; i < items.size(); ++i)
        if (PtInRect(&items[i].bounds, point))
            return static_cast<int>(i);
    return -1;
}

void Menu::close(UINT id) {
    if (closing)
        return;
    closing = true;
    if (GetCapture() == window)
        ReleaseCapture();
    EndDialog(window, id);
}

void Menu::paint(HDC dc) const {
    RECT bounds{};
    GetClientRect(window, &bounds);
    gloss(dc, bounds, px(26), palette.surface, palette.border, palette);
    SetDCBrushColor(dc, palette.border);
    for (const auto& item : items) {
        if (item.separator) {
            const auto y = (item.bounds.top + item.bounds.bottom) / 2;
            const RECT line{item.bounds.left + px(7), y, item.bounds.right - px(7), y + 1};
            FillRect(dc, &line, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
    }
}

void Menu::paint_row(const DRAWITEMSTRUCT& data) const {
    const auto index = static_cast<int>(data.CtlID) - row_id;
    if (index < 0 || static_cast<std::size_t>(index) >= items.size())
        return;
    const auto& item = items[index];
    const bool highlight = item.enabled && (index == current || (current < 0 && (data.itemState & ODS_FOCUS)));
    POINT origin{};
    MapWindowPoints(data.hwndItem, window, &origin, 1);
    RECT background{};
    GetClientRect(window, &background);
    OffsetRect(&background, -origin.x, -origin.y);
    gloss(data.hDC, background, 0, palette.surface, palette.surface, palette);
    if (highlight)
        gloss(data.hDC, data.rcItem, px(12), palette.hover, palette.hover, palette);
    const auto ink = !item.enabled ? palette.muted :
        highlight && palette.high_contrast ? palette.selected_text : palette.text;
    const auto pen = SelectObject(data.hDC, GetStockObject(DC_PEN));
    const auto font_before = SelectObject(data.hDC, font);
    SetBkMode(data.hDC, TRANSPARENT);
    SetTextColor(data.hDC, ink);
    RECT label = data.rcItem;
    label.left += px(28);
    label.right -= px(22);
    DrawTextW(data.hDC, item.name.c_str(), static_cast<int>(item.name.size()), &label,
              (reads_right_to_left(item.name) ? DT_RIGHT | DT_RTLREADING : DT_LEFT) |
              DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    const int y = (data.rcItem.top + data.rcItem.bottom) / 2;
    SetDCPenColor(data.hDC, palette.high_contrast ? ink : palette.accent);
    if (item.checked) {
        const POINT check[]{{px(9), y}, {px(12), y + px(3)}, {px(18), y - px(4)}};
        Polyline(data.hDC, check, 3);
    }
    if (item.child || (!item.command && path.size() > 1)) {
        const bool back = !item.child;
        const auto x = back ? px(12) : data.rcItem.right - px(12);
        const auto direction = back ? -1 : 1;
        const POINT arrow[]{{x - direction * px(2), y - px(4)}, {x + direction * px(2), y},
                            {x - direction * px(2), y + px(4)}};
        Polyline(data.hDC, arrow, 3);
    }
    if (swatches && item.command >= 10 && item.command <= 13 && !palette.high_contrast) {
        const auto color = (*swatches)[item.command - 10];
        const auto brush = SelectObject(data.hDC, GetStockObject(DC_BRUSH));
        SetDCBrushColor(data.hDC, color);
        SetDCPenColor(data.hDC, color);
        const auto x = data.rcItem.right - px(14);
        Ellipse(data.hDC, x - px(3), y - px(3), x + px(4), y + px(4));
        SelectObject(data.hDC, brush);
    }
    SelectObject(data.hDC, font_before);
    SelectObject(data.hDC, pen);
}

INT_PTR CALLBACK menu_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& menu = *reinterpret_cast<Menu*>(lparam);
        menu.window = window;
        SetWindowLongPtrW(window, DWLP_USER, reinterpret_cast<LONG_PTR>(&menu));
        SetWindowTextW(window, menu.name);
        SetWindowPos(window, nullptr, menu.anchor.x, menu.anchor.y, 0, 0,
                     SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
        menu.dpi = GetDpiForWindow(window);
        menu.font = CreateFontW(-menu.px(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        menu.load();
        PostMessageW(window, ready, 0, 0);
        return FALSE;
    }
    auto* menu = reinterpret_cast<Menu*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!menu)
        return FALSE;
    switch (message) {
    case ready:
        SetForegroundWindow(window);
        if (GetForegroundWindow() == window)
            SetCapture(window);
        return TRUE;
    case navigate:
        menu->select(static_cast<int>(lparam), false);
        menu->key(wparam);
        return TRUE;
    case WM_MOUSEMOVE:
        menu->select(menu->hit({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)}), true);
        return TRUE;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: {
        const POINT cursor{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        RECT area{};
        GetClientRect(window, &area);
        if (!PtInRect(&area, cursor))
            menu->close(0);
        else
            menu->pressed = menu->hit(cursor);
        return TRUE;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
        const int released = menu->hit({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        if (released == menu->pressed)
            menu->choose(released);
        menu->pressed = -1;
        return TRUE;
    }
    case WM_CAPTURECHANGED:
        menu->pressed = -1;
        return TRUE;
    case WM_ACTIVATE:
        if (LOWORD(wparam) != WA_INACTIVE) {
            menu->was_active = true;
            PostMessageW(window, ready, 0, 0);
        } else if (menu->was_active && !menu->reloading) {
            menu->close(0);
        }
        break;
    case WM_COMMAND:
        if (LOWORD(wparam) == IDCANCEL)
            menu->close(0);
        else if (LOWORD(wparam) >= row_id)
            menu->choose(LOWORD(wparam) - row_id);
        return TRUE;
    case WM_CLOSE: menu->close(0); return TRUE;
    case WM_ERASEBKGND: return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT frame{};
        const auto dc = BeginPaint(window, &frame);
        menu->paint(dc);
        EndPaint(window, &frame);
        return TRUE;
    }
    case WM_DRAWITEM:
        menu->paint_row(*reinterpret_cast<DRAWITEMSTRUCT*>(lparam));
        return TRUE;
    default: break;
    }
    return FALSE;
}

} // namespace

UINT open_menu(HWND owner, HMENU menu, POINT anchor, const Palette& palette, const wchar_t* name,
               bool align_right, const std::array<COLORREF, 4>* accent_swatches) {
    struct alignas(DWORD) {
        DLGTEMPLATE layout;
        WORD menu, window_class, title;
    } dialog{};
    dialog.layout.style = WS_POPUP | WS_CLIPCHILDREN;
    dialog.layout.dwExtendedStyle = WS_EX_TOOLWINDOW;
    dialog.layout.cx = 180;
    dialog.layout.cy = 30;
    Menu content{anchor, palette, name, align_right, accent_swatches, {menu}, {}};
    const auto instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(owner, GWLP_HINSTANCE));
    const auto choice = DialogBoxIndirectParamW(instance, &dialog.layout, owner, menu_proc,
                                                 reinterpret_cast<LPARAM>(&content));
    if (content.font) DeleteObject(content.font);
    return choice > 0 ? static_cast<UINT>(choice) : 0;
}

} // namespace qp
