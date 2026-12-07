#pragma once

#include <windows.h>

namespace qp {

enum class ScrollTarget { Report, List, Edit };

class ScrollRail {
public:
    ScrollRail() = default;
    ScrollRail(const ScrollRail&) = delete;
    ScrollRail& operator=(const ScrollRail&) = delete;
    ~ScrollRail();

    void attach(HWND parent, HWND target, ScrollTarget type);
    void colors(COLORREF panel, COLORREF thumb, COLORREF active);
    void sync();

private:
    HWND parent_ = nullptr, target_ = nullptr, window_ = nullptr;
    ScrollTarget type_ = ScrollTarget::List;
    COLORREF panel_ = 0, thumb_ = 0, active_ = 0;
    SCROLLINFO scroll_{};
    RECT current_{};
    int drag_offset_ = 0;
    bool hovered_ = false, dragging_ = false;

    int px(int logical) const;
    RECT thumb() const;
    void position(int y);
    void paint() const;
    static LRESULT CALLBACK rail_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK target_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
};

} // namespace qp
