#include "../src/win_processes.hpp"
#include "../src/win_shell.hpp"
#include "../src/win_diagnostics.hpp"

#include <algorithm>
#include <array>
#include <iostream>

namespace {

bool test_window_action(std::wstring fixture_path) {
    fixture_path.resize(fixture_path.find_last_of(L'\\') + 1);
    fixture_path += L"LaunchFixture.exe";
    if (FindWindowW(L"QuietProcesses.LaunchFixture", nullptr) ||
        !qp::open_in_shell(nullptr, fixture_path, false))
        return false;
    HWND fixture = nullptr;
    for (int attempt = 0; attempt < 120 && !fixture; ++attempt) {
        Sleep(25);
        fixture = FindWindowW(L"QuietProcesses.LaunchFixture", nullptr);
    }
    if (!fixture)
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fixture, &pid);
    const auto snapshot = qp::take_snapshot(true);
    const auto process = std::find_if(snapshot.processes.begin(), snapshot.processes.end(),
                                    [pid](const auto& entry) { return entry.pid == pid; });
    bool passed = process != snapshot.processes.end() && process->has_window;
    if (passed) {
        const auto image = qp::read_image_path(*process, snapshot.started);
        passed = image.available && qp::fold(image.text) == qp::fold(fixture_path) &&
            qp::act_on_process(*process, image.created, qp::ProcessAction::CloseWindow) == ERROR_SUCCESS;
    }
    if (!passed)
        PostMessageW(fixture, WM_CLOSE, 0, 0);
    for (int attempt = 0; attempt < 120 && IsWindow(fixture); ++attempt)
        Sleep(25);
    const bool closed = !IsWindow(fixture);
    std::cout << "Shell launch and graceful window close " << (passed && closed ? "passed" : "FAILED") << ".\n";
    return passed && closed;
}

bool run_tests() {
    const auto pid = GetCurrentProcessId();
    std::array<wchar_t, MAX_PATH> path{};
    if (!GetModuleFileNameW(nullptr, path.data(), MAX_PATH))
        return false;
    std::wstring command = L"\"" + std::wstring(path.data()) + L"\" --child";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(path.data(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &startup, &child))
        return false;
    CloseHandle(child.hThread);

    const HWND visible = CreateWindowExW(WS_EX_APPWINDOW, L"STATIC", L"Quiet Processes test window",
        WS_OVERLAPPEDWINDOW, 20, 20, 240, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (visible)
        ShowWindow(visible, SW_SHOWNOACTIVATE);

    const auto snapshot = qp::take_snapshot(true);
    const auto by_pid = [&](DWORD expected) {
        return std::find_if(snapshot.processes.begin(), snapshot.processes.end(),
                            [=](const auto& process) { return process.pid == expected; });
    };
    const auto own = by_pid(pid);
    const auto background = by_pid(child.dwProcessId);
    const auto idle = by_pid(0);
    bool passed = !snapshot.error && snapshot.windows_available && visible &&
                  own != snapshot.processes.end() && own->has_window &&
                  background != snapshot.processes.end() && !background->has_window &&
                  background->parent_pid == pid;
    if (own != snapshot.processes.end()) {
        const auto image = qp::read_image_path(*own, snapshot.started);
        passed = passed && image.available && qp::fold(image.text) == qp::fold(path.data()) &&
                 !qp::read_image_path(*own, FILETIME{}).available;
        passed = passed && own->created && own->usage.memory.value_or(0) > 0 && snapshot.sample_time > 0 &&
            snapshot.ram_total > 0 && snapshot.ram_used <= snapshot.ram_total;
        passed = passed && !qp::manageable(*own);
        const auto report = qp::inspect_process(*own, snapshot.started);
        const bool details = report.find(L"Architecture") != report.npos &&
            report.find(L"Working set") != report.npos;
        const bool command = report.find(L"COMMAND LINE\r\nUnavailable") == report.npos &&
            report.find(L"COMMAND LINE") != report.npos;
        passed = passed && details && command;
        std::cout << "Detailed process properties " << (details ? "passed" : "FAILED")
                  << ", command line " << (command ? "passed" : "FAILED") << ".\n";
    }
    if (idle != snapshot.processes.end())
        passed = passed && !qp::read_image_path(*idle, snapshot.started).available;
    if (visible)
        DestroyWindow(visible);
    if (background != snapshot.processes.end()) {
        const auto image = qp::read_image_path(*background, snapshot.started);
        PROCESS_POWER_THROTTLING_STATE throttle{};
        throttle.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        const auto speed = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
        const auto enabled = qp::act_on_process(*background, image.created, qp::ProcessAction::EcoMode);
        const bool observed = GetProcessInformation(child.hProcess, ProcessPowerThrottling,
            &throttle, sizeof(throttle)) && (throttle.StateMask & speed) != 0;
        const auto reset = qp::act_on_process(*background, image.created, qp::ProcessAction::DefaultPower);
        const bool cleared = GetProcessInformation(child.hProcess, ProcessPowerThrottling,
            &throttle, sizeof(throttle)) && (throttle.ControlMask & speed) == 0;
        passed = passed && enabled == ERROR_SUCCESS && observed && reset == ERROR_SUCCESS && cleared;
        std::cout << "EcoQoS round trip " <<
            (enabled == ERROR_SUCCESS && observed && reset == ERROR_SUCCESS && cleared ? "passed" : "FAILED")
            << " (Windows results " << enabled << ", " << reset << ").\n";
        const bool stale_rejected = qp::act_on_process(*background, FILETIME{}, qp::ProcessAction::EndProcess) ==
            ERROR_NOT_FOUND && WaitForSingleObject(child.hProcess, 0) == WAIT_TIMEOUT;
        const bool own_fixture_ended = image.available &&
            qp::act_on_process(*background, image.created, qp::ProcessAction::EndProcess) == ERROR_SUCCESS;
        passed = passed && stale_rejected && own_fixture_ended;
        std::cout << "Process identity and fixture termination "
                  << (stale_rejected && own_fixture_ended ? "passed" : "FAILED") << ".\n";
    }
    const auto wait = WaitForSingleObject(child.hProcess, 1500);
    if (wait != WAIT_OBJECT_0)
        TerminateProcess(child.hProcess, 1);
    CloseHandle(child.hProcess);
    passed = passed && wait == WAIT_OBJECT_0;
    const auto link = qp::process_search_url(L"sample & test.exe");
    passed = passed && link == L"https://www.google.com/search?q=sample%20%26%20test.exe+Windows+process";
    passed = test_window_action(path.data()) && passed;
    const auto unsigned_result = qp::publisher_report(path.data());
    std::array<wchar_t, MAX_PATH> system{};
    const auto system_length = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
    const auto trusted_result = system_length && system_length < system.size() ?
        qp::publisher_report(std::wstring(system.data()) + L"\\kernel32.dll") : L"";
    const bool signatures = unsigned_result.find(L"no embedded signature") != unsigned_result.npos &&
        trusted_result.find(L"Windows verified") != trusted_result.npos;
    const auto startup_entries = qp::startup_report();
    passed = passed && signatures &&
        startup_entries.find(L"Startup folders and Run registry entries") != startup_entries.npos;
    std::cout << "Offline signature verification " << (signatures ? "passed" : "FAILED") << ".\n";

    DWORD handle_count_before = 0, handle_count_after = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handle_count_before);
    const auto began = GetTickCount64();
    for (int i = 0; i < 50; ++i) {
        if (qp::take_snapshot().error)
            passed = false;
    }
    const auto elapsed = GetTickCount64() - began;
    GetProcessHandleCount(GetCurrentProcess(), &handle_count_after);
    passed = passed && handle_count_after <= handle_count_before + 2;
    std::cout << "Processes: " << snapshot.processes.size()
              << ", service metadata: " << (snapshot.services_available ? "available" : "limited")
              << ", administrator: " << (qp::is_elevated() ? "yes" : "no")
              << ", 50 snapshots: " << elapsed << " ms"
              << ", handles: " << handle_count_before << " -> " << handle_count_after << '\n';
    std::cout << "Windows process tests " << (passed ? "passed" : "FAILED") << ".\n";
    return passed;
}

} // namespace

int wmain(int argc, wchar_t**) {
    if (argc > 1) {
        Sleep(30000);
        return 0;
    }
    return run_tests() ? 0 : 1;
}
