#include "details_worker.hpp"
#include "win_diagnostics.hpp"

#include <algorithm>
#include <array>
#include <cwchar>
#include <memory>

namespace qp {
namespace {

struct CloseHandleOnce {
    void operator()(HANDLE value) const { CloseHandle(value); }
};

using Handle = std::unique_ptr<void, CloseHandleOnce>;
constexpr wchar_t failed[] = L"Process details are unavailable. Try refreshing the list first.";

unsigned long long filetime_value(FILETIME time) {
    return (static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

FILETIME as_filetime(unsigned long long value) {
    return {static_cast<DWORD>(value), static_cast<DWORD>(value >> 32)};
}

struct HandleList {
    std::vector<BYTE> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST value = nullptr;
    HANDLE inherited = nullptr;

    bool set(HANDLE file) {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size)
            return false;
        storage.resize(size);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &size))
            return false;
        value = list;
        inherited = file;
        return UpdateProcThreadAttribute(value, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                         &inherited, sizeof(inherited), nullptr, nullptr) != FALSE;
    }

    ~HandleList() { if (value) DeleteProcThreadAttributeList(value); }
};

} // namespace

bool run_detail_mode(const wchar_t* arguments, int& status) {
    if (!std::wstring_view(arguments).starts_with(L"--inspect "))
        return false;
    status = 1;
    unsigned kind = 0, selected = 0;
    unsigned long pid = 0;
    unsigned long long started = 0, identity = 0;
    wchar_t extra = 0;
    if (std::swscanf(arguments, L"--inspect %u %lu %llu %llu %u %lc", &kind, &pid, &started, &identity, &selected, &extra) != 5 ||
        kind > static_cast<unsigned>(Report::Startup) || selected > static_cast<unsigned>(Language::Arabic))
        return true;
    const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!output || output == INVALID_HANDLE_VALUE || GetFileType(output) != FILE_TYPE_PIPE)
        return true;
    set_language(static_cast<Language>(selected));
    try {
        std::wstring report;
        const auto request = static_cast<Report>(kind);
        if (request == Report::Startup) {
            report = startup_report();
        } else if (started) {
            const auto snapshot = take_snapshot();
            const auto target = std::find_if(snapshot.processes.begin(), snapshot.processes.end(),
                                             [pid](const auto& entry) { return entry.pid == pid; });
            if (target != snapshot.processes.end()) {
                const auto time = as_filetime(started);
                const auto path = read_image_path(*target, time);
                if (!identity || (path.available && filetime_value(path.created) == identity)) {
                    if (request == Report::Publisher)
                        report = publisher_report(path.available ? path.text : L"");
                    else
                        report = inspect_process(*target, time);
                }
            }
        }
        if (report.empty())
            report = tr(failed);
        const auto total = static_cast<DWORD>(report.size() * sizeof(wchar_t));
        DWORD written = 0;
        if (WriteFile(output, report.data(), total, &written, nullptr) && written == total)
            status = 0;
    } catch (...) {
        status = 1;
    }
    return true;
}

std::wstring request_report(Report kind, DWORD pid, FILETIME snapshot_start,
                            FILETIME identity, const std::atomic_bool& canceled, Language selected) {
    if (canceled)
        return {};
    std::wstring executable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!length || length == executable.size())
        return tr(failed);
    executable.resize(length);
    auto arguments = L"\"" + executable + L"\" --inspect " + std::to_wstring(static_cast<unsigned>(kind)) +
        L" " + std::to_wstring(pid) + L" " +
        std::to_wstring(filetime_value(snapshot_start)) + L" " + std::to_wstring(filetime_value(identity)) +
        L" " + std::to_wstring(static_cast<unsigned>(selected));
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &security, 0))
        return tr(failed);
    const Handle reader(read);
    Handle writer(write);
    if (!SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0))
        return tr(failed);
    HandleList handles;
    if (!handles.set(write))
        return tr(failed);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdOutput = write;
    startup.StartupInfo.hStdError = write;
    startup.lpAttributeList = handles.value;
    PROCESS_INFORMATION process_info{};
    if (!CreateProcessW(executable.c_str(), arguments.data(), nullptr, nullptr, TRUE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr,
                        &startup.StartupInfo, &process_info))
        return tr(failed);
    const Handle child(process_info.hProcess);
    CloseHandle(process_info.hThread);
    writer.reset();
    const auto deadline = GetTickCount64() + 7000;
    std::array<wchar_t, 4096> buffer{};
    std::wstring report;
    bool complete = false;
    while (!canceled && GetTickCount64() < deadline && report.size() < 262144) {
        DWORD waiting = 0;
        if (!PeekNamedPipe(read, nullptr, 0, nullptr, &waiting, nullptr)) {
            complete = GetLastError() == ERROR_BROKEN_PIPE;
            break;
        }
        if (waiting == 0) {
            WaitForSingleObject(child.get(), 25);
            continue;
        }
        DWORD received = 0;
        if (!ReadFile(read, buffer.data(), std::min<DWORD>(waiting, sizeof(buffer)), &received, nullptr) ||
            received % sizeof(wchar_t) != 0)
            break;
        report.append(buffer.data(), received / sizeof(wchar_t));
    }
    if (WaitForSingleObject(child.get(), 40) == WAIT_TIMEOUT)
        TerminateProcess(child.get(), 1);
    if (!complete || report.empty())
        return canceled ? L"" : tr(failed);
    return report;
}

} // namespace qp
