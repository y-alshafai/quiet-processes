#pragma once

#include <windows.h>

#include "process_model.hpp"

namespace qp {

struct Snapshot {
    std::vector<Process> processes;
    FILETIME started{};
    SYSTEMTIME finished{};
    DWORD error = ERROR_SUCCESS;
    bool windows_available = false;
    bool services_available = false;
    std::uint64_t sample_time = 0;
    std::uint64_t ram_total = 0;
    std::uint64_t ram_used = 0;
};

struct ImagePath {
    std::wstring text;
    bool available = false;
    FILETIME created{};
};

enum class ProcessAction { ShowWindow, CloseWindow, EndProcess, EcoMode, DefaultPower };

Snapshot take_snapshot(bool metrics = false);
std::uint64_t filetime_ticks(FILETIME value);
ImagePath read_image_path(const Process& process, FILETIME snapshot_start);
bool manageable(const Process& process);
DWORD act_on_process(const Process& process, FILETIME created, ProcessAction action);
std::wstring inspect_process(const Process& process, FILETIME snapshot_start);
bool is_elevated();

} // namespace qp
