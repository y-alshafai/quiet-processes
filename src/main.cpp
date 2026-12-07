#include "language.hpp"
#include "win_processes.hpp"
#include "win_shell.hpp"
#include "scroll_rail.hpp"
#include "details_worker.hpp"
#include "tray_panel.hpp"
#include "material.hpp"
#include "material_menu.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <clocale>
#include <cstdlib>
#include <cwchar>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

namespace {

constexpr wchar_t window_class[] = L"QuietProcesses.Trial05";
constexpr wchar_t admin_class[] = L"QuietProcesses.Trial05.Admin";
constexpr UINT snapshot_ready = WM_APP + 1;
constexpr UINT sync_refresh_timer = WM_APP + 2;
constexpr UINT tray_callback = WM_APP + 3;
constexpr UINT details_ready = WM_APP + 4;
constexpr UINT_PTR refresh_timer = 1;
constexpr UINT_PTR notice_timer = 2;
constexpr UINT_PTR tray_hover_timer = 3;
constexpr UINT refresh_interval = 5000;
constexpr int icon_resource = 101;
constexpr int min_width = 780;
constexpr int min_height = 510;

enum Control { Search = 200, Scope, Refresh, Live, Elevate, Appearance, Help, UserApps, Table, Path,
               Details, Actions, Run, Groups, Quit, About, Startup, SystemApps, TopMemory };
enum Action { Inspect = 300, ShowApp, SearchWeb, RunSelected, FileLocation, CopyPath, CloseApp, EndProcess,
              ExpandGroups, CollapseGroups, OpenMonitor, VerifyPublisher, PreferEfficiency, ResetEfficiency, OpenTray,
              ToggleExtraColumns, ScopeAll = 340, ScopeBackground, ScopeWindowed };
enum class Theme { System = 1, Light, Dark };
constexpr std::array displayed_columns{qp::Column::Name, qp::Column::Executable, qp::Column::Pid,
    qp::Column::Cpu, qp::Column::Memory, qp::Column::Scope, qp::Column::Threads};
constexpr std::array scope_names{L"Any window state", L"Background", L"With a window"};
constexpr wchar_t preferences_key[] = L"Software\\QuietProcesses";
constexpr wchar_t feedback_url[] = L"https://github.com/y-alshafai";
constexpr UINT first_language = 20;

void choose_language(HMENU menu) {
    const auto choices = CreatePopupMenu();
    if (!choices)
        return;
    AppendMenuW(choices, MF_STRING, first_language, L"English");
    AppendMenuW(choices, MF_STRING, first_language + 1, L"Français");
    AppendMenuW(choices, MF_STRING, first_language + 2, L"العربية");
    CheckMenuRadioItem(choices, first_language, first_language + 2,
                        first_language + static_cast<UINT>(qp::language()), MF_BYCOMMAND);
    if (!AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(choices), qp::tr(L"Language")))
        DestroyMenu(choices);
}

bool numeric_column(int index) {
    const auto column = displayed_columns[index];
    return column == qp::Column::Pid || column == qp::Column::Cpu ||
           column == qp::Column::Memory || column == qp::Column::Threads;
}

using qp::Palette;
using qp::hex;
using qp::memory_text;

void text(HDC dc, std::wstring_view value, RECT bounds, HFONT font, COLORREF color,
          UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

struct ProcessKey {
    std::uint32_t pid;
    std::wstring name;
    std::uint64_t created = 0;
};

struct DetailJob {
    std::atomic_bool canceled{false};
    std::wstring name;
    std::wstring report;
    qp::Report kind = qp::Report::Details;
    qp::Language language = qp::Language::English;
};

enum class ReportView { Details, Help, About };

struct DetailDialog {
    const DetailJob& job;
    HBRUSH background;
    Palette palette;
    HFONT font, heading;
    bool elevated;
    ReportView view;
    qp::ScrollRail rail{};
};

INT_PTR CALLBACK detail_dialog_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    constexpr int content = 420, copy = 421, settings = 422, feedback = 423;
    if (message == WM_INITDIALOG) {
        auto* data = reinterpret_cast<DetailDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, reinterpret_cast<LONG_PTR>(data));
        SetWindowTextW(window, data->job.name.c_str());
        qp::theme_frame(window, data->palette);
        const auto make = [&](DWORD ex, const wchar_t* type, const wchar_t* caption, DWORD style, int id) {
            const auto child = CreateWindowExW(ex, type, caption, WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS | style,
                0, 0, 0, 0, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(data->font), FALSE);
            return child;
        };
        const auto box = make(0, WC_EDITW, data->job.report.c_str(),
                              ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                                  (data->view == ReportView::About ? 0 : WS_VSCROLL) |
                                  (qp::language() == qp::Language::Arabic ? ES_RIGHT : ES_LEFT), content);
        if (qp::language() == qp::Language::Arabic)
            SetWindowLongPtrW(box, GWL_EXSTYLE, GetWindowLongPtrW(box, GWL_EXSTYLE) | WS_EX_RTLREADING);
        if (data->view != ReportView::About) {
            data->rail.attach(window, box, qp::ScrollTarget::Edit);
            data->rail.colors(data->palette.panel, data->palette.muted, data->palette.accent);
        }
        if (data->view == ReportView::Details)
            make(0, WC_BUTTONW, qp::tr(L"Copy report"), BS_OWNERDRAW, copy);
        if (data->view == ReportView::Details && data->job.kind == qp::Report::Startup)
            make(0, WC_BUTTONW, qp::tr(L"Startup settings"), BS_OWNERDRAW, settings);
        if (data->view == ReportView::About)
            make(0, WC_BUTTONW, qp::tr(L"GitHub feedback"), BS_OWNERDRAW, feedback);
        const auto done = make(0, WC_BUTTONW, qp::tr(data->view == ReportView::Help ? L"OK" : L"Close"), BS_OWNERDRAW, IDOK);
        RECT area{};
        GetClientRect(window, &area);
        SendMessageW(window, WM_SIZE, SIZE_RESTORED, MAKELPARAM(area.right, area.bottom));
        SetFocus(data->view == ReportView::Details ? box : done);
        return FALSE;
    }
    const auto* data = reinterpret_cast<const DetailDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!data)
        return FALSE;
    const bool heading = data->view != ReportView::Details;
    const auto px = [&](int pixels) { return MulDiv(pixels, GetDpiForWindow(window), 96); };
    switch (message) {
    case WM_SIZE: {
        const int width = LOWORD(lparam), height = HIWORD(lparam);
        const int content_top = px(heading ? 54 : 16);
        MoveWindow(GetDlgItem(window, content), px(20), content_top, std::max(0, width - px(40)),
                   std::max(0, height - content_top - px(55)), TRUE);
        if (const auto button = GetDlgItem(window, copy))
            MoveWindow(button, width - px(205), height - px(38), px(104), px(27), TRUE);
        MoveWindow(GetDlgItem(window, IDOK), width - px(93), height - px(38), px(77), px(27), TRUE);
        for (const int command : {settings, feedback})
            if (const auto link = GetDlgItem(window, command))
                MoveWindow(link, px(16), height - px(38), px(165), px(27), TRUE);
        InvalidateRect(window, nullptr, FALSE);
        return TRUE;
    }
    case WM_ERASEBKGND: return TRUE;
    case WM_PAINT: {
        RECT area{};
        GetClientRect(window, &area);
        PAINTSTRUCT frame{};
        const auto dc = BeginPaint(window, &frame);
        qp::gloss(dc, area, 0, data->palette.surface, data->palette.border, data->palette);
        qp::gloss(dc, {px(12), px(heading ? 46 : 8), area.right - px(12), area.bottom - px(47)}, px(18),
                  data->palette.panel, data->palette.border, data->palette);
        if (heading) {
            text(dc, data->view == ReportView::Help ? qp::tr(L"Browse apps and manage processes") : L"Quiet Processes",
                 {px(16), px(9), area.right - px(16), px(41)},
                 data->heading, data->palette.text);
            if (data->view == ReportView::Help)
                text(dc, std::wstring(L"Quiet Processes · ") + qp::tr(L"Trial 0.5"),
                     {px(16), area.bottom - px(38), area.right - px(105), area.bottom - px(11)}, data->font, data->palette.muted);
        }
        EndPaint(window, &frame);
        return TRUE;
    }
    case WM_DRAWITEM: {
        const auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
        const auto& palette = data->palette;
        const auto color = item.CtlID == IDOK || item.CtlID == feedback || (item.itemState & ODS_SELECTED)
            ? palette.hover : palette.panel;
        qp::gloss(item.hDC, item.rcItem, 0, palette.surface, palette.surface, palette);
        qp::gloss(item.hDC, item.rcItem, px(14), color, palette.border, palette);
        wchar_t label[64]{};
        GetWindowTextW(item.hwndItem, label, 64);
        text(item.hDC, label, item.rcItem, data->font, palette.text,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT)) {
            RECT focus = item.rcItem;
            InflateRect(&focus, -px(5), -px(4));
            DrawFocusRect(item.hDC, &focus);
        }
        return TRUE;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORDLG:
        SetTextColor(reinterpret_cast<HDC>(wparam), data->palette.text);
        SetBkColor(reinterpret_cast<HDC>(wparam), data->palette.panel);
        return reinterpret_cast<INT_PTR>(data->background);
    case WM_CLOSE:
        EndDialog(window, IDCANCEL);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wparam) == feedback && data->view == ReportView::About) {
            if (!qp::open_in_shell(window, feedback_url, data->elevated))
                qp::message(window, qp::tr(L"Windows could not open this item using the desktop shell."), L"Quiet Processes", MB_ICONWARNING);
            return TRUE;
        }
        if (LOWORD(wparam) == copy) {
            const bool copied = qp::copy_text(window, data->job.report);
            SetWindowTextW(GetDlgItem(window, copy), copied ? qp::tr(L"Copied") : qp::tr(L"Try copy again"));
            return TRUE;
        }
        if (LOWORD(wparam) == settings) {
            if (!qp::open_in_shell(window, L"ms-settings:startupapps", data->elevated))
                qp::message(window, qp::tr(L"Windows could not open Startup settings."), L"Quiet Processes", MB_ICONWARNING);
            return TRUE;
        }
        if (LOWORD(wparam) == IDOK || LOWORD(wparam) == IDCANCEL) {
            EndDialog(window, LOWORD(wparam));
            return TRUE;
        }
        break;
    default: break;
    }
    return FALSE;
}

bool system_dark() {
    DWORD light = 1;
    DWORD size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

void text(HDC dc, std::wstring_view value, RECT bounds, HFONT font, COLORREF color,
          UINT flags) {
    const auto previous = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, value.data(), static_cast<int>(value.size()), &bounds,
              flags | (qp::reads_right_to_left(value) ? DT_RTLREADING : 0));
    SelectObject(dc, previous);
}

void fill(HDC dc, const RECT& rect, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void round_box(HDC dc, const RECT& rect, int diameter, COLORREF color, COLORREF border) {
    const auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, color);
    SetDCPenColor(dc, border);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, diameter, diameter);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}

std::wstring cpu_text(std::optional<double> value) {
    if (!value)
        return L"\u2014";
    if (*value > 0 && *value < 0.1)
        return L"<0.1%";
    wchar_t buffer[32]{};
    std::swprintf(buffer, 32, L"%.1f%%", *value);
    return buffer;
}

struct App {
    HINSTANCE instance;
    HWND window = nullptr;
    HWND search = nullptr, scope = nullptr, refresh = nullptr, live_button = nullptr;
    HWND elevate = nullptr, appearance = nullptr, help = nullptr;
    HWND user_apps = nullptr, system_apps = nullptr, table = nullptr, header = nullptr, path = nullptr;
    HWND details = nullptr, actions = nullptr, run = nullptr, groups = nullptr, about = nullptr, startup = nullptr;
    HWND top_memory = nullptr;
    qp::ScrollRail process_scroll;
    std::unique_ptr<qp::TrayPanel> tray_panel;
    UINT taskbar_created = 0, reopen = 0;
    bool tray_registered = false, tray_v4 = false, hover_pending = false;
    RECT hover_anchor{};
    HBRUSH panel_brush = nullptr;
    HFONT normal_font = nullptr, title_font = nullptr, bold_font = nullptr;
    HIMAGELIST row_height = nullptr;
    UINT dpi = 96;
    Palette palette{};
    Theme theme = Theme::System;
    unsigned accent = 0;
    unsigned processors = 1;
    bool dark_colors = false, high_contrast = false;
    bool elevated = false, live = true, busy = false, refresh_queued = false, ready = false;
    bool rebuilding = false, timer_armed = false;
    DWORD refresh_error = 0;
    qp::Column column = qp::Column::Name;
    bool ascending = true;
    bool extra_columns = false;
    qp::Scope scope_selection = qp::Scope::All;
    qp::Group group_selection = qp::Group::User;
    qp::Snapshot snapshot, incoming;
    qp::View view;
    qp::Tree tree;
    qp::Expansion expansion, search_expansion;
    bool expand_all = false, searching = false, search_open = true;
    std::thread worker;
    std::thread detail_worker;
    std::shared_ptr<DetailJob> detail_job;
    qp::ImagePath selected_image;
    std::wstring selected_name = qp::tr(L"Process details");
    std::wstring selected_meta = qp::tr(L"Select a process to see its executable path.");
    std::wstring notice;
    std::optional<ProcessKey> history_process;
    bool history_family = false;
    std::size_t history_members = 0;
    bool history_memory_partial = false;
    std::uint64_t peak_memory = 0;
    std::array<qp::Usage, 25> history{};
    std::size_t history_count = 0;
    std::uint64_t history_time = 0;
    RECT details_card{}, table_frame{}, status_rect{}, search_frame{};
    int toolbar_right = 0;

    explicit App(HINSTANCE handle) : instance(handle) {}
    ~App();
    int px(int value) const { return MulDiv(value, static_cast<int>(dpi), 96); }
    HWND control(DWORD ex, const wchar_t* type, const wchar_t* caption, DWORD style, Control id) const;
    bool initialize();
    void set_fonts();
    void apply_theme();
    void apply_language(qp::Language value);
    void layout();
    void paint(HDC dc) const;
    void draw_button(const DRAWITEMSTRUCT& item) const;
    void draw_history(HDC dc) const;
    LRESULT draw_table(NMLVCUSTOMDRAW& item) const;
    LRESULT draw_header(NMCUSTOMDRAW& item) const;
    void draw_process_cell(HDC dc, std::size_t row, int column_index) const;
    std::wstring cell_text(std::size_t row, int column_index) const;
    void show_help() const;
    void show_about() const;
    void choose_theme();
    void group_menu();
    void scope_menu();
    void choose_scope(int value);
    void show_actions(POINT position);
    void perform_action(UINT action);
    void request_details(qp::Report kind = qp::Report::Details);
    void show_details();
    void show_report(const DetailJob& job, ReportView view = ReportView::Details) const;
    void run_application();
    void open_target(const std::wstring& target) const;
    bool add_tray_icon();
    void remove_tray_icon() const;
    RECT tray_anchor(POINT fallback) const;
    void show_tray(RECT anchor, bool focused);
    bool monitor_visible() const;
    void activate();
    void tray_menu(POINT position);
    void request_elevation();
    void start_refresh(bool manual = false);
    void finish_refresh();
    void sync_timer();
    std::optional<ProcessKey> selected_process() const;
    const qp::Process* process_at(int row) const;
    bool toggle_family(int row, int direction = 0);
    void rebuild(const std::optional<ProcessKey>& selection, bool keep_in_view);
    void update_selection();
    void update_history(const qp::Process* process, const qp::TreeRow* item);
    void update_sort() const;
    void list_text(NMLVDISPINFOW& info) const;
    LRESULT notify(NMHDR& message);
    LRESULT dispatch(UINT message, WPARAM wparam, LPARAM lparam);
};

LRESULT CALLBACK table_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                            UINT_PTR, DWORD_PTR data) {
    auto& app = *reinterpret_cast<App*>(data);
    if (message == WM_NOTIFY) {
        auto& notify = *reinterpret_cast<NMHDR*>(lparam);
        if (notify.hwndFrom == app.header && notify.code == NM_CUSTOMDRAW)
            return app.draw_header(*reinterpret_cast<NMCUSTOMDRAW*>(lparam));
    }
    return DefSubclassProc(window, message, wparam, lparam);
}

LRESULT CALLBACK search_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                             UINT_PTR, DWORD_PTR data) {
    auto& app = *reinterpret_cast<App*>(data);
    const auto result = DefSubclassProc(window, message, wparam, lparam);
    if (message == WM_SETFOCUS || message == WM_KILLFOCUS) {
        InvalidateRect(app.window, &app.search_frame, FALSE);
        InvalidateRect(window, nullptr, TRUE);
    } else if ((message == WM_PAINT || message == WM_PRINTCLIENT) && GetWindowTextLengthW(window) == 0) {
        RECT area{};
        GetClientRect(window, &area);
        const auto dc = message == WM_PAINT ? GetDC(window) : reinterpret_cast<HDC>(wparam);
        const bool caret_hidden = message == WM_PAINT && GetFocus() == window && HideCaret(window);
        fill(dc, area, app.palette.panel);
        area.left += app.px(8);
        text(dc, qp::tr(L"Search app, executable or PID"), area, app.normal_font, app.palette.muted);
        if (caret_hidden)
            ShowCaret(window);
        if (message == WM_PAINT)
            ReleaseDC(window, dc);
    }
    return result;
}

App::~App() {
    if (worker.joinable())
        worker.join();
    if (detail_worker.joinable())
        detail_worker.join();
    if (row_height)
        ImageList_Destroy(row_height);
    for (auto object : {static_cast<HGDIOBJ>(panel_brush), static_cast<HGDIOBJ>(normal_font),
                        static_cast<HGDIOBJ>(title_font), static_cast<HGDIOBJ>(bold_font)})
        if (object)
            DeleteObject(object);
}

HWND App::control(DWORD ex, const wchar_t* type, const wchar_t* caption, DWORD style, Control id) const {
    return CreateWindowExW(ex, type, caption, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | style, 0, 0, 0, 0, window,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
}

bool App::initialize() {
    DWORD stored_theme = 0;
    DWORD size = sizeof(stored_theme);
    if (RegGetValueW(HKEY_CURRENT_USER, preferences_key, L"Theme", RRF_RT_REG_DWORD, nullptr,
                     &stored_theme, &size) == ERROR_SUCCESS && stored_theme >= 1 && stored_theme <= 3)
        theme = static_cast<Theme>(stored_theme);
    dpi = GetDpiForWindow(window);
    elevated = qp::is_elevated();
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    reopen = RegisterWindowMessageW(L"QuietProcesses.Trial05.Show");
    processors = std::max<unsigned>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    if (elevated) {
        ChangeWindowMessageFilterEx(window, tray_callback, MSGFLT_ALLOW, nullptr);
        if (taskbar_created)
            ChangeWindowMessageFilterEx(window, taskbar_created, MSGFLT_ALLOW, nullptr);
    }
    const DWORD button = WS_TABSTOP | BS_OWNERDRAW;
    elevate = control(0, WC_BUTTONW, qp::tr(L"Run as administrator"), button, Elevate);
    appearance = control(0, WC_BUTTONW, qp::tr(L"Appearance"), button, Appearance);
    help = control(0, WC_BUTTONW, qp::tr(L"Help"), button, Help);
    search = control(0, WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, Search);
    scope = control(0, WC_BUTTONW, qp::tr(scope_names[0]), button, Scope);
    refresh = control(0, WC_BUTTONW, qp::tr(L"Refresh"), button, Refresh);
    live_button = control(0, WC_BUTTONW, qp::tr(L"Live refresh on"), button, Live);
    user_apps = control(0, WC_BUTTONW, qp::tr(L"User apps"), button, UserApps);
    system_apps = control(0, WC_BUTTONW, qp::tr(L"System"), button, SystemApps);
    table = control(0, WC_LISTVIEWW, qp::tr(L"Running processes"),
                    WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL | LVS_SHOWSELALWAYS, Table);
    path = control(0, WC_EDITW, L"", WS_TABSTOP | ES_READONLY | ES_AUTOHSCROLL, Path);
    details = control(0, WC_BUTTONW, qp::tr(L"Details"), button, Details);
    actions = control(0, WC_BUTTONW, qp::tr(L"Actions"), button, Actions);
    run = control(0, WC_BUTTONW, qp::tr(L"Run app\u2026"), button, Run);
    groups = control(0, WC_BUTTONW, qp::tr(L"View"), button, Groups);
    about = control(0, WC_BUTTONW, qp::tr(L"About"), button, About);
    startup = control(0, WC_BUTTONW, qp::tr(L"Startup"), button, Startup);
    top_memory = control(0, WC_BUTTONW, qp::tr(L"Top memory"), button, TopMemory);
    if (!search || !scope || !refresh || !live_button || !elevate || !appearance ||
        !help || !user_apps || !system_apps || !table || !path || !details || !actions ||
        !run || !groups || !about || !startup || !top_memory)
        return false;
    EnableWindow(details, FALSE);
    EnableWindow(actions, FALSE);
    if (elevated) {
        SetWindowTextW(elevate, qp::tr(L"Administrator access"));
        EnableWindow(elevate, FALSE);
    }
    SendMessageW(search, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(qp::tr(L"Search app, executable or PID")));
    SendMessageW(search, EM_SETLIMITTEXT, 260, 0);
    SetWindowSubclass(search, search_proc, 1, reinterpret_cast<DWORD_PTR>(this));
    ListView_SetExtendedListViewStyle(table, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    std::array names{qp::tr(L"App"), qp::tr(L"Executable"), L"PID", L"CPU", qp::tr(L"Memory"), qp::tr(L"Scope"), qp::tr(L"Threads")};
    for (int i = 0; i < static_cast<int>(names.size()); ++i) {
        LVCOLUMNW entry{};
        entry.mask = LVCF_TEXT | LVCF_FMT;
        entry.pszText = const_cast<wchar_t*>(names[i]);
        entry.fmt = numeric_column(i) ? LVCFMT_RIGHT : LVCFMT_LEFT;
        ListView_InsertColumn(table, i, &entry);
    }
    SetWindowTheme(table, L"", L"");
    header = ListView_GetHeader(table);
    SetWindowTheme(header, L"", L"");
    SetWindowSubclass(table, table_proc, 1, reinterpret_cast<DWORD_PTR>(this));
    process_scroll.attach(window, table, qp::ScrollTarget::Report);
    tray_panel = std::make_unique<qp::TrayPanel>(instance, window, snapshot, elevated);
    set_fonts();
    apply_theme();
    update_sort();
    layout();
    add_tray_icon();
    start_refresh();
    return true;
}

void App::set_fonts() {
    const auto old_normal = normal_font;
    const auto old_title = title_font;
    const auto old_bold = bold_font;
    auto make = [&](int points, int weight) {
        return CreateFontW(-px(points), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    };
    normal_font = make(13, FW_NORMAL);
    title_font = make(23, FW_SEMIBOLD);
    bold_font = make(13, FW_SEMIBOLD);
    for (const auto handle : {search, scope, refresh, live_button, elevate, appearance, help,
                              user_apps, system_apps, table, header, path, details, actions, run, groups, about, startup,
                              top_memory})
        SendMessageW(handle, WM_SETFONT, reinterpret_cast<WPARAM>(normal_font), TRUE);
    for (const auto font : {old_normal, old_title, old_bold})
        if (font)
            DeleteObject(font);
    const auto spacing = ImageList_Create(1, px(24), ILC_COLOR32, 0, 1);
    if (spacing) {
        ListView_SetImageList(table, spacing, LVSIL_SMALL);
        if (row_height)
            ImageList_Destroy(row_height);
        row_height = spacing;
    }
}

void App::apply_theme() {
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, contrast.cbSize, &contrast, 0);
    high_contrast = (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
    const BOOL dark = !high_contrast && (theme == Theme::Dark || (theme == Theme::System && system_dark()));
    dark_colors = dark;
    palette = qp::quiet_palette(dark, high_contrast, accent);
    if (panel_brush)
        DeleteObject(panel_brush);
    panel_brush = CreateSolidBrush(palette.panel);
    qp::theme_frame(window, palette);
    ListView_SetBkColor(table, palette.panel);
    ListView_SetTextBkColor(table, palette.panel);
    ListView_SetTextColor(table, palette.text);
    const auto thumb = high_contrast ? palette.text : (dark_colors ? hex(0x69768C) : hex(0xA1AEC1));
    process_scroll.colors(palette.panel, thumb, palette.accent);
    if (tray_panel)
        tray_panel->colors(palette);
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void App::apply_language(qp::Language value) {
    qp::set_language(value);
    const auto stored = static_cast<DWORD>(value);
    RegSetKeyValueW(HKEY_CURRENT_USER, preferences_key, L"Language", REG_DWORD, &stored, sizeof(stored));
    const std::pair<HWND, const wchar_t*> captions[]{
        {elevate, elevated ? L"Administrator access" : L"Run as administrator"}, {appearance, L"Appearance"},
        {help, L"Help"}, {about, L"About"}, {scope, scope_names[static_cast<unsigned>(scope_selection)]},
        {refresh, L"Refresh"}, {live_button, live ? L"Live refresh on" : L"Live refresh off"},
        {details, detail_job && detail_job->kind != qp::Report::Startup ? L"Loading\u2026" : L"Details"},
        {startup, detail_job && detail_job->kind == qp::Report::Startup ? L"Loading\u2026" : L"Startup"},
        {actions, L"Actions"}, {run, L"Run app\u2026"}, {groups, L"View"}, {table, L"Running processes"},
        {top_memory, L"Top memory"}
    };
    for (const auto& [control, caption] : captions)
        SetWindowTextW(control, qp::tr(caption));
    SendMessageW(search, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(qp::tr(L"Search app, executable or PID")));
    constexpr std::array labels{L"App", L"Executable", L"PID", L"CPU", L"Memory", L"Scope", L"Threads"};
    for (std::size_t i = 0; i < labels.size(); ++i) {
        LVCOLUMNW label{};
        label.mask = LVCF_TEXT;
        label.pszText = const_cast<wchar_t*>(qp::tr(labels[i]));
        ListView_SetColumn(table, static_cast<int>(i), &label);
    }
    notice.clear();
    rebuild(selected_process(), true);
    if (tray_panel)
        tray_panel->localize();
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void App::layout() {
    RECT client{};
    GetClientRect(window, &client);
    if (client.right < px(520) || client.bottom < px(370))
        return;
    const auto width = static_cast<int>(client.right);
    const auto height = static_cast<int>(client.bottom);
    const int margin = px(20);
    const int right = width - margin;
    auto position = [](HWND handle, int x, int y, int w, int h) {
        MoveWindow(handle, x, y, w, h, TRUE);
    };
    position(about, right - px(63), px(17), px(63), px(27));
    position(help, right - px(123), px(17), px(54), px(27));
    position(appearance, right - px(230), px(17), px(101), px(27));
    position(elevate, right - px(396), px(17), px(160), px(27));
    toolbar_right = right;
    position(live_button, right - px(98), px(73), px(98), px(29));
    position(refresh, right - px(181), px(73), px(77), px(29));
    position(run, right - px(268), px(73), px(81), px(29));
    position(startup, right - px(360), px(73), px(86), px(29));
    position(groups, right - px(437), px(73), px(71), px(29));
    position(scope, right - px(582), px(73), px(139), px(29));
    search_frame = {margin, px(73), right - px(590), px(102)};
    position(search, margin + px(4), px(79), search_frame.right - margin - px(8), px(18));
    SendMessageW(search, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(px(8), px(8)));

    position(user_apps, margin, px(113), px(142), px(26));
    position(system_apps, margin + px(148), px(113), px(105), px(26));
    position(top_memory, right - px(98), px(113), px(98), px(26));
    const int table_left = margin;
    const int table_top = px(148);
    const int table_bottom = height - px(146);
    table_frame = {table_left, table_top, right, table_bottom};
    const int inset = px(4);
    position(table, table_left + inset, table_top + inset, right - table_left - 2 * inset,
             table_bottom - table_top - 2 * inset);
    const auto exe_width = std::clamp((right - table_left) / 3, px(185), px(330));
    const std::array fixed{exe_width, px(68), px(75), px(104), extra_columns ? px(96) : 0,
                           extra_columns ? px(72) : 0};
    int name_width = right - table_left - 2 * inset - GetSystemMetricsForDpi(SM_CXVSCROLL, dpi);
    for (const int column_width : fixed)
        name_width -= column_width;
    ListView_SetColumnWidth(table, 0, std::max(px(122), name_width));
    for (unsigned i = 0; i < fixed.size(); ++i)
        ListView_SetColumnWidth(table, static_cast<int>(i + 1), fixed[i]);
    process_scroll.sync();

    details_card = {margin, height - px(137), right, height - px(35)};
    position(details, right - px(157), height - px(127), px(69), px(25));
    position(actions, right - px(82), height - px(127), px(70), px(25));
    position(path, margin + px(12), height - px(80), right - margin - px(246), px(18));
    status_rect = {margin, height - px(32), right, height - px(5)};
    InvalidateRect(window, nullptr, TRUE);
}

void App::paint(HDC dc) const {
    RECT client{};
    GetClientRect(window, &client);
    qp::gloss(dc, client, 0, palette.surface, palette.border, palette);
    const int margin = px(20);
    RECT mark{margin, px(13), margin + px(36), px(49)};
    qp::gloss(dc, mark, px(14), palette.hover, palette.border, palette);
    for (int row = 0; row < 3; ++row) {
        const int center = px(22 + row * 8);
        fill(dc, {margin + px(8), center, margin + px(28), center + px(2)}, palette.accent);
        const int left = margin + px(row == 1 ? 14 : 22);
        round_box(dc, {left - px(3), center - px(2), left + px(4), center + px(5)}, px(4),
                  palette.accent, palette.accent);
    }
    text(dc, L"Quiet Processes", {margin + px(47), px(13), toolbar_right - px(408), px(49)},
         title_font, palette.text);
    fill(dc, {margin, px(61), toolbar_right, px(61) + 1}, palette.border);
    qp::gloss(dc, search_frame, px(14), palette.panel, GetFocus() == search ? palette.accent : palette.border, palette);
    qp::gloss(dc, table_frame, px(18), palette.panel, palette.border, palette);
    qp::gloss(dc, details_card, px(18), palette.panel, palette.border, palette);
    if (snapshot.ram_total) {
        auto reading = memory_text(snapshot.ram_used) + L" / " + memory_text(snapshot.ram_total);
        if (qp::language() == qp::Language::Arabic)
            reading = L"\u202A" + reading + L"\u202C";
        const auto label = qp::tr(L"PC RAM  ") + reading;
        text(dc, label, {toolbar_right - px(333), px(113), toolbar_right - px(110), px(139)},
             normal_font, palette.muted, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    RECT details_title{details_card.left + px(12), details_card.top + px(9),
                       details_card.right - px(236), details_card.top + px(31)};
    text(dc, selected_name, details_title, bold_font, palette.text);
    details_title.top += px(21);
    details_title.bottom += px(21);
    text(dc, selected_meta, details_title, normal_font, palette.muted);
    if (history_process) {
        std::wstring hint = qp::tr(L"Working set  \u00B7  RAM in use by this process");
        if (history_family)
            hint = qp::tr(L"App total  \u00B7  ") + std::to_wstring(history_members) +
                qp::tr(L" processes  \u00B7  shared RAM can be counted more than once");
        if (history_memory_partial)
            hint += qp::tr(L"  \u00B7  partial total");
        text(dc, hint, {details_card.left + px(12), details_card.bottom - px(28),
                        details_card.right - px(245), details_card.bottom - px(9)}, normal_font, palette.muted);
    }
    draw_history(dc);

    std::wstring status;
    if (refresh_error) {
        status = ready ? qp::tr(L"Refresh failed. Showing the last snapshot. ") : qp::tr(L"Could not list processes. ");
        status += qp::tr(L"Windows error ") + std::to_wstring(refresh_error);
    } else if (!notice.empty()) {
        status = notice;
    } else if (ready) {
        wchar_t time[32]{};
        GetTimeFormatEx(qp::locale_name(), TIME_NOSECONDS, &snapshot.finished, nullptr, time, 32);
        status = std::to_wstring(tree.families) + qp::tr(L" apps  \u00B7  ") +
                 std::to_wstring(view.rows.size()) + qp::tr(L" processes  \u00B7  Updated ") + time;
        if (!snapshot.windows_available)
            status += qp::tr(L"  \u00B7  Window status unavailable");
        else if (!snapshot.services_available)
            status += qp::tr(L"  \u00B7  Service details limited");
    } else {
        status = qp::tr(L"Reading processes\u2026");
    }
    const std::wstring_view access = elevated ? qp::tr(L"Administrator access") : qp::tr(L"Standard access");
    RECT left_status = status_rect;
    left_status.right -= px(175);
    text(dc, status, left_status, normal_font, palette.muted);
    text(dc, access, status_rect, bold_font, elevated ? palette.accent : palette.muted,
         DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

void App::draw_history(HDC dc) const {
    if (!history_process)
        return;
    const auto right = details_card.right - px(12);
    const auto left = right - px(216);
    fill(dc, {left - px(12), details_card.top + px(16), left - px(12) + 1,
              details_card.bottom - px(12)}, palette.border);
    const auto latest = history_count ? history[history_count - 1] : qp::Usage{};
    const std::array labels{L"CPU  " + cpu_text(latest.cpu),
        L"RAM  " +
        (history_memory_partial && latest.memory ? L"~" + memory_text(latest.memory) : memory_text(latest.memory))};
    for (int metric = 0; metric < 2; ++metric) {
        const int x = left + px(112 * metric);
        const int y = details_card.top + px(43);
        text(dc, labels[metric], {x, y, x + px(106), y + px(18)}, normal_font, palette.muted);
        const int top = y + px(20);
        const int base = details_card.bottom - px(12);
        fill(dc, {x, base, x + px(103), base + 1}, palette.border);
        if (history_count < 2)
            continue;
        const auto value_at = [&](std::size_t sample) -> std::optional<double> {
            if (metric == 0)
                return history[sample].cpu;
            if (history[sample].memory)
                return static_cast<double>(*history[sample].memory);
            return std::nullopt;
        };
        double maximum = metric == 0 ? 1.0 : 1024.0 * 1024;
        for (std::size_t i = 0; i < history_count; ++i)
            maximum = std::max(maximum, value_at(i).value_or(0.0));
        const auto old = SelectObject(dc, GetStockObject(DC_PEN));
        SetDCPenColor(dc, metric == 0 || high_contrast ? palette.accent :
                      (dark_colors ? hex(0x9DB9EF) : hex(0x426DA7)));
        bool drawing = false;
        for (std::size_t i = 0; i < history_count; ++i) {
            const auto value = value_at(i);
            if (!value) {
                drawing = false;
                continue;
            }
            const auto point_x = x + MulDiv(static_cast<int>(i + history.size() - history_count), px(103),
                                           static_cast<int>(history.size() - 1));
            const int point_y = base - 1 - static_cast<int>(*value / maximum * (base - top - 1));
            if (!drawing)
                MoveToEx(dc, point_x, point_y, nullptr);
            else
                LineTo(dc, point_x, point_y);
            drawing = true;
        }
        SelectObject(dc, old);
    }
}

void App::draw_button(const DRAWITEMSTRUCT& item) const {
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const bool primary = item.CtlID == Run || (item.CtlID == Elevate && !elevated);
    const bool active = (item.CtlID == Live && live) ||
        (item.CtlID == UserApps && group_selection == qp::Group::User) ||
        (item.CtlID == SystemApps && group_selection == qp::Group::System) ||
        (item.CtlID == TopMemory && column == qp::Column::Memory && !ascending);
    fill(item.hDC, item.rcItem, palette.surface);
    const auto color = pressed || primary || active ? palette.hover : palette.panel;
    qp::gloss(item.hDC, item.rcItem, px(14), color, palette.border, palette);
    wchar_t caption[64]{};
    GetWindowTextW(item.hwndItem, caption, 64);
    if (item.CtlID == Live)
        lstrcpyW(caption, live ? qp::tr(L"Live on") : qp::tr(L"Live off"));
    const bool menu = item.CtlID == Scope || item.CtlID == Groups || item.CtlID == Appearance || item.CtlID == Actions;
    RECT label = item.rcItem;
    if (menu)
        label.right -= px(13);
    text(item.hDC, caption, label, primary ? bold_font : normal_font,
         active ? (high_contrast ? palette.selected_text : palette.accent) : (disabled ? palette.muted : palette.text),
         DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (menu) {
        const auto x = item.rcItem.right - px(12);
        const auto y = (item.rcItem.top + item.rcItem.bottom) / 2;
        const POINT caret[]{{x - px(3), y - px(1)}, {x, y + px(2)}, {x + px(3), y - px(1)}};
        const auto previous = SelectObject(item.hDC, GetStockObject(DC_PEN));
        SetDCPenColor(item.hDC, palette.muted);
        Polyline(item.hDC, caret, 3);
        SelectObject(item.hDC, previous);
    }
    if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT)) {
        RECT focus = item.rcItem;
        InflateRect(&focus, -px(4), -px(4));
        DrawFocusRect(item.hDC, &focus);
    }
}

LRESULT App::draw_table(NMLVCUSTOMDRAW& item) const {
    switch (item.nmcd.dwDrawStage) {
    case CDDS_PREPAINT: return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
    case CDDS_POSTPAINT:
        if (tree.rows.empty()) {
            RECT area{};
            GetClientRect(table, &area);
            area.top = px(45);
            area.bottom = area.top + px(28);
            const wchar_t* message = ready ? qp::tr(L"No processes match this view.") :
                (refresh_error ? qp::tr(L"Process list unavailable. Select Refresh to try again.") : qp::tr(L"Reading processes\u2026"));
            text(item.nmcd.hdc, message, area, normal_font, palette.muted,
                 DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        return CDRF_DODEFAULT;
    case CDDS_ITEMPREPAINT:
        item.clrText = palette.text;
        item.clrTextBk = palette.panel;
        return CDRF_NOTIFYSUBITEMDRAW;
    case CDDS_ITEMPREPAINT | CDDS_SUBITEM:
        if (item.nmcd.dwItemSpec < tree.rows.size() &&
            (item.iSubItem < 5 || (item.nmcd.uItemState & CDIS_SELECTED))) {
            draw_process_cell(item.nmcd.hdc, item.nmcd.dwItemSpec, item.iSubItem);
            return CDRF_SKIPDEFAULT;
        }
        item.clrText = item.iSubItem == 0 ? palette.text : palette.muted;
        item.clrTextBk = palette.panel;
        return CDRF_NEWFONT;
    default: return CDRF_DODEFAULT;
    }
}

void App::draw_process_cell(HDC dc, std::size_t row, int column_index) const {
    RECT bounds{};
    if (!ListView_GetSubItemRect(table, static_cast<int>(row), column_index, LVIR_BOUNDS, &bounds))
        return;
    if (column_index == 0)
        bounds.right = bounds.left + ListView_GetColumnWidth(table, 0);
    const bool selected = (ListView_GetItemState(table, static_cast<int>(row), LVIS_SELECTED) & LVIS_SELECTED) != 0;
    fill(dc, bounds, selected ? palette.selected_fill : palette.panel);
    const auto& entry = tree.rows[row];
    const auto ink = selected ? palette.selected_text : palette.text;
    const auto tree_ink = high_contrast ? ink : palette.tree;
    const auto value = cell_text(row, column_index);
    RECT label = bounds;
    label.left += px(7);
    label.right -= px(5);
    if (column_index == 0) {
        const auto indent = px(static_cast<int>(std::min<std::size_t>(entry.depth, 6)) * 14);
        const auto middle = (bounds.top + bounds.bottom) / 2;
        const auto marker_x = bounds.left + px(11) + indent;
        if (entry.family_size > 1) {
            const auto prior_pen = SelectObject(dc, GetStockObject(DC_PEN));
            SetDCPenColor(dc, tree_ink);
            POINT arrow[3]{};
            if (entry.expanded) {
                arrow[0] = {marker_x - px(3), middle - px(2)};
                arrow[1] = {marker_x + px(1), middle + px(2)};
                arrow[2] = {marker_x + px(5), middle - px(2)};
            } else {
                arrow[0] = {marker_x, middle - px(4)};
                arrow[1] = {marker_x + px(4), middle};
                arrow[2] = {marker_x, middle + px(4)};
            }
            Polyline(dc, arrow, 3);
            SelectObject(dc, prior_pen);
        } else if (entry.depth > 0) {
            fill(dc, {marker_x, bounds.top, marker_x + 1, middle + 1}, palette.border);
            fill(dc, {marker_x, middle, marker_x + px(7), middle + 1}, palette.border);
        }
        label.left = bounds.left + px(25) + indent;
        text(dc, value, label, entry.family_size > 1 ? bold_font : normal_font,
             entry.family_size > 1 ? tree_ink : ink);
    } else {
        const bool right = numeric_column(column_index);
        if (displayed_columns[column_index] == qp::Column::Memory && peak_memory && !high_contrast) {
            const auto used = qp::displayed_usage(entry, snapshot.processes[entry.process]).memory;
            if (used && *used > 0) {
                const double ratio = static_cast<double>(*used) / static_cast<double>(peak_memory);
                const int width = static_cast<int>((label.right - label.left) * ratio);
                const auto tint = qp::blend(selected ? palette.selected_fill : palette.panel, palette.tree, 26);
                fill(dc, {label.right - width, bounds.bottom - px(2), label.right, bounds.bottom - 1}, tint);
            }
        }
        text(dc, value, label, normal_font, ink,
             (right ? DT_RIGHT : DT_LEFT) | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
}

LRESULT App::draw_header(NMCUSTOMDRAW& item) const {
    if (item.dwDrawStage == CDDS_PREPAINT) {
        RECT area{};
        GetClientRect(header, &area);
        qp::gloss(item.hdc, area, 0, palette.hover, palette.border, palette);
        return CDRF_NOTIFYITEMDRAW;
    }
    if (item.dwDrawStage != CDDS_ITEMPREPAINT)
        return CDRF_DODEFAULT;
    wchar_t caption[32]{};
    HDITEMW data{};
    data.mask = HDI_TEXT;
    data.pszText = caption;
    data.cchTextMax = 32;
    Header_GetItem(header, static_cast<int>(item.dwItemSpec), &data);
    qp::gloss(item.hdc, item.rc, 0, palette.hover, palette.border, palette);
    fill(item.hdc, {item.rc.left, item.rc.bottom - 1, item.rc.right, item.rc.bottom}, palette.border);
    RECT label = item.rc;
    label.left += px(8);
    label.right -= px(8);
    std::wstring value(caption);
    const auto index = static_cast<std::size_t>(item.dwItemSpec);
    if (index >= displayed_columns.size())
        return CDRF_DODEFAULT;
    if (displayed_columns[index] == column)
        value += ascending ? L" \u2191" : L" \u2193";
    const bool right = numeric_column(static_cast<int>(index));
    text(item.hdc, value, label, bold_font, palette.text,
         (right ? DT_RIGHT : DT_LEFT) | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    return CDRF_SKIPDEFAULT;
}

void App::show_help() const {
    DetailJob help;
    help.name = qp::tr(L"Quiet Processes Help");
    help.report = qp::tr(
        L"Use System or User apps to switch groups. Expand an app with its arrow or the Right key. "
        L"The App and Executable columns show the readable name and the exact filename. "
        L"Use View to expand all groups or show Scope and Threads. "
        L"Click a column to sort. CPU uses total processor capacity and Memory shows the working set. "
        L"Collapsed rows show family totals. A tilde marks a partial total. CPU needs two consecutive samples.\r\n\r\n"
        L"Select a process for its recent activity. Details shows deeper properties. Actions includes an offline "
        L"publisher check, an efficiency preference, and the original launch and close controls. "
        L"Use Startup to review startup folders and Run entries.\r\n\r\n"
        L"Close windows lets the app prompt you to save. End process closes one process immediately "
        L"and can discard unsaved work. Windows may restrict process details.\r\n\r\n"
        L"Close the window to keep Quiet Processes by the clock. Hover over or click its tray icon for the "
        L"quick process panel. Activate, close, or end a process there, or choose Open window. "
        L"Live refresh pauses when both views are hidden. F5 refreshes manually.\r\n\r\n"
        L"Use Top memory to put higher RAM users first. The Memory column shows RAM currently resident "
        L"in each process. App totals can count the same shared RAM more than once. PC RAM shows the "
        L"physical memory used and the total capacity for the whole computer.");
    show_report(help, ReportView::Help);
}

void App::show_about() const {
    DetailJob about;
    about.name = qp::tr(L"About Quiet Processes");
    about.report = std::wstring(qp::tr(L"Trial 0.5")) + L"\r\n" + qp::tr(L"Built by Yamen Alshafai") +
        L"\r\n\r\n" + qp::tr(L"A Windows process monitor from the designer of Quiet Switch.") + L"\r\n\r\n" + feedback_url;
    show_report(about, ReportView::About);
}

void App::choose_theme() {
    const HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    AppendMenuW(menu, MF_STRING, 1, qp::tr(L"System"));
    AppendMenuW(menu, MF_STRING, 2, qp::tr(L"Light"));
    AppendMenuW(menu, MF_STRING, 3, qp::tr(L"Dark"));
    CheckMenuRadioItem(menu, 1, 3, static_cast<UINT>(theme), MF_BYCOMMAND);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 10, qp::tr(L"Accent \u00B7 Sage"));
    AppendMenuW(menu, MF_STRING, 11, qp::tr(L"Accent \u00B7 Blue"));
    AppendMenuW(menu, MF_STRING, 12, qp::tr(L"Accent \u00B7 Violet"));
    AppendMenuW(menu, MF_STRING, 13, qp::tr(L"Accent \u00B7 Amber"));
    CheckMenuRadioItem(menu, 10, 13, 10 + accent, MF_BYCOMMAND);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    choose_language(menu);
    RECT button{};
    GetWindowRect(appearance, &button);
    std::array<COLORREF, 4> swatches{};
    for (unsigned index = 0; index < swatches.size(); ++index)
        swatches[index] = qp::quiet_palette(dark_colors, false, index).accent;
    const auto choice = qp::open_menu(window, menu, {button.right, button.bottom}, palette,
                                      qp::tr(L"Appearance"), true, &swatches);
    DestroyMenu(menu);
    if (choice >= 1 && choice <= 3) {
        theme = static_cast<Theme>(choice);
        const auto stored = static_cast<DWORD>(theme);
        RegSetKeyValueW(HKEY_CURRENT_USER, preferences_key, L"Theme", REG_DWORD, &stored, sizeof(stored));
        apply_theme();
    } else if (choice >= 10 && choice <= 13) {
        accent = static_cast<unsigned>(choice - 10);
        apply_theme();
    } else if (choice >= first_language && choice <= first_language + 2) {
        apply_language(static_cast<qp::Language>(choice - first_language));
    }
}

void App::group_menu() {
    const HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    AppendMenuW(menu, MF_STRING, ExpandGroups, qp::tr(L"Expand all app groups"));
    AppendMenuW(menu, MF_STRING, CollapseGroups, qp::tr(L"Collapse all app groups"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (extra_columns ? MF_CHECKED : MF_UNCHECKED), ToggleExtraColumns,
                qp::tr(L"Show Scope and Threads columns"));
    RECT button{};
    GetWindowRect(groups, &button);
    const auto choice = qp::open_menu(window, menu, {button.left, button.bottom}, palette, qp::tr(L"View"));
    DestroyMenu(menu);
    if (choice)
        perform_action(static_cast<UINT>(choice));
}

void App::scope_menu() {
    const HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    for (unsigned index = 0; index < scope_names.size(); ++index)
        AppendMenuW(menu, MF_STRING, ScopeAll + index, qp::tr(scope_names[index]));
    CheckMenuRadioItem(menu, ScopeAll, ScopeWindowed,
                      ScopeAll + static_cast<UINT>(scope_selection), MF_BYCOMMAND);
    RECT button{};
    GetWindowRect(scope, &button);
    const auto choice = qp::open_menu(window, menu, {button.left, button.bottom}, palette, qp::tr(L"Window state"));
    DestroyMenu(menu);
    if (choice >= ScopeAll && choice <= ScopeWindowed)
        choose_scope(choice - ScopeAll);
}

void App::choose_scope(int value) {
    if (!snapshot.windows_available && value != 0)
        return;
    scope_selection = static_cast<qp::Scope>(value);
    SetWindowTextW(scope, qp::tr(scope_names[value]));
    InvalidateRect(scope, nullptr, TRUE);
    if (ready)
        rebuild(selected_process(), true);
}

void App::show_actions(POINT position) {
    const auto* process = process_at(ListView_GetNextItem(table, -1, LVNI_SELECTED));
    if (!process)
        return;
    const ProcessKey original{process->pid, process->name, process->created};
    const auto created = selected_image.created;
    const HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    const UINT file = selected_image.available ? MF_ENABLED : MF_GRAYED;
    const UINT executable = selected_image.available && qp::fold(selected_image.text).ends_with(L".exe") ?
        MF_ENABLED : MF_GRAYED;
    const UINT windows = process->has_window && selected_image.available ? MF_ENABLED : MF_GRAYED;
    const UINT close = qp::manageable(*process) ? windows : MF_GRAYED;
    const UINT end = qp::manageable(*process) ? file : MF_GRAYED;
    AppendMenuW(menu, MF_STRING, Inspect, qp::tr(L"Process details"));
    AppendMenuW(menu, MF_STRING | windows, ShowApp, qp::tr(L"Bring app window forward"));
    AppendMenuW(menu, MF_STRING, SearchWeb, qp::tr(L"Search executable name online"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | executable, RunSelected, qp::tr(L"Run this executable\u2026"));
    AppendMenuW(menu, MF_STRING | file, FileLocation, qp::tr(L"Open file location"));
    AppendMenuW(menu, MF_STRING | file, CopyPath, qp::tr(L"Copy executable path"));
    AppendMenuW(menu, MF_STRING | file, VerifyPublisher, qp::tr(L"Verify publisher offline"));
    const HMENU power = CreatePopupMenu();
    if (power) {
        AppendMenuW(power, MF_STRING, PreferEfficiency, qp::tr(L"Prefer efficiency"));
        AppendMenuW(power, MF_STRING, ResetEfficiency, qp::tr(L"Use Windows default"));
        if (!AppendMenuW(menu, MF_POPUP | end, reinterpret_cast<UINT_PTR>(power), qp::tr(L"Power preference")))
            DestroyMenu(power);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | close, CloseApp, qp::tr(L"Close app windows"));
    AppendMenuW(menu, MF_STRING | end, EndProcess, qp::tr(L"End process\u2026"));
    const auto choice = qp::open_menu(window, menu, position, palette, qp::tr(L"Actions"));
    DestroyMenu(menu);
    if (choice) {
        const auto active = selected_process();
        if (active && active->pid == original.pid && active->name == original.name &&
            active->created == original.created &&
            CompareFileTime(&created, &selected_image.created) == 0)
            perform_action(static_cast<UINT>(choice));
    }
}

void App::open_target(const std::wstring& target) const {
    if (!target.empty() && !qp::open_in_shell(window, target, elevated)) {
        qp::message(window, qp::tr(L"Windows could not open this item using the desktop shell."),
                    L"Quiet Processes", MB_ICONWARNING | MB_OK);
    }
}

void App::run_application() {
    const auto file = qp::choose_executable(window);
    if (file.empty())
        return;
    if (!qp::fold(file).ends_with(L".exe")) {
        qp::message(window, qp::tr(L"Choose a Windows executable with the .exe extension."),
                    L"Quiet Processes", MB_ICONINFORMATION | MB_OK);
        return;
    }
    open_target(file);
}

void App::perform_action(UINT action) {
    if (action == ToggleExtraColumns) {
        extra_columns = !extra_columns;
        if (!extra_columns && (column == qp::Column::Scope || column == qp::Column::Threads)) {
            column = qp::Column::Name;
            ascending = true;
            update_sort();
            rebuild(selected_process(), true);
        }
        layout();
        return;
    }
    if (action == ExpandGroups || action == CollapseGroups) {
        (searching ? search_open : expand_all) = action == ExpandGroups;
        (searching ? search_expansion : expansion).clear();
        rebuild(selected_process(), true);
        return;
    }
    const auto* active = process_at(ListView_GetNextItem(table, -1, LVNI_SELECTED));
    if (!active)
        return;
    const auto process = *active;
    const auto image = selected_image;
    if (action == Inspect) {
        request_details();
        return;
    }
    if (action == SearchWeb) {
        open_target(qp::process_search_url(process.name));
        return;
    }
    if (!image.available)
        return;
    if (action == VerifyPublisher) {
        request_details(qp::Report::Publisher);
        return;
    }
    if (action == RunSelected) {
        if (!qp::fold(image.text).ends_with(L".exe"))
            return;
        const auto prompt = qp::tr(L"Run this executable using its default startup behavior?\r\n\r\n") + image.text;
        if (qp::message(window, prompt.c_str(), qp::tr(L"Run executable"),
                        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
            open_target(image.text);
        return;
    }
    if (action == FileLocation || action == CopyPath) {
        const bool ok = action == FileLocation ? qp::reveal_file(image.text) : qp::copy_text(window, image.text);
        if (!ok)
            qp::message(window, qp::tr(L"Windows could not complete this action."), L"Quiet Processes", MB_ICONWARNING);
        return;
    }
    if (action != ShowApp && action != CloseApp && action != EndProcess &&
        action != PreferEfficiency && action != ResetEfficiency)
        return;
    if (action == EndProcess) {
        if (!qp::confirm_end_process(window, process))
            return;
    }
    const auto command = action == ShowApp ? qp::ProcessAction::ShowWindow :
                         action == CloseApp ? qp::ProcessAction::CloseWindow :
                         action == PreferEfficiency ? qp::ProcessAction::EcoMode :
                         action == ResetEfficiency ? qp::ProcessAction::DefaultPower : qp::ProcessAction::EndProcess;
    const auto result = qp::act_on_process(process, image.created, command);
    if (result != ERROR_SUCCESS) {
        const auto failure = result == ERROR_NOT_FOUND ?
            qp::tr(L"The process changed or has no available window on this desktop.") :
            (qp::tr(L"Windows could not complete this action (error ") + std::to_wstring(result) + L").");
        qp::message(window, failure.c_str(), L"Quiet Processes", MB_ICONWARNING | MB_OK);
    } else if (action != ShowApp) {
        if (action == PreferEfficiency || action == ResetEfficiency) {
            notice = (action == PreferEfficiency ? qp::tr(L"Efficiency preferred for ") : qp::tr(L"Windows power preference restored for ")) +
                process.name;
            InvalidateRect(window, &status_rect, FALSE);
            SetTimer(window, notice_timer, 6000, nullptr);
        }
        start_refresh(true);
    }
}

void App::request_details(qp::Report kind) {
    const auto* active = process_at(ListView_GetNextItem(table, -1, LVNI_SELECTED));
    if ((kind != qp::Report::Startup && !active) || detail_job)
        return;
    const auto pid = active ? active->pid : 0;
    const auto started = snapshot.started;
    const auto created = selected_image.created;
    auto job = std::make_shared<DetailJob>();
    job->kind = kind;
    job->language = qp::language();
    job->name = kind == qp::Report::Startup ? qp::tr(L"Startup review") :
        active->name + (kind == qp::Report::Publisher ? qp::tr(L" \u2014 Publisher verification") : qp::tr(L" \u2014 Process details"));
    detail_job = job;
    EnableWindow(details, FALSE);
    EnableWindow(startup, FALSE);
    const auto loading = kind == qp::Report::Startup ? startup : details;
    SetWindowTextW(loading, qp::tr(L"Loading\u2026"));
    try {
        detail_worker = std::thread([job, pid, started, created, destination = window] {
            try {
                job->report = qp::request_report(job->kind, pid, started, created, job->canceled, job->language);
            } catch (...) {
                job->report = qp::tr(L"Process details are unavailable.");
            }
            if (!job->canceled)
                PostMessageW(destination, details_ready, 0, 0);
        });
    } catch (...) {
        detail_job.reset();
        SetWindowTextW(details, qp::tr(L"Details"));
        SetWindowTextW(startup, qp::tr(L"Startup"));
        EnableWindow(details, active != nullptr);
        EnableWindow(startup, TRUE);
        qp::message(window, qp::tr(L"Windows could not start the details request."), L"Quiet Processes", MB_ICONWARNING);
    }
}

void App::show_details() {
    if (detail_worker.joinable())
        detail_worker.join();
    auto job = std::move(detail_job);
    SetWindowTextW(details, qp::tr(L"Details"));
    SetWindowTextW(startup, qp::tr(L"Startup"));
    EnableWindow(details, selected_process().has_value());
    EnableWindow(startup, TRUE);
    if (!job || job->language != qp::language() || !IsWindowVisible(window) || IsIconic(window))
        return;
    show_report(*job);
}

void App::show_report(const DetailJob& job, ReportView view) const {
    struct alignas(DWORD) {
        DLGTEMPLATE layout;
        WORD menu, window_class, title;
    } dialog{};
    dialog.layout.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN | DS_CENTER | DS_MODALFRAME;
    dialog.layout.cx = view == ReportView::Help ? 390 : view == ReportView::About ? 325 : 400;
    dialog.layout.cy = view == ReportView::About ? 160 : view == ReportView::Help ? 263 : 270;
    const auto brush = CreateSolidBrush(palette.panel);
    LOGFONTW spec{};
    const auto font = GetObjectW(normal_font, sizeof(spec), &spec) ? CreateFontIndirectW(&spec) : nullptr;
    LOGFONTW large{};
    const auto heading_font = GetObjectW(title_font, sizeof(large), &large) ? CreateFontIndirectW(&large) : nullptr;
    const auto label = font ? font : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    DetailDialog data{job, brush, palette, label, heading_font ? heading_font : label, elevated, view};
    DialogBoxIndirectParamW(instance, &dialog.layout, window, detail_dialog_proc, reinterpret_cast<LPARAM>(&data));
    if (font)
        DeleteObject(font);
    if (heading_font)
        DeleteObject(heading_font);
    if (brush)
        DeleteObject(brush);
}

bool App::add_tray_icon() {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uID = 1;
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    data.uCallbackMessage = tray_callback;
    const auto size = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    data.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(icon_resource),
                                              IMAGE_ICON, size, size, LR_SHARED));
    lstrcpynW(data.szTip, elevated ? qp::tr(L"Quiet Processes (administrator)") : L"Quiet Processes", 128);
    tray_registered = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    data.uVersion = NOTIFYICON_VERSION_4;
    tray_v4 = tray_registered && Shell_NotifyIconW(NIM_SETVERSION, &data);
    return tray_registered;
}

void App::remove_tray_icon() const {
    if (!tray_registered)
        return;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &data);
}

RECT App::tray_anchor(POINT fallback) const {
    NOTIFYICONIDENTIFIER icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = window;
    icon.uID = 1;
    RECT anchor{};
    if (SUCCEEDED(Shell_NotifyIconGetRect(&icon, &anchor)) && !IsRectEmpty(&anchor))
        return anchor;
    if ((fallback.x == -1 && fallback.y == -1) || (fallback.x == 0 && fallback.y == 0))
        GetCursorPos(&fallback);
    return {fallback.x - 6, fallback.y - 6, fallback.x + 7, fallback.y + 7};
}

void App::show_tray(RECT anchor, bool focused) {
    if (tray_panel && tray_panel->show(anchor, focused)) {
        sync_timer();
        if (!live || !ready)
            start_refresh(true);
    } else if (focused) {
        activate();
    }
}

bool App::monitor_visible() const {
    return (IsWindowVisible(window) && !IsIconic(window)) || (tray_panel && tray_panel->visible());
}

void App::activate() {
    if (tray_panel)
        tray_panel->hide();
    const bool was_hidden = !IsWindowVisible(window);
    ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window);
    if (was_hidden && live)
        sync_timer();
}

void App::tray_menu(POINT position) {
    KillTimer(window, tray_hover_timer);
    hover_pending = false;
    if (tray_panel)
        tray_panel->hide();
    const HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    AppendMenuW(menu, MF_STRING, OpenTray, qp::tr(L"Show process panel"));
    AppendMenuW(menu, MF_STRING, OpenMonitor, qp::tr(L"Open full window"));
    SetMenuDefaultItem(menu, OpenTray, FALSE);
    AppendMenuW(menu, MF_STRING, Run, qp::tr(L"Run app\u2026"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, Quit, qp::tr(L"Exit Quiet Processes"));
    SetForegroundWindow(window);
    const auto choice = qp::open_menu(window, menu, position, palette, qp::tr(L"Quiet Processes tray menu"));
    DestroyMenu(menu);
    PostMessageW(window, WM_NULL, 0, 0);
    if (choice == OpenTray)
        show_tray(tray_anchor(position), true);
    else if (choice == OpenMonitor)
        activate();
    else if (choice == Run) {
        activate();
        run_application();
    } else if (choice == Quit) {
        DestroyWindow(window);
    }
}

void App::request_elevation() {
    if (elevated)
        return;
    std::wstring executable(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (length == 0 || length == executable.size()) {
        qp::message(window, qp::tr(L"Windows did not provide the app's executable path."), L"Quiet Processes", MB_ICONWARNING);
        return;
    }
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_FLAG_NO_UI;
    request.hwnd = window;
    request.lpVerb = L"runas";
    request.lpFile = executable.c_str();
    request.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&request)) {
        PostMessageW(window, WM_COMMAND, Quit, 0);
    } else {
        const auto error = GetLastError();
        if (error != ERROR_CANCELLED) {
            const auto failure = qp::tr(L"Windows could not start administrator mode. Error ") + std::to_wstring(error);
            qp::message(window, failure.c_str(), L"Quiet Processes", MB_ICONWARNING);
        }
    }
}

void App::start_refresh(bool manual) {
    if (busy) {
        refresh_queued = refresh_queued || manual;
        return;
    }
    busy = true;
    try {
        worker = std::thread([this] {
            try {
                incoming = qp::take_snapshot(true);
            } catch (...) {
                incoming = {};
                incoming.error = ERROR_NOT_ENOUGH_MEMORY;
            }
            PostMessageW(window, snapshot_ready, 0, 0);
        });
    } catch (...) {
        busy = false;
        refresh_error = ERROR_NOT_ENOUGH_MEMORY;
        InvalidateRect(window, &status_rect, FALSE);
    }
    if (manual && timer_armed)
        SetTimer(window, refresh_timer, refresh_interval, nullptr);
}

void App::finish_refresh() {
    if (!worker.joinable())
        return;
    worker.join();
    busy = false;
    refresh_error = incoming.error;
    if (!refresh_error) {
        const auto previous = selected_process();
        if (!monitor_visible())
            incoming.sample_time = 0;
        const auto elapsed = incoming.sample_time > snapshot.sample_time ?
            incoming.sample_time - snapshot.sample_time : 0;
        if (snapshot.sample_time && elapsed >= 5000000 && elapsed <= 150000000)
            qp::measure_cpu(incoming.processes, snapshot.processes, elapsed, processors);
        snapshot = std::move(incoming);
        ready = true;
        if (!snapshot.windows_available) {
            scope_selection = qp::Scope::All;
            SetWindowTextW(scope, qp::tr(scope_names[0]));
        }
        EnableWindow(scope, snapshot.windows_available);
        rebuild(previous, false);
        if (tray_panel && tray_panel->visible())
            tray_panel->refresh();
    }
    InvalidateRect(window, &status_rect, FALSE);
    InvalidateRect(table, nullptr, FALSE);
    if (std::exchange(refresh_queued, false) && monitor_visible())
        start_refresh(true);
}

void App::sync_timer() {
    const bool visible = monitor_visible();
    const bool should_run = live && visible;
    if (!visible) {
        snapshot.sample_time = 0;
        history_time = 0;
        history_count = 0;
    }
    if (should_run == timer_armed)
        return;
    if (!should_run) {
        KillTimer(window, refresh_timer);
        timer_armed = false;
        return;
    }
    timer_armed = SetTimer(window, refresh_timer, refresh_interval, nullptr) != 0;
    start_refresh();
}

std::optional<ProcessKey> App::selected_process() const {
    const auto row = ListView_GetNextItem(table, -1, LVNI_SELECTED);
    const auto* process = process_at(row);
    return process ? std::optional(ProcessKey{process->pid, process->name, process->created}) : std::nullopt;
}

const qp::Process* App::process_at(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= tree.rows.size())
        return nullptr;
    return &snapshot.processes[tree.rows[row].process];
}

bool App::toggle_family(int row, int direction) {
    const auto* process = process_at(row);
    if (!process || tree.rows[row].family_size <= 1)
        return false;
    const bool open = tree.rows[row].expanded;
    if ((direction > 0 && open) || (direction < 0 && !open))
        return true;
    const auto key = std::wstring(qp::family_key(*process));
    auto& active_expansion = searching ? search_expansion : expansion;
    if (active_expansion.erase(key) == 0)
        active_expansion.insert(key);
    rebuild(ProcessKey{process->pid, process->name, process->created}, true);
    return true;
}

void App::rebuild(const std::optional<ProcessKey>& selection, bool keep_in_view) {
    wchar_t query[261]{};
    GetWindowTextW(search, query, 261);
    auto next = qp::make_view(snapshot.processes, scope_selection, static_cast<int>(group_selection),
                              query, column, ascending);
    const bool query_active = std::wstring_view(query).find_first_not_of(L" \t\r\n") != std::wstring_view::npos;
    if (query_active && !searching) {
        search_open = true;
        search_expansion.clear();
    }
    searching = query_active;
    auto next_tree = qp::make_tree(snapshot.processes, next, searching ? search_expansion : expansion,
                                   searching ? search_open : expand_all);
    const auto previous_row = ListView_GetNextItem(table, -1, LVNI_SELECTED);
    rebuilding = true;
    SendMessageW(table, WM_SETREDRAW, FALSE, 0);
    ListView_SetItemState(table, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    view = std::move(next);
    tree = std::move(next_tree);
    peak_memory = 0;
    for (const auto& entry : tree.rows)
        peak_memory = std::max(peak_memory, qp::displayed_usage(entry, snapshot.processes[entry.process]).memory.value_or(0));
    ListView_SetItemCountEx(table, static_cast<int>(tree.rows.size()), LVSICF_NOSCROLL);
    if (selection) {
        const auto row = std::find_if(tree.rows.begin(), tree.rows.end(), [&](const qp::TreeRow& entry) {
            const auto& process = snapshot.processes[entry.process];
            return process.pid == selection->pid && process.name == selection->name &&
                (!selection->created || !process.created || process.created == selection->created);
        });
        if (row != tree.rows.end()) {
            const auto index = static_cast<int>(row - tree.rows.begin());
            const UINT state = LVIS_SELECTED | LVIS_FOCUSED;
            ListView_SetItemState(table, index, state, state);
            if (keep_in_view && index != previous_row)
                ListView_EnsureVisible(table, index, FALSE);
        }
    }
    if (keep_in_view && ListView_GetNextItem(table, -1, LVNI_SELECTED) < 0 && !tree.rows.empty())
        ListView_EnsureVisible(table, 0, FALSE);
    SendMessageW(table, WM_SETREDRAW, TRUE, 0);
    process_scroll.sync();
    rebuilding = false;
    update_selection();
    InvalidateRect(window, &status_rect, FALSE);
    const RECT memory_summary{toolbar_right - px(333), px(113), toolbar_right - px(109), px(140)};
    InvalidateRect(window, &memory_summary, FALSE);
    SetWindowTextW(user_apps, (qp::tr(L"User apps  ") + std::to_wstring(view.group_counts[1])).c_str());
    SetWindowTextW(system_apps, (qp::tr(L"System  ") + std::to_wstring(view.group_counts[0])).c_str());
    InvalidateRect(user_apps, nullptr, FALSE);
    InvalidateRect(system_apps, nullptr, FALSE);
    InvalidateRect(table, nullptr, FALSE);
}

void App::update_selection() {
    const auto row = ListView_GetNextItem(table, -1, LVNI_SELECTED);
    const auto* active = process_at(row);
    update_history(active, active ? &tree.rows[row] : nullptr);
    EnableWindow(details, active && !detail_job);
    EnableWindow(actions, active != nullptr);
    if (!active) {
        selected_name = qp::tr(L"Process details");
        selected_meta = qp::tr(L"Select a process to see its executable path.");
        if (!selected_image.text.empty())
            SetWindowTextW(path, L"");
        selected_image = {};
    } else {
        const auto& process = *active;
        selected_name = process.name;
        selected_meta = L"PID " + std::to_wstring(process.pid) + qp::tr(L"  \u00B7  Parent PID ") +
                        std::to_wstring(process.parent_pid) + qp::tr(L"  \u00B7  Threads ") +
                        std::to_wstring(process.threads);
        if (!process.services.empty())
            selected_meta += qp::tr(L"  \u00B7  Services ") + process.services;
        auto image = qp::read_image_path(process, snapshot.started);
        if (image.text != selected_image.text)
            SetWindowTextW(path, image.text.c_str());
        selected_image = std::move(image);
    }
    InvalidateRect(window, &details_card, FALSE);
}

void App::update_history(const qp::Process* process, const qp::TreeRow* item) {
    if (!process || !item) {
        history_process.reset();
        history_count = 0;
        history_time = 0;
        return;
    }
    const bool family = qp::displays_family_total(*item);
    if (!history_process || history_process->pid != process->pid ||
        history_process->created != process->created || history_process->name != process->name ||
        history_family != family) {
        history_process = ProcessKey{process->pid, process->name, process->created};
        history_count = 0;
        history_time = 0;
    }
    history_family = family;
    history_members = item->family_size;
    history_memory_partial = family && item->partial_memory;
    if (!snapshot.sample_time || history_time == snapshot.sample_time || IsIconic(window) || !IsWindowVisible(window))
        return;
    if (history_time && snapshot.sample_time - history_time > 150000000)
        history_count = 0;
    history_time = snapshot.sample_time;
    if (history_count == history.size()) {
        std::move(history.begin() + 1, history.end(), history.begin());
        --history_count;
    }
    history[history_count++] = qp::displayed_usage(*item, *process);
}

void App::update_sort() const {
    for (int i = 0; i < Header_GetItemCount(header); ++i) {
        HDITEMW item{};
        item.mask = HDI_FORMAT;
        Header_GetItem(header, i, &item);
        item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (i < static_cast<int>(displayed_columns.size()) && displayed_columns[i] == column)
            item.fmt |= ascending ? HDF_SORTUP : HDF_SORTDOWN;
        Header_SetItem(header, i, &item);
    }
    InvalidateRect(header, nullptr, TRUE);
    InvalidateRect(top_memory, nullptr, TRUE);
}

void App::list_text(NMLVDISPINFOW& info) const {
    auto& item = info.item;
    if (!(item.mask & LVIF_TEXT) || !item.pszText || item.cchTextMax <= 0 ||
        !process_at(item.iItem))
        return;
    const auto value = cell_text(static_cast<std::size_t>(item.iItem), item.iSubItem);
    lstrcpynW(item.pszText, value.c_str(), item.cchTextMax);
}

std::wstring App::cell_text(std::size_t row, int column_index) const {
    const auto& entry = tree.rows[row];
    const auto& process = snapshot.processes[entry.process];
    if (column_index < 0 || column_index >= static_cast<int>(displayed_columns.size()))
        return {};
    const bool use_total = qp::displays_family_total(entry);
    const auto& usage = qp::displayed_usage(entry, process);
    switch (displayed_columns[column_index]) {
    case qp::Column::Name: {
        std::wstring value(qp::family_label(process));
        if (entry.family_size > 1)
            value += L"  \u00B7  " + std::to_wstring(entry.family_size);
        return value;
    }
    case qp::Column::Executable: return process.name;
    case qp::Column::Pid: return std::to_wstring(process.pid);
    case qp::Column::Cpu:
        return (use_total && usage.cpu && entry.partial_cpu ? L"~" : L"") + cpu_text(usage.cpu);
    case qp::Column::Memory:
        return (use_total && usage.memory && entry.partial_memory ? L"~" : L"") + memory_text(usage.memory);
    case qp::Column::Scope:
        return !snapshot.windows_available ? qp::tr(L"Unknown") : (process.has_window ? qp::tr(L"Windowed") : qp::tr(L"Background"));
    case qp::Column::Threads: return std::to_wstring(process.threads);
    default: return {};
    }
}

LRESULT App::notify(NMHDR& message) {
    if (message.hwndFrom != table)
        return 0;
    switch (message.code) {
    case LVN_GETDISPINFOW:
        list_text(reinterpret_cast<NMLVDISPINFOW&>(message));
        break;
    case LVN_ITEMCHANGED: {
        const auto& change = reinterpret_cast<const NMLISTVIEW&>(message);
        if (!rebuilding && ((change.uNewState ^ change.uOldState) & LVIS_SELECTED))
            update_selection();
        break;
    }
    case LVN_ODSTATECHANGED: {
        const auto& change = reinterpret_cast<const NMLVODSTATECHANGE&>(message);
        if (!rebuilding && ((change.uNewState ^ change.uOldState) & LVIS_SELECTED))
            update_selection();
        break;
    }
    case LVN_COLUMNCLICK: {
        const auto& click = reinterpret_cast<const NMLISTVIEW&>(message);
        if (click.iSubItem < 0 || click.iSubItem >= static_cast<int>(displayed_columns.size()))
            break;
        const auto clicked = displayed_columns[click.iSubItem];
        ascending = clicked == column ? !ascending : clicked != qp::Column::Cpu && clicked != qp::Column::Memory;
        column = clicked;
        update_sort();
        rebuild(selected_process(), true);
        break;
    }
    case NM_CLICK:
    case NM_DBLCLK: {
        const auto& click = reinterpret_cast<const NMITEMACTIVATE&>(message);
        if (click.iItem < 0)
            break;
        const bool arrow = click.iSubItem == 0 && click.ptAction.x < px(25);
        if (message.code == NM_CLICK && arrow)
            toggle_family(click.iItem);
        if (message.code == NM_DBLCLK && !arrow && !toggle_family(click.iItem))
            request_details();
        break;
    }
    case NM_RCLICK: {
        const auto& click = reinterpret_cast<const NMITEMACTIVATE&>(message);
        if (click.iItem >= 0) {
            ListView_SetItemState(table, click.iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            auto position = click.ptAction;
            ClientToScreen(table, &position);
            show_actions(position);
        }
        break;
    }
    case LVN_KEYDOWN: {
        const auto& key = reinterpret_cast<const NMLVKEYDOWN&>(message);
        const int row = ListView_GetNextItem(table, -1, LVNI_SELECTED);
        if (key.wVKey == VK_LEFT || key.wVKey == VK_RIGHT || key.wVKey == VK_SPACE)
            toggle_family(row, key.wVKey == VK_LEFT ? -1 : (key.wVKey == VK_RIGHT ? 1 : 0));
        break;
    }
    case NM_CUSTOMDRAW:
        return draw_table(reinterpret_cast<NMLVCUSTOMDRAW&>(message));
    }
    return 0;
}

LRESULT App::dispatch(UINT message, WPARAM wparam, LPARAM lparam) {
    if (taskbar_created && message == taskbar_created) {
        if (!add_tray_icon() && !IsWindowVisible(window))
            activate();
        return 0;
    }
    if (reopen && message == reopen) {
        activate();
        return 0;
    }
    switch (message) {
    case WM_CREATE: return initialize() ? 0 : -1;
    case WM_SIZE:
        if (table) {
            if (wparam != SIZE_MINIMIZED)
                layout();
            PostMessageW(window, sync_refresh_timer, 0, 0);
        }
        return 0;
    case WM_SHOWWINDOW:
        if (table)
            PostMessageW(window, sync_refresh_timer, 0, 0);
        return 0;
    case WM_GETMINMAXINFO: {
        auto& limits = *reinterpret_cast<MINMAXINFO*>(lparam);
        const UINT current_dpi = GetDpiForWindow(window);
        limits.ptMinTrackSize = {MulDiv(min_width, current_dpi ? current_dpi : 96, 96),
                                 MulDiv(min_height, current_dpi ? current_dpi : 96, 96)};
        return 0;
    }
    case WM_DPICHANGED: {
        dpi = LOWORD(wparam);
        set_fonts();
        const auto& bounds = *reinterpret_cast<RECT*>(lparam);
        SetWindowPos(window, nullptr, bounds.left, bounds.top, bounds.right - bounds.left,
                    bounds.bottom - bounds.top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout();
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        if (table)
            apply_theme();
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT painting{};
        HDC dc = BeginPaint(window, &painting);
        paint(dc);
        EndPaint(window, &painting);
        return 0;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORLISTBOX:
        if (panel_brush) {
            const auto dc = reinterpret_cast<HDC>(wparam);
            SetTextColor(dc, palette.text);
            SetBkColor(dc, palette.panel);
            return reinterpret_cast<LRESULT>(panel_brush);
        }
        break;
    case WM_DRAWITEM: {
        const auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
        if (item.CtlType == ODT_BUTTON)
            draw_button(item);
        return TRUE;
    }
    case WM_NOTIFY: return notify(*reinterpret_cast<NMHDR*>(lparam));
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case Search: if (HIWORD(wparam) == EN_CHANGE && ready) rebuild(selected_process(), true); break;
        case Scope: scope_menu(); break;
        case ScopeAll:
        case ScopeBackground:
        case ScopeWindowed: choose_scope(LOWORD(wparam) - ScopeAll); break;
        case UserApps:
        case SystemApps:
            group_selection = LOWORD(wparam) == SystemApps ? qp::Group::System : qp::Group::User;
            rebuild(selected_process(), true);
            break;
        case Refresh: start_refresh(true); break;
        case TopMemory:
            column = qp::Column::Memory;
            ascending = false;
            update_sort();
            rebuild(std::nullopt, true);
            break;
        case Live:
            live = !live;
            SetWindowTextW(live_button, live ? qp::tr(L"Live refresh on") : qp::tr(L"Live refresh off"));
            sync_timer();
            InvalidateRect(live_button, nullptr, TRUE);
            break;
        case Elevate: request_elevation(); break;
        case Appearance: choose_theme(); break;
        case Help: show_help(); break;
        case About: show_about(); break;
        case Startup: request_details(qp::Report::Startup); break;
        case Run: run_application(); break;
        case Groups: group_menu(); break;
        case Details: request_details(); break;
        case Actions: {
            RECT button{};
            GetWindowRect(actions, &button);
            show_actions({button.left, button.bottom});
            break;
        }
        case Quit: DestroyWindow(window); break;
        default: break;
        }
        return 0;
    case WM_TIMER:
        if (wparam == tray_hover_timer) {
            KillTimer(window, tray_hover_timer);
            hover_pending = false;
            POINT cursor{};
            GetCursorPos(&cursor);
            auto check = hover_anchor;
            InflateRect(&check, px(4), px(4));
            if (PtInRect(&check, cursor))
                show_tray(hover_anchor, false);
            return 0;
        }
        if (wparam == notice_timer) {
            KillTimer(window, notice_timer);
            notice.clear();
            InvalidateRect(window, &status_rect, FALSE);
        }
        if (wparam == refresh_timer && live && monitor_visible()) {
            start_refresh();
        }
        return 0;
    case sync_refresh_timer: sync_timer(); return 0;
    case qp::tray_visibility_notice: sync_timer(); return 0;
    case qp::tray_refresh_requested: start_refresh(true); return 0;
    case qp::tray_full_window: activate(); return 0;
    case snapshot_ready: finish_refresh(); return 0;
    case details_ready: show_details(); return 0;
    case tray_callback: {
        const auto event = LOWORD(lparam);
        POINT position{GET_X_LPARAM(wparam), GET_Y_LPARAM(wparam)};
        if (!tray_v4 || (position.x == -1 && position.y == -1))
            GetCursorPos(&position);
        if ((tray_v4 && (event == NIN_SELECT || event == NIN_KEYSELECT)) ||
            (!tray_v4 && event == WM_LBUTTONUP)) {
            KillTimer(window, tray_hover_timer);
            hover_pending = false;
            show_tray(tray_anchor(position), true);
        } else if ((event == WM_MOUSEMOVE || event == NIN_POPUPOPEN) && !hover_pending &&
                   tray_panel && !tray_panel->visible()) {
            hover_anchor = tray_anchor(position);
            hover_pending = SetTimer(window, tray_hover_timer, 125, nullptr) != 0;
        } else if (event == WM_CONTEXTMENU || (!tray_v4 && event == WM_RBUTTONUP)) {
            tray_menu(position);
        }
        return 0;
    }
    case WM_CLOSE:
        if (tray_registered) {
            ShowWindow(window, SW_HIDE);
            sync_timer();
        } else {
            DestroyWindow(window);
        }
        return 0;
    case WM_ENDSESSION:
        if (wparam)
            DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        tray_panel.reset();
        remove_tray_icon();
        if (detail_job)
            detail_job->canceled = true;
        KillTimer(window, refresh_timer);
        if (worker.joinable())
            worker.join();
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto* app = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        app->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return app ? app->dispatch(message, wparam, lparam) : DefWindowProcW(window, message, wparam, lparam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR arguments, int show) {
    std::setlocale(LC_CTYPE, ".UTF8");
    int detail_status = 0;
    if (qp::run_detail_mode(arguments, detail_status))
        return detail_status;
    DWORD stored_language = 0;
    DWORD size = sizeof(stored_language);
    if (RegGetValueW(HKEY_CURRENT_USER, preferences_key, L"Language", RRF_RT_REG_DWORD, nullptr,
                     &stored_language, &size) == ERROR_SUCCESS && stored_language <= static_cast<DWORD>(qp::Language::Arabic))
        qp::set_language(static_cast<qp::Language>(stored_language));
    const bool administrator = qp::is_elevated();
    const auto* class_name = administrator ? admin_class : window_class;
    const HANDLE lock = CreateMutexW(nullptr, FALSE, administrator ? L"Local\\QuietProcesses.Trial05.Admin" :
                                                                   L"Local\\QuietProcesses.Trial05");
    struct InstanceLock {
        HANDLE mutex;
        ~InstanceLock() { if (mutex) CloseHandle(mutex); }
    } instance_lock{lock};
    if (lock && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (const auto other = FindWindowW(class_name, nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(other, &pid);
            if (pid)
                AllowSetForegroundWindow(pid);
            const auto reopen = RegisterWindowMessageW(L"QuietProcesses.Trial05.Show");
            if (reopen)
                PostMessageW(other, reopen, 0, 0);
        }
        return EXIT_SUCCESS;
    }
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    if (!InitCommonControlsEx(&controls))
        return EXIT_FAILURE;
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.lpfnWndProc = window_proc;
    type.hInstance = instance;
    type.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(icon_resource));
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.lpszClassName = class_name;
    if (!RegisterClassExW(&type))
        return EXIT_FAILURE;
    App app(instance);
    const UINT dpi = GetDpiForSystem();
    RECT available{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &available, 0);
    const int width = std::min(MulDiv(1070, dpi, 96), static_cast<int>(available.right - available.left));
    const int height = std::min(MulDiv(740, dpi, 96), static_cast<int>(available.bottom - available.top));
    const auto window = CreateWindowExW(WS_EX_CONTROLPARENT, class_name, L"Quiet Processes",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        available.left + (available.right - available.left - width) / 2,
        available.top + (available.bottom - available.top - height) / 2, width, height,
        nullptr, nullptr, instance, &app);
    if (!window) {
        qp::message(nullptr, qp::tr(L"The program could not create its main window."), L"Quiet Processes", MB_ICONERROR);
        return EXIT_FAILURE;
    }
    ShowWindow(window, show);
    SetFocus(app.search);
    MSG message{};
    int status;
    while ((status = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (app.tray_panel && app.tray_panel->translate(message))
            continue;
        if (message.message == WM_KEYDOWN) {
            if (message.wParam == VK_F5) {
                app.start_refresh(true);
                continue;
            }
            if (message.wParam == VK_RETURN && GetFocus() == app.table) {
                const int row = ListView_GetNextItem(app.table, -1, LVNI_SELECTED);
                if (!app.toggle_family(row))
                    app.request_details();
                continue;
            }
            if (message.wParam == 'F' && GetKeyState(VK_CONTROL) < 0) {
                SetFocus(app.search);
                SendMessageW(app.search, EM_SETSEL, 0, -1);
                continue;
            }
            if (message.wParam == 'A' && GetKeyState(VK_CONTROL) < 0 &&
                (GetFocus() == app.search || GetFocus() == app.path)) {
                SendMessageW(GetFocus(), EM_SETSEL, 0, -1);
                continue;
            }
        }
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return status < 0 ? EXIT_FAILURE : static_cast<int>(message.wParam);
}
