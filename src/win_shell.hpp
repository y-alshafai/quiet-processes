#pragma once

#include <windows.h>
#include <string>

namespace qp {

struct Process;
int message(HWND owner, const wchar_t* text, const wchar_t* caption, UINT flags);
bool confirm_end_process(HWND owner, const Process& process);
bool open_in_shell(HWND owner, const std::wstring& target, bool elevated);
bool reveal_file(const std::wstring& file);
bool copy_text(HWND owner, const std::wstring& text);
std::wstring choose_executable(HWND owner);
std::wstring process_search_url(const std::wstring& executable);

} // namespace qp
