#pragma once

#include "scroll_rail.hpp"
#include "win_processes.hpp"
#include "material.hpp"

#include <commctrl.h>
#include <optional>

namespace qp {

inline constexpr UINT tray_visibility_notice = WM_APP + 10;
inline constexpr UINT tray_refresh_requested = WM_APP + 11;
inline constexpr UINT tray_full_window = WM_APP + 12;

class TrayPanel {
public:
    TrayPanel(HINSTANCE instance, HWND owner, const Snapshot& snapshot, bool elevated);
    ~TrayPanel();
    bool show(RECT anchor, bool activate);
    void hide();
    bool visible() const { return window_ && IsWindowVisible(window_); }
    bool translate(MSG& message);
    void refresh();
    void colors(Palette colors);
    void localize();

private:
    struct Selection {
        std::uint32_t pid;
        std::uint64_t created;
        std::wstring name;
    };

    HINSTANCE instance_;
    HWND owner_, window_ = nullptr;
    const Snapshot& snapshot_;
    bool elevated_;
    HWND system_ = nullptr, user_ = nullptr, search_ = nullptr, table_ = nullptr;
    HWND open_ = nullptr, refresh_ = nullptr, activate_ = nullptr, close_ = nullptr, end_ = nullptr, top_memory_ = nullptr;
    HBRUSH panel_brush_ = nullptr;
    HFONT font_ = nullptr, heading_ = nullptr;
    HIMAGELIST spacing_ = nullptr;
    UINT dpi_ = 96;
    Palette palette_{};
    ScrollRail scroll_;
    RECT anchor_{};
    ULONGLONG last_inside_ = 0;
    bool pinned_ = false, action_busy_ = false, rebuilding_ = false;
    Group group_ = Group::User;
    View view_;
    Tree tree_;
    Expansion expanded_, search_exceptions_;
    bool searching_ = false;
    bool memory_first_ = false;
    std::optional<Selection> selection_;

    int px(int value) const;
    bool create();
    bool initialize();
    void set_fonts();
    void layout();
    void paint(HDC dc);
    void draw_button(const DRAWITEMSTRUCT& item);
    LRESULT notify(NMHDR& item);
    LRESULT draw_header(NMCUSTOMDRAW& item);
    std::wstring row_text(int item, int column) const;
    bool toggle_family(int item);
    void update_selection();
    void act(int id);
    const Process* process_at(int item) const;
    LRESULT dispatch(UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK window_proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK child_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
};

} // namespace qp
