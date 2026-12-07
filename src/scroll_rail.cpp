#include "scroll_rail.hpp"

#include <commctrl.h>
#include <oleacc.h>
#include <windowsx.h>

#include <algorithm>

namespace qp {
namespace {

constexpr UINT_PTR rail_id = 1;
constexpr UINT_PTR target_id = 37;

int scroll_span(const SCROLLINFO& info) {
    return std::max(0, info.nMax - info.nMin - static_cast<int>(info.nPage) + 1);
}

} // namespace

ScrollRail::~ScrollRail() {
    if (target_)
        RemoveWindowSubclass(target_, target_proc, target_id);
    if (window_)
        DestroyWindow(window_);
}

void ScrollRail::attach(HWND parent, HWND target, ScrollTarget type) {
    if (window_ || !target)
        return;
    parent_ = parent;
    target_ = target;
    type_ = type;
    window_ = CreateWindowExW(0, L"STATIC", nullptr, WS_CHILD | WS_CLIPSIBLINGS,
                              0, 0, 0, 0, parent, nullptr, nullptr, nullptr);
    if (!window_)
        return;
    const auto self = reinterpret_cast<DWORD_PTR>(this);
    SetWindowSubclass(window_, rail_proc, rail_id, self);
    SetWindowSubclass(target_, target_proc, target_id, self);
    sync();
}

void ScrollRail::colors(COLORREF panel, COLORREF thumb_color, COLORREF active) {
    panel_ = panel;
    thumb_ = thumb_color;
    active_ = active;
    if (window_)
        InvalidateRect(window_, nullptr, FALSE);
}

int ScrollRail::px(int logical) const {
    const auto dpi = GetDpiForWindow(window_);
    return MulDiv(logical, dpi ? dpi : 96, 96);
}

void ScrollRail::sync() {
    if (!window_ || !target_)
        return;
    SCROLLBARINFO native{};
    native.cbSize = sizeof(native);
    SCROLLINFO now{};
    now.cbSize = sizeof(now);
    now.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    const bool needed = GetScrollBarInfo(target_, OBJID_VSCROLL, &native) &&
        (native.rgstate[0] & (STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_OFFSCREEN)) == 0 &&
        GetScrollInfo(target_, SB_VERT, &now) && scroll_span(now) > 0;
    if (!needed) {
        if (GetWindowLongPtrW(window_, GWL_STYLE) & WS_VISIBLE)
            ShowWindow(window_, SW_HIDE);
        return;
    }
    RECT position = native.rcScrollBar;
    MapWindowPoints(HWND_DESKTOP, parent_, reinterpret_cast<POINT*>(&position), 2);
    const bool visible = (GetWindowLongPtrW(window_, GWL_STYLE) & WS_VISIBLE) != 0;
    if (!visible || !EqualRect(&position, &current_)) {
        current_ = position;
        SetWindowPos(window_, HWND_TOP, position.left, position.top, position.right - position.left,
                     position.bottom - position.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    if (!visible || now.nPos != scroll_.nPos || now.nPage != scroll_.nPage ||
        now.nMax != scroll_.nMax || now.nMin != scroll_.nMin) {
        scroll_ = now;
        InvalidateRect(window_, nullptr, FALSE);
    }
}

RECT ScrollRail::thumb() const {
    RECT area{};
    GetClientRect(window_, &area);
    const int track = std::max(0, static_cast<int>(area.bottom) - 2 * px(3));
    const int full = std::max(1, scroll_.nMax - scroll_.nMin + 1);
    const int length = std::clamp(MulDiv(track, scroll_.nPage, full), std::min(track, px(26)), track);
    const int span = scroll_span(scroll_);
    const int offset = span ? MulDiv(track - length, scroll_.nPos - scroll_.nMin, span) : 0;
    const int width = px(hovered_ || dragging_ ? 6 : 4);
    const int left = (static_cast<int>(area.right) - width) / 2;
    return {left, px(3) + offset, left + width, px(3) + offset + length};
}

void ScrollRail::position(int y) {
    const RECT current = thumb();
    RECT area{};
    GetClientRect(window_, &area);
    const int travel = area.bottom - 2 * px(3) - (current.bottom - current.top);
    if (travel <= 0)
        return;
    const int distance = std::clamp(y - drag_offset_ - px(3), 0, travel);
    const int next = scroll_.nMin + MulDiv(distance, scroll_span(scroll_), travel);
    if (type_ == ScrollTarget::Report) {
        RECT row{};
        if (ListView_GetItemRect(target_, ListView_GetTopIndex(target_), &row, LVIR_BOUNDS))
            ListView_Scroll(target_, 0, (next - ListView_GetTopIndex(target_)) * (row.bottom - row.top));
    } else if (type_ == ScrollTarget::List) {
        SendMessageW(target_, LB_SETTOPINDEX, next, 0);
    } else {
        const auto top = SendMessageW(target_, EM_GETFIRSTVISIBLELINE, 0, 0);
        SendMessageW(target_, EM_LINESCROLL, 0, next - top);
    }
    sync();
}

void ScrollRail::paint() const {
    PAINTSTRUCT paint{};
    const HDC dc = BeginPaint(window_, &paint);
    RECT bounds{};
    GetClientRect(window_, &bounds);
    SetDCBrushColor(dc, panel_);
    FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    const RECT marker = thumb();
    const auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, dragging_ ? active_ : thumb_);
    const int radius = marker.right - marker.left;
    RoundRect(dc, marker.left, marker.top, marker.right + 1, marker.bottom, radius, radius);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
    EndPaint(window_, &paint);
}

LRESULT CALLBACK ScrollRail::rail_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                      UINT_PTR, DWORD_PTR data) {
    auto& rail = *reinterpret_cast<ScrollRail*>(data);
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: rail.paint(); return 0;
    case WM_MOUSEMOVE:
        if (!rail.hovered_) {
            rail.hovered_ = true;
            TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0};
            TrackMouseEvent(&tracking);
            InvalidateRect(window, nullptr, FALSE);
        }
        if (rail.dragging_)
            rail.position(GET_Y_LPARAM(lparam));
        return 0;
    case WM_MOUSELEAVE:
        rail.hovered_ = false;
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        const int y = GET_Y_LPARAM(lparam);
        const RECT marker = rail.thumb();
        const bool inside = y >= marker.top && y < marker.bottom;
        rail.drag_offset_ = inside ? y - marker.top : (marker.bottom - marker.top) / 2;
        rail.dragging_ = true;
        SetCapture(window);
        if (!inside)
            rail.position(y);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP:
        if (GetCapture() == window)
            ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        rail.dragging_ = false;
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
        if (rail.target_)
            return SendMessageW(rail.target_, message, wparam, lparam);
        return 0;
    case WM_NCDESTROY:
        rail.window_ = nullptr;
        RemoveWindowSubclass(window, rail_proc, rail_id);
        break;
    default: break;
    }
    return DefSubclassProc(window, message, wparam, lparam);
}

LRESULT CALLBACK ScrollRail::target_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                        UINT_PTR, DWORD_PTR data) {
    auto& rail = *reinterpret_cast<ScrollRail*>(data);
    if (message == WM_NCDESTROY) {
        rail.target_ = nullptr;
        RemoveWindowSubclass(window, target_proc, target_id);
        return DefSubclassProc(window, message, wparam, lparam);
    }
    const auto result = DefSubclassProc(window, message, wparam, lparam);
    switch (message) {
    case WM_PAINT:
    case WM_SIZE:
    case WM_MOUSEWHEEL:
    case WM_VSCROLL:
    case WM_KEYDOWN:
    case LB_SETTOPINDEX:
    case LVM_SCROLL:
    case EM_LINESCROLL:
        rail.sync();
        break;
    default: break;
    }
    return result;
}

} // namespace qp
