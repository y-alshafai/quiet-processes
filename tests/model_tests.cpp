#include "../src/process_model.hpp"
#include "../src/language.hpp"

#include <cassert>
#include <iostream>

namespace {

qp::Process process(std::wstring name, unsigned pid, bool window, bool services = false,
                    unsigned threads = 2, unsigned parent = 0) {
    auto folded = qp::fold(name);
    auto type = qp::classify(folded, services);
    return {std::move(name), std::move(folded), pid, parent, threads, window, type, {}};
}

} // namespace

int main() {
    using qp::Language;
    using namespace std::literals;
    assert(qp::tr(L"Memory") == L"Memory"sv);
    qp::set_language(Language::French);
    assert(qp::tr(L"Memory") == L"Mémoire"sv);
    assert(qp::tr(L"not in the catalog") == L"not in the catalog"sv);
    assert(!qp::reads_right_to_left(L"Mémoire"));
    qp::set_language(Language::Arabic);
    assert(qp::tr(L"Memory") == L"الذاكرة"sv);
    assert(qp::reads_right_to_left(qp::tr(L"Memory")));
    assert(!qp::reads_right_to_left(L"firefox.exe"));
    const wchar_t* filter = qp::tr(L"Windows applications (*.exe)\0*.exe\0\0");
    assert(std::wstring_view(filter + std::wstring_view(filter).size() + 1) == L"*.exe"sv);
    qp::set_language(Language::English);
    using qp::Group;
    using qp::Scope;
    using qp::Column;
    const auto firefox = process(L"FiReFoX.ExE", 10, true);
    assert(firefox.group == Group::User && qp::family_label(firefox) == L"Firefox");
    const auto unknown = process(L"ToolZ.exe", 11, true);
    assert(unknown.group == Group::User && qp::family_label(unknown) == L"ToolZ");
    assert(process(L"msedge.exe", 10, false).group == Group::User);
    assert(process(L"pythonw.exe", 11, false).group == Group::User);
    assert(process(L"realtimesvc.exe", 12, false, true).group == Group::System);
    assert(process(L"svchost.exe", 12, false).group == Group::System);
    assert(process(L"System", 4, false).group == Group::System);
    assert(qp::classify(L"sessionworker.exe", false, true) == Group::System);

    std::vector processes{
        process(L"Chrome.exe", 321, true, false, 8),
        process(L"chrome.exe", 100, false, false, 12),
        process(L"python.exe", 30, true, false, 4),
        process(L"python3.14.exe", 32, false, false, 4),
        process(L"worker.exe", 403, false, true, 6)
    };
    const int user = static_cast<int>(Group::User);
    const int system = static_cast<int>(Group::System);

    auto view = qp::make_view(processes, Scope::All, -1, L"  CHROME \t", Column::Pid, true);
    assert(view.scope_count == 5 && view.group_counts[user] == 4 && view.group_counts[system] == 1);
    assert((view.rows == std::vector<std::size_t>{1, 0}));
    view = qp::make_view(processes, Scope::All, -1, L" 32 ", Column::Name, true);
    assert((view.rows == std::vector<std::size_t>{3}));
    view = qp::make_view(processes, Scope::Background, user, L"", Column::Name, true);
    assert(view.scope_count == 3 && view.group_counts[user] == 2);
    assert((view.rows == std::vector<std::size_t>{1, 3}));
    view = qp::make_view(processes, Scope::Windowed, system, L"chrome", Column::Name, true);
    assert(view.scope_count == 2 && view.rows.empty());
    view = qp::make_view(processes, Scope::Background, -1, L"", Column::Threads, false);
    assert((view.rows == std::vector<std::size_t>{1, 4, 3}));
    view = qp::make_view(processes, Scope::All, -1, L"", Column::Executable, true);
    assert((view.rows == std::vector<std::size_t>{1, 0, 2, 3, 4}));
    assert(qp::make_view({}, Scope::All, -1, L"", Column::Name, false).rows.empty());

    const std::vector lineage{
        process(L"chrome.exe", 20, true),
        process(L"Chrome.exe", 21, false, false, 4, 20),
        process(L"chrome_proxy.exe", 22, false, false, 4, 21),
        process(L"chrome.exe", 19, false),
        process(L"firefox.exe", 18, true, false, 4, 20),
        process(L"other.exe", 30, true, false, 2, 31),
        process(L"other.exe", 31, false, false, 2, 30)
    };
    view = qp::make_view(lineage, Scope::All, -1, L"", Column::Name, true);
    auto tree = qp::make_tree(lineage, view, {}, false);
    assert(tree.families == 3 && tree.rows.size() == 3);
    assert(lineage[tree.rows[1].process].pid == 20 && tree.rows[1].family_size == 4);
    tree = qp::make_tree(lineage, view, {L"chrome.exe"}, false);
    assert(tree.rows.size() == 6 && tree.rows[1].expanded);
    assert(lineage[tree.rows[2].process].pid == 21 && tree.rows[2].depth == 1);
    assert(lineage[tree.rows[3].process].pid == 22 && tree.rows[3].depth == 2);
    assert(lineage[tree.rows[4].process].pid == 19 && tree.rows[4].depth == 1);
    tree = qp::make_tree(lineage, view, {}, true);
    assert(tree.rows.size() == lineage.size());
    assert(tree.rows.back().depth > 0);
    view = qp::make_view(lineage, Scope::All, user, L"google chrome", Column::Name, true);
    tree = qp::make_tree(lineage, view, {}, true);
    assert(tree.families == 1 && tree.rows.size() == 4);
    view = qp::make_view(lineage, Scope::Background, -1, L"22", Column::Name, true);
    tree = qp::make_tree(lineage, view, {}, true);
    assert(tree.rows.size() == 1 && lineage[tree.rows[0].process].pid == 22);

    auto prior = lineage;
    for (auto& entry : prior) {
        entry.created = 100;
        entry.cpu_ticks = 10000;
    }
    auto current = prior;
    current[0].cpu_ticks += 1000;
    current[1].cpu_ticks += 2000;
    current[2].created = 200; // A reused PID has no CPU delta against its previous process.
    current[2].cpu_ticks = 50000;
    current[0].usage.memory = 1000;
    current[1].usage.memory = 2000;
    current[4].usage.memory = 1400;
    qp::measure_cpu(current, prior, 10000, 2);
    assert(current[0].usage.cpu == 5 && current[1].usage.cpu == 10 && !current[2].usage.cpu);
    assert(current[3].usage.cpu == 0);
    view = qp::make_view(current, Scope::All, -1, L"", Column::Cpu, false);
    tree = qp::make_tree(current, view, {}, false);
    assert(current[tree.rows.front().process].pid == 20 && tree.rows.front().total.cpu == 15);
    assert(tree.rows.front().partial_cpu && tree.rows.front().partial_memory);
    view = qp::make_view(current, Scope::All, -1, L"", Column::Memory, false);
    tree = qp::make_tree(current, view, {}, false);
    assert(tree.rows.front().total.memory == 3000 && tree.rows[1].total.memory == 1400);
    assert(qp::displayed_usage(tree.rows.front(), current[tree.rows.front().process]).memory == 3000);
    tree = qp::make_tree(current, view, {L"chrome.exe"}, false);
    assert(qp::displayed_usage(tree.rows.front(), current[tree.rows.front().process]).memory == 1000);
    assert(qp::memory_text(48 * 1024 * 1024) == L"48 MiB");
    assert(qp::memory_text(3ULL * 1024 * 1024 * 1024) == L"3.00 GiB");
    view = qp::make_view(current, Scope::All, -1, L"", Column::Memory, true);
    tree = qp::make_tree(current, view, {}, false);
    assert(tree.rows.front().total.memory == 1400 && !tree.rows.back().total.memory);

    processes.clear();
    for (unsigned pid = 10000; pid > 0; --pid)
        processes.push_back(process(L"worker.exe", pid, (pid % 10 == 0) != 0));
    view = qp::make_view(processes, Scope::Background, -1, L"worker", Column::Name, true);
    assert(view.rows.size() == 9000 && processes[view.rows.front()].pid == 1 &&
           processes[view.rows.back()].pid == 9999);
    tree = qp::make_tree(processes, view, {}, true);
    assert(tree.families == 1 && tree.rows.size() == 9000);
    for (unsigned index = 0; index < processes.size(); ++index) {
        processes[index].parent_pid = processes[index].pid - 1;
    }
    view = qp::make_view(processes, Scope::All, -1, L"", Column::Name, true);
    tree = qp::make_tree(processes, view, {}, true);
    assert(tree.rows.size() == 10000 && tree.rows.back().depth == 9999);
    std::cout << "Model tests passed (classification, search, sort, app families, stale parent links, 10,000 rows, translation catalog).\n";
}
