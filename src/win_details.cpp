#include "language.hpp"
#include "win_processes.hpp"

#include <psapi.h>
#include <sddl.h>
#include <wbemidl.h>
#include <winver.h>

#include <array>
#include <cwchar>
#include <memory>

namespace qp {
namespace {

struct KernelCloser {
    void operator()(HANDLE value) const { CloseHandle(value); }
};

using Handle = std::unique_ptr<void, KernelCloser>;

template<class T>
struct Com {
    T* value = nullptr;
    ~Com() { if (value) value->Release(); }
    T* operator->() const { return value; }
};

struct Bstr {
    BSTR value;
    explicit Bstr(const wchar_t* text) : value(SysAllocString(text)) {}
    ~Bstr() { SysFreeString(value); }
};

std::wstring command_line(DWORD pid) {
    Com<IWbemLocator> locator;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWbemLocator, reinterpret_cast<void**>(&locator.value))))
        return {};
    Bstr location(L"ROOT\\CIMV2");
    Com<IWbemServices> services;
    if (FAILED(locator->ConnectServer(location.value, nullptr, nullptr, nullptr,
                                      WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, &services.value)))
        return {};
    if (FAILED(CoSetProxyBlanket(services.value, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                                RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE)))
        return {};
    Bstr language(L"WQL");
    const auto query_text = L"SELECT CommandLine FROM Win32_Process WHERE ProcessId=" + std::to_wstring(pid);
    Bstr query(query_text.c_str());
    Com<IEnumWbemClassObject> matches;
    if (FAILED(services->ExecQuery(language.value, query.value,
                                  WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                  nullptr, &matches.value)))
        return {};
    Com<IWbemClassObject> entry;
    ULONG returned = 0;
    if (FAILED(matches->Next(1500, 1, &entry.value, &returned)) || returned != 1)
        return {};
    VARIANT value{};
    const HRESULT result = entry->Get(L"CommandLine", 0, &value, nullptr, nullptr);
    std::wstring line;
    if (SUCCEEDED(result) && value.vt == VT_BSTR && value.bstrVal)
        line.assign(value.bstrVal, SysStringLen(value.bstrVal));
    VariantClear(&value);
    return line;
}

std::wstring owner(HANDLE process) {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &raw))
        return {};
    const Handle token(raw);
    DWORD size = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
    if (!size)
        return {};
    std::vector<BYTE> buffer(size);
    if (!GetTokenInformation(token.get(), TokenUser, buffer.data(), size, &size))
        return {};
    const auto sid = reinterpret_cast<const TOKEN_USER*>(buffer.data())->User.Sid;
    std::array<wchar_t, 256> account{}, domain{};
    DWORD account_size = static_cast<DWORD>(account.size());
    DWORD domain_size = static_cast<DWORD>(domain.size());
    SID_NAME_USE kind{};
    if (LookupAccountSidW(nullptr, sid, account.data(), &account_size, domain.data(), &domain_size, &kind))
        return domain[0] ? std::wstring(domain.data()) + L"\\" + account.data() : account.data();
    LPWSTR sid_string = nullptr;
    if (!ConvertSidToStringSidW(sid, &sid_string))
        return {};
    std::wstring result(sid_string);
    LocalFree(sid_string);
    return result;
}

const wchar_t* machine_name(USHORT type) {
    switch (type) {
    case IMAGE_FILE_MACHINE_ARM64: return L"ARM64";
    case IMAGE_FILE_MACHINE_AMD64: return L"x64";
    case IMAGE_FILE_MACHINE_I386: return L"x86";
    case IMAGE_FILE_MACHINE_ARMNT: return L"ARM32";
    default: return qp::tr(L"Unknown");
    }
}

const wchar_t* priority_name(DWORD priority) {
    switch (priority) {
    case IDLE_PRIORITY_CLASS: return qp::tr(L"Idle");
    case BELOW_NORMAL_PRIORITY_CLASS: return qp::tr(L"Below normal");
    case NORMAL_PRIORITY_CLASS: return qp::tr(L"Normal");
    case ABOVE_NORMAL_PRIORITY_CLASS: return qp::tr(L"Above normal");
    case HIGH_PRIORITY_CLASS: return qp::tr(L"High");
    case REALTIME_PRIORITY_CLASS: return qp::tr(L"Realtime");
    default: return qp::tr(L"Unavailable");
    }
}

std::wstring local_time(FILETIME value) {
    FILETIME local{};
    SYSTEMTIME time{};
    if (!FileTimeToLocalFileTime(&value, &local) || !FileTimeToSystemTime(&local, &time))
        return {};
    wchar_t day[80]{}, clock[40]{};
    GetDateFormatEx(qp::locale_name(), DATE_SHORTDATE, &time, nullptr, day, 80, nullptr);
    GetTimeFormatEx(qp::locale_name(), 0, &time, nullptr, clock, 40);
    return std::wstring(day) + L" " + clock;
}

std::uint64_t ticks(FILETIME value) {
    return (static_cast<std::uint64_t>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
}

std::wstring mib(std::uint64_t bytes) {
    wchar_t display[64]{};
    std::swprintf(display, 64, qp::tr(L"%.1f MiB"), static_cast<double>(bytes) / (1024 * 1024));
    return display;
}

void field(std::wstring& report, std::wstring_view label, std::wstring_view value) {
    report.append(label).append(L"    ").append(value.empty() ? qp::tr(L"Unavailable") : value).append(L"\r\n");
}

void file_metadata(std::wstring& report, const std::wstring& file) {
    DWORD ignored = 0;
    const auto size = GetFileVersionInfoSizeW(file.c_str(), &ignored);
    if (!size || size > 4 * 1024 * 1024)
        return;
    std::vector<BYTE> buffer(size);
    if (!GetFileVersionInfoW(file.c_str(), 0, size, buffer.data()))
        return;
    void* values = nullptr;
    UINT length = 0;
    WORD lang = 0x0409, page = 0x04b0;
    if (VerQueryValueW(buffer.data(), L"\\VarFileInfo\\Translation", &values, &length) && length >= 4) {
        const auto* words = static_cast<const WORD*>(values);
        lang = words[0];
        page = words[1];
    }
    report += qp::tr(L"\r\nEXECUTABLE METADATA\r\n");
    const auto get = [&](const wchar_t* label, const wchar_t* key) {
        wchar_t query[100]{};
        std::swprintf(query, 100, L"\\StringFileInfo\\%04x%04x\\%ls",
                      static_cast<unsigned>(lang), static_cast<unsigned>(page), key);
        void* result = nullptr;
        UINT size_in_chars = 0;
        if (VerQueryValueW(buffer.data(), query, &result, &size_in_chars) && size_in_chars > 1)
            field(report, label, std::wstring_view(static_cast<const wchar_t*>(result), size_in_chars - 1));
    };
    get(qp::tr(L"Description"), L"FileDescription");
    get(qp::tr(L"Company"), L"CompanyName");
    get(qp::tr(L"Product"), L"ProductName");
    get(qp::tr(L"File version"), L"FileVersion");
    get(qp::tr(L"Product version"), L"ProductVersion");
    if (VerQueryValueW(buffer.data(), L"\\", &values, &length) && length >= sizeof(VS_FIXEDFILEINFO)) {
        const auto& fixed = *static_cast<const VS_FIXEDFILEINFO*>(values);
        if (fixed.dwSignature == VS_FFI_SIGNATURE) {
            const auto version = std::to_wstring(HIWORD(fixed.dwFileVersionMS)) + L"." +
                std::to_wstring(LOWORD(fixed.dwFileVersionMS)) + L"." +
                std::to_wstring(HIWORD(fixed.dwFileVersionLS)) + L"." +
                std::to_wstring(LOWORD(fixed.dwFileVersionLS));
            field(report, qp::tr(L"Binary version"), version);
        }
    }
}

} // namespace

std::wstring inspect_process(const Process& process, FILETIME snapshot_start) {
    std::wstring report;
    field(report, qp::tr(L"Executable"), process.name);
    field(report, L"PID", std::to_wstring(process.pid));
    field(report, qp::tr(L"Parent PID"), std::to_wstring(process.parent_pid));
    field(report, qp::tr(L"Group"), qp::tr(group_names[static_cast<std::size_t>(process.group)].data()));
    field(report, qp::tr(L"Scope at capture"), process.has_window ? qp::tr(L"Has an app window") : qp::tr(L"No detected app window"));
    field(report, qp::tr(L"Threads at capture"), std::to_wstring(process.threads));
    if (!process.services.empty())
        field(report, qp::tr(L"Windows services"), process.services);
    const auto image = read_image_path(process, snapshot_start);
    field(report, qp::tr(L"Image path"), image.text);

    const Handle handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, process.pid));
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!handle || !GetProcessTimes(handle.get(), &created, &exited, &kernel, &user) ||
        CompareFileTime(&created, &snapshot_start) > 0 || WaitForSingleObject(handle.get(), 0) != WAIT_TIMEOUT)
        return report + qp::tr(L"\r\nWindows could not read additional data for this process.");

    report += qp::tr(L"\r\nIDENTITY\r\n");
    field(report, qp::tr(L"Started"), local_time(created));
    DWORD session = 0;
    if (ProcessIdToSessionId(process.pid, &session))
        field(report, qp::tr(L"Session ID"), std::to_wstring(session));
    field(report, qp::tr(L"Account"), owner(handle.get()));
    USHORT architecture = 0, native = 0;
    if (IsWow64Process2(handle.get(), &architecture, &native)) {
        std::wstring name = machine_name(architecture ? architecture : native);
        if (architecture)
            name += qp::tr(L" (emulated)");
        field(report, qp::tr(L"Architecture"), name);
    }
    field(report, qp::tr(L"Priority"), priority_name(GetPriorityClass(handle.get())));
    PROCESS_POWER_THROTTLING_STATE throttle{};
    throttle.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    if (GetProcessInformation(handle.get(), ProcessPowerThrottling, &throttle, sizeof(throttle))) {
        const auto speed = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        const bool changed = (throttle.ControlMask & speed) != 0;
        const bool enabled = (throttle.StateMask & speed) != 0;
        field(report, qp::tr(L"Power preference"), !changed ? qp::tr(L"Windows-managed") :
              enabled ? qp::tr(L"Prefer efficiency (EcoQoS)") : qp::tr(L"Prefer performance"));
    }
    BOOL critical = FALSE;
    if (IsProcessCritical(handle.get(), &critical))
        field(report, qp::tr(L"Critical process"), critical ? qp::tr(L"Yes") : qp::tr(L"No"));

    report += qp::tr(L"\r\nRESOURCES\r\n");
    wchar_t cpu[40]{};
    std::swprintf(cpu, 40, qp::tr(L"%.2f seconds"), static_cast<double>(ticks(kernel) + ticks(user)) / 10000000);
    field(report, qp::tr(L"Total CPU time"), cpu);
    DWORD handles = 0;
    if (GetProcessHandleCount(handle.get(), &handles))
        field(report, qp::tr(L"Open handles"), std::to_wstring(handles));
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (K32GetProcessMemoryInfo(handle.get(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), memory.cb)) {
        field(report, qp::tr(L"Working set"), mib(memory.WorkingSetSize));
        field(report, qp::tr(L"Peak working set"), mib(memory.PeakWorkingSetSize));
        field(report, qp::tr(L"Private commit"), mib(memory.PrivateUsage));
        field(report, qp::tr(L"Page faults"), std::to_wstring(memory.PageFaultCount));
    }
    IO_COUNTERS io{};
    if (GetProcessIoCounters(handle.get(), &io)) {
        field(report, qp::tr(L"Read"), mib(io.ReadTransferCount) + L" / " + std::to_wstring(io.ReadOperationCount) + qp::tr(L" operations"));
        field(report, qp::tr(L"Written"), mib(io.WriteTransferCount) + L" / " + std::to_wstring(io.WriteOperationCount) + qp::tr(L" operations"));
    }
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::wstring command;
    if (SUCCEEDED(initialized)) {
        try {
            command = command_line(process.pid);
        } catch (...) {
            CoUninitialize();
            throw;
        }
        CoUninitialize();
    }
    if (WaitForSingleObject(handle.get(), 0) != WAIT_TIMEOUT)
        command.clear();
    report += qp::tr(L"\r\nCOMMAND LINE\r\n");
    report += command.empty() ? qp::tr(L"Unavailable\r\n") : command + L"\r\n";
    if (image.available && CompareFileTime(&image.created, &created) == 0)
        file_metadata(report, image.text);
    return report;
}

} // namespace qp
