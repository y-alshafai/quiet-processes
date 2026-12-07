#include "language.hpp"
#include "tray_panel.hpp"

#include "win_shell.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <array>

namespace qp {
namespace {

constexpr wchar_t panel_class[] = L"QuietProcesses.TrayPanel05";
constexpr UINT_PTR hover_check = 1;
enum Control { User = 530, System, Find, ProcessList, Open, Activate, Close, End, Refresh, TopMemory };

void draw_text(HDC dc, std::wstring_view value, RECT bounds, HFONT font, COLORREF ink, UINT flags) {
    const auto old = SelectObject(dc, font);
    SetTextColor(dc, ink);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, value.data(), static_cast<int>(value.size()), &bounds,
              flags | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX |
              (reads_right_to_left(value) ? DT_RTLREADING : 0));
    SelectObject(dc, old);
}

void fill(HDC dc, const RECT& rect, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

} // namespace

TrayPanel::TrayPanel(HINSTANCE instance, HWND owner, const Snapshot& snapshot, bool elevated)
    : instance_(instance), owner_(owner), snapshot_(snapshot), elevated_(elevated) {}

TrayPanel::~TrayPanel() {
    if (window_)
        DestroyWindow(window_);
    if (panel_brush_)
        DeleteObject(panel_brush_);
    if (font_)
        DeleteObject(font_);
    if (heading_)
        DeleteObject(heading_);
    if (spacing_)
        ImageList_Destroy(spacing_);
}

int TrayPanel::px(int value) const {
    return MulDiv(value, dpi_, 96);
}

bool TrayPanel::create() {
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.hInstance = instance_;
    type.lpfnWndProc = window_proc;
    type.lpszClassName = panel_class;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_CONTROLPARENT, panel_class, L"Quiet Processes",
                           WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0, nullptr, nullptr, instance_, this) != nullptr;
}

bool TrayPanel::initialize() {
    dpi_ = GetDpiForWindow(window_);
    const auto make = [&](DWORD ex, const wchar_t* type, const wchar_t* label, DWORD style, Control id) {
        return CreateWindowExW(ex, type, label, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP | style,
            0, 0, 0, 0, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    };
    user_ = make(0, WC_BUTTONW, qp::tr(L"User apps"), BS_OWNERDRAW, User);
    system_ = make(0, WC_BUTTONW, qp::tr(L"System"), BS_OWNERDRAW, System);
    open_ = make(0, WC_BUTTONW, qp::tr(L"Open window"), BS_OWNERDRAW, Open);
    refresh_ = make(0, WC_BUTTONW, qp::tr(L"Refresh"), BS_OWNERDRAW, Refresh);
    top_memory_ = make(0, WC_BUTTONW, qp::tr(L"Top memory"), BS_OWNERDRAW, TopMemory);
    search_ = make(0, WC_EDITW, L"", ES_AUTOHSCROLL, Find);
    table_ = make(0, WC_LISTVIEWW, qp::tr(L"Tray process list"),
                  LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER, ProcessList);
    activate_ = make(0, WC_BUTTONW, qp::tr(L"Activate"), BS_OWNERDRAW, Activate);
    close_ = make(0, WC_BUTTONW, qp::tr(L"Close"), BS_OWNERDRAW, Close);
    end_ = make(0, WC_BUTTONW, qp::tr(L"End process\u2026"), BS_OWNERDRAW, End);
    if (!system_ || !user_ || !open_ || !refresh_ || !top_memory_ ||
        !search_ || !table_ || !activate_ || !close_ || !end_)
        return false;
    ListView_SetExtendedListViewStyle(table_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    SetWindowTheme(table_, L"", L"");
    const auto header = ListView_GetHeader(table_);
    SetWindowTheme(header, L"", L"");
    const auto self = reinterpret_cast<DWORD_PTR>(this);
    SetWindowSubclass(table_, child_proc, 1, self);
    SetWindowSubclass(search_, child_proc, 1, self);
    std::array names{qp::tr(L"App"), qp::tr(L"Executable"), L"PID", qp::tr(L"Memory")};
    for (int i = 0; i < static_cast<int>(names.size()); ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_FMT;
        column.pszText = const_cast<wchar_t*>(names[i]);
        column.fmt = i >= 2 ? LVCFMT_RIGHT : LVCFMT_LEFT;
        ListView_InsertColumn(table_, i, &column);
    }
    scroll_.attach(window_, table_, ScrollTarget::Report);
    SendMessageW(search_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(qp::tr(L"Search apps or PID")));
    SendMessageW(search_, EM_SETLIMITTEXT, 260, 0);
    set_fonts();
    colors(palette_);
    update_selection();
    return true;
}

void TrayPanel::set_fonts() {
    const auto make = [&](int size, int weight) {
        return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    };
    const auto previous = font_;
    const auto old_heading = heading_;
    font_ = make(13, FW_NORMAL);
    heading_ = make(20, FW_SEMIBOLD);
    for (const auto handle : {system_, user_, open_, refresh_, search_, table_, ListView_GetHeader(table_),
                              activate_, close_, end_, top_memory_})
        SendMessageW(handle, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
    if (previous) DeleteObject(previous);
    if (old_heading) DeleteObject(old_heading);
    const auto new_spacing = ImageList_Create(1, px(24), ILC_COLOR32, 0, 1);
    if (new_spacing) {
        ListView_SetImageList(table_, new_spacing, LVSIL_SMALL);
        if (spacing_) ImageList_Destroy(spacing_);
        spacing_ = new_spacing;
    }
}

void TrayPanel::colors(Palette colors) {
    palette_ = colors;
    if (!window_ || !table_)
        return;
    if (panel_brush_)
        DeleteObject(panel_brush_);
    panel_brush_ = CreateSolidBrush(palette_.panel);
    ListView_SetBkColor(table_, palette_.panel);
    ListView_SetTextBkColor(table_, palette_.panel);
    ListView_SetTextColor(table_, palette_.text);
    scroll_.colors(palette_.panel, palette_.high_contrast ? palette_.text :
                   (palette_.dark ? hex(0x69768C) : hex(0xA1AEC1)), palette_.accent);
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void TrayPanel::localize() {
    if (!window_)
        return;
    SetWindowTextW(open_, tr(L"Open window"));
    SetWindowTextW(refresh_, tr(L"Refresh"));
    SetWindowTextW(close_, tr(L"Close"));
    SetWindowTextW(end_, tr(L"End process\u2026"));
    SetWindowTextW(top_memory_, tr(L"Top memory"));
    SetWindowTextW(table_, tr(L"Tray process list"));
    SendMessageW(search_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(tr(L"Search apps or PID")));
    constexpr std::array names{L"App", L"Executable", L"PID", L"Memory"};
    for (std::size_t i = 0; i < names.size(); ++i) {
        LVCOLUMNW label{};
        label.mask = LVCF_TEXT;
        label.pszText = const_cast<wchar_t*>(tr(names[i]));
        ListView_SetColumn(table_, static_cast<int>(i), &label);
    }
    refresh();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

bool TrayPanel::show(RECT anchor, bool activate) {
    if (!window_ && !create())
        return false;
    anchor_ = anchor;
    last_inside_ = GetTickCount64();
    pinned_ = pinned_ || activate;
    if (!visible()) {
        const auto monitor = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO area{};
        area.cbSize = sizeof(area);
        if (!GetMonitorInfoW(monitor, &area))
            return false;
        SetWindowPos(window_, HWND_TOPMOST, anchor.left, anchor.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        const auto& work = area.rcWork;
        const int width = std::min<int>(px(504), work.right - work.left);
        const int height = std::min<int>(px(413), work.bottom - work.top);
        const int x = std::clamp<int>(anchor.right - width, work.left, work.right - width);
        const int above = anchor.top - height - px(4);
        const int y = std::clamp<int>(above >= work.top ? above : anchor.bottom + px(4),
                                      work.top, work.bottom - height);
        SetWindowPos(window_, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE);
        layout();
        const auto region = CreateRoundRectRgn(0, 0, width + 1, height + 1, px(26), px(26));
        if (region && !SetWindowRgn(window_, region, TRUE))
            DeleteObject(region);
        refresh();
        layout();
        ShowWindow(window_, activate ? SW_SHOW : SW_SHOWNOACTIVATE);
        SetTimer(window_, hover_check, 150, nullptr);
        PostMessageW(owner_, tray_visibility_notice, 0, 0);
    }
    if (activate) {
        SetForegroundWindow(window_);
        SetFocus(search_);
    }
    return true;
}

bool TrayPanel::translate(MSG& message) {
    if (!visible() || (message.hwnd != window_ && !IsChild(window_, message.hwnd)))
        return false;
    if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE) {
        hide();
        return true;
    }
    if (message.message == WM_KEYDOWN && message.wParam == VK_F5) {
        PostMessageW(owner_, tray_refresh_requested, 0, 0);
        return true;
    }
    if (message.message == WM_KEYDOWN && message.wParam == L'F' && GetKeyState(VK_CONTROL) < 0) {
        SetFocus(search_);
        SendMessageW(search_, EM_SETSEL, 0, -1);
        return true;
    }
    return IsDialogMessageW(window_, &message) != FALSE;
}

void TrayPanel::hide() {
    if (!visible())
        return;
    pinned_ = false;
    KillTimer(window_, hover_check);
    ShowWindow(window_, SW_HIDE);
    PostMessageW(owner_, tray_visibility_notice, 0, 0);
}

void TrayPanel::layout() {
    if (!end_)
        return;
    RECT area{};
    GetClientRect(window_, &area);
    const int width = area.right, height = area.bottom;
    if (width < px(280) || height < px(170))
        return;
    const int margin = px(10);
    const int right = width - margin;
    MoveWindow(open_, right - px(91), px(10), px(91), px(25), TRUE);
    MoveWindow(refresh_, right - px(167), px(10), px(70), px(25), TRUE);
    MoveWindow(top_memory_, right - px(260), px(10), px(87), px(25), TRUE);
    MoveWindow(user_, margin, px(42), px(129), px(26), TRUE);
    MoveWindow(system_, margin + px(135), px(42), px(88), px(26), TRUE);
    MoveWindow(search_, margin + px(233), px(47), right - margin - px(238), px(17), TRUE);
    SendMessageW(search_, EM_SETMARGINS, EC_LEFTMARGIN, px(5));
    int table_height = height - px(119);
    RECT header{}, row{};
    if (GetWindowRect(ListView_GetHeader(table_), &header) &&
        ListView_GetItemRect(table_, 0, &row, LVIR_BOUNDS)) {
        const int row_height = row.bottom - row.top;
        const int header_height = header.bottom - header.top;
        if (row_height > 0 && table_height > header_height + row_height)
            table_height -= (table_height - header_height) % row_height;
    }
    MoveWindow(table_, margin + px(3), px(77), width - 2 * margin - px(6), table_height, TRUE);
    const auto columns_space = width - 2 * margin - px(6) -
        GetSystemMetricsForDpi(SM_CXVSCROLL, dpi_) - px(59) - px(75);
    const int name_width = columns_space * 51 / 100;
    ListView_SetColumnWidth(table_, 0, name_width);
    ListView_SetColumnWidth(table_, 1, columns_space - name_width);
    ListView_SetColumnWidth(table_, 2, px(59));
    ListView_SetColumnWidth(table_, 3, px(75));
    MoveWindow(activate_, margin, height - px(35), px(79), px(25), TRUE);
    MoveWindow(close_, margin + px(85), height - px(35), px(66), px(25), TRUE);
    MoveWindow(end_, right - px(105), height - px(35), px(105), px(25), TRUE);
    scroll_.sync();
    InvalidateRect(window_, nullptr, TRUE);
}

void TrayPanel::paint(HDC dc) {
    RECT area{};
    GetClientRect(window_, &area);
    gloss(dc, area, px(26), palette_.surface, palette_.border, palette_);
    draw_text(dc, L"Quiet Processes", {px(12), px(5), area.right - px(270), px(39)},
              heading_, palette_.text, DT_LEFT);
    gloss(dc, {px(238), px(42), area.right - px(10), px(68)}, px(13), palette_.panel, palette_.border, palette_);
    RECT rows{};
    if (GetWindowRect(table_, &rows)) {
        MapWindowPoints(nullptr, window_, reinterpret_cast<POINT*>(&rows), 2);
        InflateRect(&rows, px(3), px(3));
        gloss(dc, rows, px(16), palette_.panel, palette_.border, palette_);
    }
}

void TrayPanel::draw_button(const DRAWITEMSTRUCT& item) {
    const auto selected = (item.CtlID == User && group_ == Group::User) ||
                          (item.CtlID == System && group_ == Group::System) ||
                          (item.CtlID == TopMemory && memory_first_);
    const auto pressed = (item.itemState & ODS_SELECTED) != 0;
    const auto unavailable = (item.itemState & ODS_DISABLED) != 0;
    fill(item.hDC, item.rcItem, palette_.surface);
    gloss(item.hDC, item.rcItem, px(14), selected || pressed ? palette_.selected_fill : palette_.panel,
          palette_.border, palette_);
    wchar_t caption[72]{};
    GetWindowTextW(item.hwndItem, caption, 72);
    draw_text(item.hDC, caption, item.rcItem, font_, selected ?
              (palette_.high_contrast ? palette_.selected_text : palette_.accent) :
              unavailable ? palette_.muted : palette_.text, DT_CENTER);
    if (item.itemState & ODS_FOCUS) {
        RECT inner = item.rcItem;
        InflateRect(&inner, -px(4), -px(4));
        DrawFocusRect(item.hDC, &inner);
    }
}

const Process* TrayPanel::process_at(int item) const {
    if (item < 0 || static_cast<std::size_t>(item) >= tree_.rows.size())
        return nullptr;
    const auto index = tree_.rows[item].process;
    return index < snapshot_.processes.size() ? &snapshot_.processes[index] : nullptr;
}

void TrayPanel::refresh() {
    if (!table_)
        return;
    wchar_t query[261]{};
    GetWindowTextW(search_, query, 261);
    const bool searching = std::wstring_view(query).find_first_not_of(L" \t\r\n") != std::wstring_view::npos;
    if (searching && !searching_)
        search_exceptions_.clear();
    searching_ = searching;
    auto next = make_view(snapshot_.processes, Scope::All, static_cast<int>(group_), query,
                          memory_first_ ? Column::Memory : Column::Name, !memory_first_);
    auto next_tree = make_tree(snapshot_.processes, next, searching_ ? search_exceptions_ : expanded_, searching_);
    const int old_top = ListView_GetTopIndex(table_);
    rebuilding_ = true;
    SendMessageW(table_, WM_SETREDRAW, FALSE, 0);
    ListView_SetItemState(table_, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    view_ = std::move(next);
    tree_ = std::move(next_tree);
    ListView_SetItemCountEx(table_, static_cast<int>(tree_.rows.size()), LVSICF_NOSCROLL);
    if (selection_) {
        for (std::size_t item = 0; item < tree_.rows.size(); ++item) {
            const auto* process = process_at(static_cast<int>(item));
            if (process && process->pid == selection_->pid && process->name == selection_->name &&
                (!process->created || !selection_->created || process->created == selection_->created)) {
                ListView_SetItemState(table_, static_cast<int>(item), LVIS_SELECTED | LVIS_FOCUSED,
                                      LVIS_SELECTED | LVIS_FOCUSED);
                break;
            }
        }
    }
    if (!selection_ && old_top > 0 && !tree_.rows.empty())
        ListView_EnsureVisible(table_, 0, FALSE);
    SendMessageW(table_, WM_SETREDRAW, TRUE, 0);
    rebuilding_ = false;
    update_selection();
    SetWindowTextW(user_, (qp::tr(L"User apps  ") + std::to_wstring(view_.group_counts[1])).c_str());
    SetWindowTextW(system_, (qp::tr(L"System  ") + std::to_wstring(view_.group_counts[0])).c_str());
    InvalidateRect(user_, nullptr, FALSE);
    InvalidateRect(system_, nullptr, FALSE);
    InvalidateRect(top_memory_, nullptr, FALSE);
    InvalidateRect(table_, nullptr, FALSE);
    InvalidateRect(window_, nullptr, FALSE);
    scroll_.sync();
}

bool TrayPanel::toggle_family(int item) {
    const auto* process = process_at(item);
    if (!process || tree_.rows[item].family_size <= 1)
        return false;
    auto& overrides = searching_ ? search_exceptions_ : expanded_;
    const auto key = std::wstring(family_key(*process));
    if (overrides.erase(key) == 0)
        overrides.insert(key);
    selection_ = Selection{process->pid, process->created, process->name};
    refresh();
    return true;
}

void TrayPanel::update_selection() {
    const auto* process = process_at(ListView_GetNextItem(table_, -1, LVNI_SELECTED));
    selection_ = process ? std::optional(Selection{process->pid, process->created, process->name}) : std::nullopt;
    const bool can_stop = process && manageable(*process);
    const bool can_run = process && process->group == Group::User && process->search_name.ends_with(L".exe");
    EnableWindow(activate_, process && (process->has_window || can_run));
    SetWindowTextW(activate_, process && !process->has_window ? qp::tr(L"Run\u2026") : qp::tr(L"Activate"));
    EnableWindow(close_, can_stop && process->has_window);
    EnableWindow(end_, can_stop);
}

void TrayPanel::act(int id) {
    const auto* active = process_at(ListView_GetNextItem(table_, -1, LVNI_SELECTED));
    if (!active || action_busy_)
        return;
    const auto target = *active;
    const auto image = read_image_path(target, snapshot_.started);
    action_busy_ = true;
    if (id == Activate && !target.has_window) {
        if (target.group == Group::User && image.available && fold(image.text).ends_with(L".exe")) {
            const auto prompt = qp::tr(L"Run this executable?\r\n\r\n") + image.text;
            if (qp::message(window_, prompt.c_str(), qp::tr(L"Run executable"),
                            MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
                if (open_in_shell(window_, image.text, elevated_))
                    hide();
                else
                    qp::message(window_, qp::tr(L"Windows could not launch this executable."), L"Quiet Processes", MB_ICONWARNING);
            }
        }
        action_busy_ = false;
        last_inside_ = GetTickCount64();
        return;
    }
    FILETIME identity = image.created;
    if (!image.available && target.created)
        identity = {static_cast<DWORD>(target.created), static_cast<DWORD>(target.created >> 32)};
    if (id != End || confirm_end_process(window_, target)) {
        const auto action = id == Activate ? ProcessAction::ShowWindow :
                            id == Close ? ProcessAction::CloseWindow : ProcessAction::EndProcess;
        const auto result = act_on_process(target, identity, action);
        if (result == ERROR_SUCCESS) {
            if (id == Activate)
                hide();
            else
                PostMessageW(owner_, tray_refresh_requested, 0, 0);
        } else {
            const auto explanation = result == ERROR_NOT_FOUND ?
                std::wstring(qp::tr(L"This process changed or its window is unavailable.")) :
                qp::tr(L"Windows could not complete this action (error ") + std::to_wstring(result) + L").";
            qp::message(window_, explanation.c_str(), L"Quiet Processes", MB_ICONWARNING);
        }
    }
    action_busy_ = false;
    last_inside_ = GetTickCount64();
}

LRESULT TrayPanel::notify(NMHDR& item) {
    if (item.hwndFrom != table_)
        return 0;
    if (item.code == LVN_GETDISPINFOW) {
        auto& cell = reinterpret_cast<NMLVDISPINFOW&>(item).item;
        if ((cell.mask & LVIF_TEXT) && cell.pszText && cell.cchTextMax > 0) {
            const auto value = row_text(cell.iItem, cell.iSubItem);
            lstrcpynW(cell.pszText, value.c_str(), cell.cchTextMax);
        }
    } else if (item.code == LVN_ITEMCHANGED || item.code == LVN_ODSTATECHANGED) {
        if (!rebuilding_)
            update_selection();
    } else if (item.code == NM_CLICK || item.code == NM_DBLCLK) {
        const auto& row = reinterpret_cast<const NMITEMACTIVATE&>(item);
        const bool marker = row.iSubItem == 0 && row.ptAction.x < px(22);
        if (item.code == NM_CLICK && marker)
            toggle_family(row.iItem);
        else if (item.code == NM_DBLCLK && !marker && row.iItem >= 0 && !toggle_family(row.iItem))
            act(Activate);
    } else if (item.code == LVN_KEYDOWN) {
        const auto& key = reinterpret_cast<const NMLVKEYDOWN&>(item);
        const int row = ListView_GetNextItem(table_, -1, LVNI_SELECTED);
        if (process_at(row) && ((key.wVKey == VK_RIGHT && !tree_.rows[row].expanded) ||
            (key.wVKey == VK_LEFT && tree_.rows[row].expanded)))
            toggle_family(row);
    } else if (item.code == NM_CUSTOMDRAW) {
        auto& draw = reinterpret_cast<NMLVCUSTOMDRAW&>(item);
        if (draw.nmcd.dwDrawStage == CDDS_PREPAINT)
            return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
        if (draw.nmcd.dwDrawStage == CDDS_POSTPAINT && tree_.rows.empty()) {
            RECT area{};
            GetClientRect(table_, &area);
            area.top = px(38);
            area.bottom = area.top + px(22);
            const auto value = snapshot_.processes.empty() ? qp::tr(L"Reading processes\u2026") : qp::tr(L"No processes match.");
            draw_text(draw.nmcd.hdc, value, area, font_, palette_.muted, DT_CENTER);
        }
        if (draw.nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
            draw.clrText = palette_.text;
            draw.clrTextBk = palette_.panel;
            return CDRF_NOTIFYSUBITEMDRAW;
        }
        if (draw.nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
            const auto row = static_cast<int>(draw.nmcd.dwItemSpec);
            const bool selected = (ListView_GetItemState(table_, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
            if (process_at(row) && (selected || draw.iSubItem == 0)) {
                RECT area{};
                if (ListView_GetSubItemRect(table_, row, draw.iSubItem, LVIR_BOUNDS, &area)) {
                    if (draw.iSubItem == 0)
                        area.right = area.left + ListView_GetColumnWidth(table_, 0);
                    fill(draw.nmcd.hdc, area, selected ? palette_.selected_fill : palette_.panel);
                    area.left += px(7);
                    area.right -= px(6);
                    if (draw.iSubItem == 0) {
                        const auto& entry = tree_.rows[row];
                        const int indent = px(static_cast<int>(std::min<std::size_t>(entry.depth, 4)) * 11);
                        const int x = area.left + px(4) + indent;
                        const int y = (area.top + area.bottom) / 2;
                        if (entry.family_size > 1) {
                            const POINT down[]{{x - px(3), y - px(2)}, {x + px(1), y + px(2)}, {x + px(5), y - px(2)}};
                            const POINT right[]{{x - px(1), y - px(4)}, {x + px(3), y}, {x - px(1), y + px(4)}};
                            const auto pen = SelectObject(draw.nmcd.hdc, GetStockObject(DC_PEN));
                            SetDCPenColor(draw.nmcd.hdc, palette_.high_contrast && selected ? palette_.selected_text : palette_.tree);
                            Polyline(draw.nmcd.hdc, entry.expanded ? down : right, 3);
                            SelectObject(draw.nmcd.hdc, pen);
                        } else if (entry.depth) {
                            fill(draw.nmcd.hdc, {x, area.top, x + 1, y + 1}, palette_.border);
                            fill(draw.nmcd.hdc, {x, y, x + px(6), y + 1}, palette_.border);
                        }
                        area.left += px(15) + indent;
                    }
                    const bool tree_name = draw.iSubItem == 0 && tree_.rows[row].family_size > 1;
                    const auto ink = tree_name && !palette_.high_contrast ? palette_.tree :
                        selected ? palette_.selected_text : palette_.text;
                    draw_text(draw.nmcd.hdc, row_text(row, draw.iSubItem), area, font_, ink,
                              draw.iSubItem >= 2 ? DT_RIGHT : DT_LEFT);
                    return CDRF_SKIPDEFAULT;
                }
            }
            draw.clrText = draw.iSubItem == 0 ? palette_.text : palette_.muted;
            return CDRF_NEWFONT;
        }
    }
    return 0;
}

std::wstring TrayPanel::row_text(int item, int column) const {
    const auto* process = process_at(item);
    if (!process)
        return {};
    if (column == 0) {
        std::wstring text(family_label(*process));
        if (tree_.rows[item].family_size > 1)
            text += L"  \u00B7  " + std::to_wstring(tree_.rows[item].family_size);
        return text;
    }
    if (column == 1)
        return process->name;
    if (column == 3) {
        const auto& row = tree_.rows[item];
        const auto value = displayed_usage(row, *process).memory;
        return (displays_family_total(row) && row.partial_memory && value ? L"~" : L"") + memory_text(value);
    }
    return std::to_wstring(process->pid);
}

LRESULT TrayPanel::draw_header(NMCUSTOMDRAW& item) {
    const auto header = ListView_GetHeader(table_);
    if (item.dwDrawStage == CDDS_PREPAINT) {
        RECT area{};
        GetClientRect(header, &area);
        gloss(item.hdc, area, 0, palette_.hover, palette_.border, palette_);
        return CDRF_NOTIFYITEMDRAW;
    }
    if (item.dwDrawStage != CDDS_ITEMPREPAINT)
        return CDRF_DODEFAULT;
    wchar_t caption[32]{};
    HDITEMW info{};
    info.mask = HDI_TEXT;
    info.pszText = caption;
    info.cchTextMax = 32;
    Header_GetItem(header, static_cast<int>(item.dwItemSpec), &info);
    gloss(item.hdc, item.rc, 0, palette_.hover, palette_.border, palette_);
    RECT label = item.rc;
    label.left += px(7);
    label.right -= px(6);
    const auto title = std::wstring(caption) + (item.dwItemSpec == 3 && memory_first_ ? L" \u2193" : L"");
    draw_text(item.hdc, title, label, font_, palette_.text, item.dwItemSpec >= 2 ? DT_RIGHT : DT_LEFT);
    return CDRF_SKIPDEFAULT;
}

LRESULT CALLBACK TrayPanel::child_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                      UINT_PTR, DWORD_PTR data) {
    auto& panel = *reinterpret_cast<TrayPanel*>(data);
    if (window == panel.table_ && message == WM_NOTIFY) {
        auto& notify = *reinterpret_cast<NMHDR*>(lparam);
        if (notify.hwndFrom == ListView_GetHeader(window) && notify.code == NM_CUSTOMDRAW)
            return panel.draw_header(reinterpret_cast<NMCUSTOMDRAW&>(notify));
    }
    const auto result = DefSubclassProc(window, message, wparam, lparam);
    if (window == panel.search_ && (message == WM_PAINT || message == WM_PRINTCLIENT) &&
        !GetWindowTextLengthW(window)) {
        const auto dc = message == WM_PAINT ? GetDC(window) : reinterpret_cast<HDC>(wparam);
        const bool caret_hidden = message == WM_PAINT && GetFocus() == window && HideCaret(window);
        RECT area{};
        GetClientRect(window, &area);
        fill(dc, area, panel.palette_.panel);
        area.left += panel.px(5);
        draw_text(dc, qp::tr(L"Search apps or PID"), area, panel.font_, panel.palette_.muted, DT_LEFT);
        if (caret_hidden) ShowCaret(window);
        if (message == WM_PAINT) ReleaseDC(window, dc);
    }
    return result;
}

LRESULT TrayPanel::dispatch(UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_CREATE: return initialize() ? 0 : -1;
    case WM_SIZE: layout(); return 0;
    case WM_DPICHANGED:
        dpi_ = LOWORD(wparam);
        if (table_) {
            set_fonts();
            layout();
        }
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT frame{};
        const auto dc = BeginPaint(window_, &frame);
        paint(dc);
        EndPaint(window_, &frame);
        return 0;
    }
    case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(wparam), palette_.text);
        SetBkColor(reinterpret_cast<HDC>(wparam), palette_.panel);
        return reinterpret_cast<LRESULT>(panel_brush_);
    case WM_DRAWITEM:
        draw_button(*reinterpret_cast<DRAWITEMSTRUCT*>(lparam));
        return TRUE;
    case WM_NOTIFY: return notify(*reinterpret_cast<NMHDR*>(lparam));
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case User:
        case System:
            group_ = LOWORD(wparam) == System ? Group::System : Group::User;
            selection_.reset();
            refresh();
            break;
        case Find:
            if (HIWORD(wparam) == EN_CHANGE)
                refresh();
            break;
        case Open:
            hide();
            PostMessageW(owner_, tray_full_window, 0, 0);
            break;
        case Refresh:
            PostMessageW(owner_, tray_refresh_requested, 0, 0);
            break;
        case TopMemory:
            memory_first_ = !memory_first_;
            selection_.reset();
            refresh();
            InvalidateRect(ListView_GetHeader(table_), nullptr, FALSE);
            break;
        case Activate:
        case Close:
        case End: act(LOWORD(wparam)); break;
        case IDCANCEL: hide(); break;
        default: break;
        }
        return 0;
    case WM_TIMER:
        if (wparam == hover_check && !pinned_ && !action_busy_) {
            RECT area{};
            GetWindowRect(window_, &area);
            InflateRect(&area, px(4), px(4));
            RECT icon = anchor_;
            InflateRect(&icon, px(5), px(5));
            POINT cursor{};
            GetCursorPos(&cursor);
            if (PtInRect(&area, cursor) || PtInRect(&icon, cursor))
                last_inside_ = GetTickCount64();
            else if (GetTickCount64() - last_inside_ >= 350)
                hide();
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE && pinned_ && !action_busy_)
            hide();
        break;
    case WM_CLOSE: hide(); return 0;
    default: break;
    }
    return DefWindowProcW(window_, message, wparam, lparam);
}

LRESULT CALLBACK TrayPanel::window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto* panel = static_cast<TrayPanel*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        panel->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(panel));
    }
    auto* panel = reinterpret_cast<TrayPanel*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCDESTROY && panel) {
        panel->window_ = nullptr;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    }
    if (message != WM_NCDESTROY && panel)
        return panel->dispatch(message, wparam, lparam);
    return DefWindowProcW(window, message, wparam, lparam);
}

} // namespace qp
