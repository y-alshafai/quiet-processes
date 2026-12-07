#include "win_processes.hpp"

#include <dwmapi.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <winsvc.h>

#include <algorithm>
#include <array>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace qp {
namespace {

struct CloseKernel {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};

struct CloseService {
    void operator()(SC_HANDLE handle) const { CloseServiceHandle(handle); }
};

using KernelHandle = std::unique_ptr<void, CloseKernel>;
using ServiceHandle = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, CloseService>;
using ServicesByPid = std::unordered_map<DWORD, std::wstring>;

bool get_services(ServicesByPid& services) {
    ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE));
    if (!manager)
        return false;
    constexpr DWORD max_buffer = 256 * 1024;
    std::vector<BYTE> buffer(32 * 1024);
    DWORD resume = 0;
    for (;;) {
        DWORD needed = 0;
        DWORD returned = 0;
        const DWORD previous = resume;
        const BOOL complete = EnumServicesStatusExW(
            manager.get(), SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, buffer.data(),
            static_cast<DWORD>(buffer.size()), &needed, &returned, &resume, nullptr);
        if (!complete && GetLastError() != ERROR_MORE_DATA)
            return false;
        const auto* entries = reinterpret_cast<const ENUM_SERVICE_STATUS_PROCESSW*>(buffer.data());
        for (DWORD i = 0; i < returned; ++i) {
            const auto pid = entries[i].ServiceStatusProcess.dwProcessId;
            if (pid == 0)
                continue;
            auto& names = services[pid];
            if (!names.empty())
                names += L", ";
            names += entries[i].lpServiceName;
        }
        if (complete)
            return true;
        const DWORD next_size = std::min(max_buffer, needed);
        if (next_size > buffer.size())
            buffer.resize(next_size);
        else if (previous == resume)
            return false;
    }
}

struct WindowScan {
    std::unordered_set<DWORD> pids;
    bool failed = false;
};

bool is_app_window(HWND window) {
    if (!IsWindowVisible(window))
        return false;
    const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!(style & WS_EX_APPWINDOW) && ((style & WS_EX_TOOLWINDOW) || GetWindow(window, GW_OWNER)))
        return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
        return false;
    std::array<wchar_t, 64> class_name{};
    GetClassNameW(window, class_name.data(), static_cast<int>(class_name.size()));
    const std::wstring_view name(class_name.data());
    if (name == L"Shell_TrayWnd" || name == L"Shell_SecondaryTrayWnd" ||
        name == L"Progman" || name == L"WorkerW")
        return false;
    return true;
}

BOOL CALLBACK collect_windows(HWND window, LPARAM parameter) {
    auto& scan = *reinterpret_cast<WindowScan*>(parameter);
    if (!is_app_window(window))
        return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid) {
        try {
            scan.pids.insert(pid);
        } catch (...) {
            scan.failed = true;
            return FALSE;
        }
    }
    return TRUE;
}

struct WindowAction {
    DWORD pid;
    ProcessAction action;
    DWORD error = ERROR_NOT_FOUND;
};

BOOL CALLBACK act_on_window(HWND window, LPARAM parameter) {
    auto& target = *reinterpret_cast<WindowAction*>(parameter);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != target.pid || !is_app_window(window))
        return TRUE;
    if (target.action == ProcessAction::ShowWindow) {
        if (IsIconic(window))
            ShowWindowAsync(window, SW_RESTORE);
        target.error = SetForegroundWindow(window) ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
        return FALSE;
    }
    if (PostMessageW(window, WM_CLOSE, 0, 0))
        target.error = ERROR_SUCCESS;
    else if (target.error != ERROR_SUCCESS)
        target.error = GetLastError();
    return TRUE;
}

bool is_windows_component(HANDLE process, std::wstring_view root) {
    if (root.empty())
        return false;
    std::array<wchar_t, 1024> image{};
    DWORD length = static_cast<DWORD>(image.size());
    if (!QueryFullProcessImageNameW(process, 0, image.data(), &length))
        return false;
    std::wstring_view path(image.data(), length);
    if (path.starts_with(L"\\\\?\\"))
        path.remove_prefix(4);
    if (path.size() <= root.size() ||
        CompareStringOrdinal(path.data(), static_cast<int>(root.size()), root.data(),
                             static_cast<int>(root.size()), TRUE) != CSTR_EQUAL ||
        path[root.size()] != L'\\')
        return false;
    path.remove_prefix(root.size() + 1);
    const auto directory = path.substr(0, path.find(L'\\'));
    for (const auto* part : {L"System32", L"SysWOW64", L"SystemApps", L"WinSxS"}) {
        if (CompareStringOrdinal(directory.data(), static_cast<int>(directory.size()), part, -1, TRUE) == CSTR_EQUAL)
            return true;
    }
    return false;
}

void read_process_sample(Process& process, FILETIME snapshot_start, bool metrics, std::wstring_view windows_root) {
    const bool check_origin = process.group == Group::User && !process.has_window;
    if (!process.pid || (!metrics && !check_origin))
        return;
    const KernelHandle handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process.pid));
    if (!handle)
        return;
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(handle.get(), &created, &exited, &kernel, &user) ||
        CompareFileTime(&created, &snapshot_start) > 0)
        return;
    if (check_origin && is_windows_component(handle.get(), windows_root))
        process.group = Group::System;
    if (!metrics)
        return;
    process.created = filetime_ticks(created);
    process.cpu_ticks = filetime_ticks(kernel) + filetime_ticks(user);
    PROCESS_MEMORY_COUNTERS memory{};
    memory.cb = sizeof(memory);
    if (K32GetProcessMemoryInfo(handle.get(), &memory, memory.cb))
        process.usage.memory = memory.WorkingSetSize;
}

} // namespace

std::uint64_t filetime_ticks(FILETIME value) {
    return (static_cast<std::uint64_t>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
}

Snapshot take_snapshot(bool metrics) {
    Snapshot snapshot;
    GetSystemTimePreciseAsFileTime(&snapshot.started);
    const HANDLE raw = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (raw == INVALID_HANDLE_VALUE) {
        snapshot.error = GetLastError();
        return snapshot;
    }
    const KernelHandle handle(raw);
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(handle.get(), &entry)) {
        snapshot.error = GetLastError();
        return snapshot;
    }

    WindowScan windows;
    snapshot.windows_available = EnumWindows(collect_windows, reinterpret_cast<LPARAM>(&windows)) &&
        !windows.failed;
    ServicesByPid services;
    snapshot.services_available = get_services(services);
    std::array<wchar_t, 1024> system_directory{};
    const auto root_size = GetWindowsDirectoryW(system_directory.data(), static_cast<UINT>(system_directory.size()));
    const std::wstring_view windows_root(system_directory.data(),
        root_size < system_directory.size() ? root_size : 0);
    if (metrics) {
        QueryUnbiasedInterruptTime(&snapshot.sample_time);
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        if (GlobalMemoryStatusEx(&memory) && memory.ullAvailPhys <= memory.ullTotalPhys) {
            snapshot.ram_total = memory.ullTotalPhys;
            snapshot.ram_used = memory.ullTotalPhys - memory.ullAvailPhys;
        }
    }

    do {
        auto name = std::wstring(entry.szExeFile);
        auto lower = fold(name);
        const auto service = services.find(entry.th32ProcessID);
        DWORD session = 0;
        const bool session_zero = ProcessIdToSessionId(entry.th32ProcessID, &session) && session == 0;
        const auto group = classify(lower, service != services.end(), session_zero);
        snapshot.processes.push_back({
            std::move(name), std::move(lower), entry.th32ProcessID, entry.th32ParentProcessID,
            entry.cntThreads, windows.pids.contains(entry.th32ProcessID), group,
            service == services.end() ? std::wstring{} : std::move(service->second)
        });
        read_process_sample(snapshot.processes.back(), snapshot.started, metrics, windows_root);
    } while (Process32NextW(handle.get(), &entry));
    const auto result = GetLastError();
    if (result != ERROR_NO_MORE_FILES) {
        snapshot.error = result;
        return snapshot;
    }
    GetLocalTime(&snapshot.finished);
    return snapshot;
}

ImagePath read_image_path(const Process& process, FILETIME snapshot_start) {
    if (process.pid == 0)
        return {L"Windows idle process", false};
    const KernelHandle handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process.pid));
    if (!handle) {
        if (GetLastError() == ERROR_ACCESS_DENIED)
            return {L"Path unavailable with current Windows permissions", false};
        return {L"Process ended or Windows did not provide its path", false};
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(handle.get(), &created, &exited, &kernel, &user))
        return {L"Windows did not provide the process creation time", false};
    if (CompareFileTime(&created, &snapshot_start) > 0 ||
        (process.created && process.created != filetime_ticks(created)))
        return {L"Process changed. Refresh and select it again.", false};
    std::wstring path(1024, L'\0');
    DWORD length = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(handle.get(), 0, path.data(), &length)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            return {L"Windows did not provide an executable path", false};
        path.resize(32768);
        length = static_cast<DWORD>(path.size());
        if (!QueryFullProcessImageNameW(handle.get(), 0, path.data(), &length))
            return {L"Windows did not provide an executable path", false};
    }
    path.resize(length);
    return {std::move(path), true, created};
}

bool manageable(const Process& process) {
    return process.pid > 4 && process.pid != GetCurrentProcessId();
}

DWORD act_on_process(const Process& process, FILETIME created, ProcessAction action) {
    if (action != ProcessAction::ShowWindow && !manageable(process))
        return ERROR_ACCESS_DENIED;
    const bool power = action == ProcessAction::EcoMode || action == ProcessAction::DefaultPower;
    const DWORD access = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE |
        (action == ProcessAction::EndProcess ? PROCESS_TERMINATE : 0) |
        (power ? PROCESS_SET_INFORMATION : 0);
    const KernelHandle handle(OpenProcess(access, FALSE, process.pid));
    if (!handle)
        return GetLastError();
    FILETIME actual{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(handle.get(), &actual, &exited, &kernel, &user))
        return GetLastError();
    if (CompareFileTime(&actual, &created) != 0 || WaitForSingleObject(handle.get(), 0) != WAIT_TIMEOUT)
        return ERROR_NOT_FOUND;
    if (action != ProcessAction::ShowWindow) {
        BOOL critical = TRUE;
        if (!IsProcessCritical(handle.get(), &critical) || critical)
            return ERROR_ACCESS_DENIED;
    }
    if (action == ProcessAction::EndProcess)
        return TerminateProcess(handle.get(), 1) ? ERROR_SUCCESS : GetLastError();
    if (power) {
        PROCESS_POWER_THROTTLING_STATE state{};
        state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        if (!GetProcessInformation(handle.get(), ProcessPowerThrottling, &state, sizeof(state)))
            return GetLastError();
        const auto speed = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        if (action == ProcessAction::EcoMode) {
            state.ControlMask |= speed;
            state.StateMask |= speed;
        } else {
            state.ControlMask &= ~speed;
            state.StateMask &= ~speed;
        }
        return SetProcessInformation(handle.get(), ProcessPowerThrottling, &state, sizeof(state)) ?
            ERROR_SUCCESS : GetLastError();
    }
    WindowAction target{process.pid, action};
    EnumWindows(act_on_window, reinterpret_cast<LPARAM>(&target));
    return target.error;
}

bool is_elevated() {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw))
        return false;
    const KernelHandle token(raw);
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    return GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof(elevation), &size) &&
        elevation.TokenIsElevated;
}

} // namespace qp
