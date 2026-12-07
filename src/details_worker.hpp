#pragma once

#include "win_processes.hpp"
#include "language.hpp"

#include <atomic>

namespace qp {

enum class Report { Details, Publisher, Startup };

bool run_detail_mode(const wchar_t* arguments, int& status);
std::wstring request_report(Report kind, DWORD pid, FILETIME snapshot_start,
                            FILETIME identity, const std::atomic_bool& canceled, Language language);

} // namespace qp
