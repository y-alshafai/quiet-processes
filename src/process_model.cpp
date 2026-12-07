#include "process_model.hpp"

#include <algorithm>
#include <compare>
#include <cwctype>
#include <cwchar>
#include <initializer_list>
#include <unordered_map>

namespace qp {

std::wstring memory_text(std::optional<std::uint64_t> value) {
    if (!value)
        return L"\u2014";
    constexpr double mib = 1024.0 * 1024;
    constexpr double gib = mib * 1024;
    wchar_t buffer[32]{};
    if (*value >= gib)
        std::swprintf(buffer, 32, L"%.2f GiB", *value / gib);
    else if (*value >= mib)
        std::swprintf(buffer, 32, L"%.0f MiB", *value / mib);
    else
        std::swprintf(buffer, 32, L"%.0f KiB", *value / 1024.0);
    return buffer;
}

namespace {

template<class Value>
bool metric_less(std::optional<Value> first, std::optional<Value> second, bool ascending) {
    if (first.has_value() != second.has_value())
        return first.has_value();
    return first && (ascending ? *first < *second : *first > *second);
}

bool one_of(std::wstring_view name, std::initializer_list<std::wstring_view> names) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

std::strong_ordering compare(const Process& left, const Process& right, Column column) {
    switch (column) {
    case Column::Pid: return left.pid <=> right.pid;
    case Column::Executable: return left.search_name <=> right.search_name;
    case Column::Scope: return left.has_window <=> right.has_window;
    case Column::Threads: return left.threads <=> right.threads;
    case Column::Name: {
        const auto a = family_label(left);
        const auto b = family_label(right);
        return std::lexicographical_compare_three_way(a.begin(), a.end(), b.begin(), b.end(),
            [](wchar_t x, wchar_t y) { return std::towlower(x) <=> std::towlower(y); });
    }
    case Column::Cpu:
    case Column::Memory: return std::strong_ordering::equal;
    }
    return std::strong_ordering::equal;
}

} // namespace

std::wstring fold(std::wstring_view text) {
    std::wstring folded(text);
    for (wchar_t& character : folded)
        character = static_cast<wchar_t>(std::towlower(character));
    return folded;
}

Group classify(std::wstring_view name, bool has_services, bool session_zero) {
    if (name.ends_with(L".exe"))
        name.remove_suffix(4);
    if (session_zero || has_services ||
        one_of(name, {L"[system process]", L"system idle process", L"system", L"registry",
                      L"memory compression", L"secure system", L"smss", L"csrss", L"wininit",
                      L"winlogon", L"lsass", L"lsaiso", L"services", L"svchost", L"spoolsv",
                      L"dwm", L"explorer", L"sihost", L"taskhostw", L"runtimebroker", L"searchhost",
                      L"searchindexer", L"applicationframehost", L"shellhost", L"shellexperiencehost",
                      L"startmenuexperiencehost", L"ctfmon", L"dllhost", L"conhost", L"fontdrvhost",
                      L"audiodg", L"wudfhost", L"werfault", L"wmiprvse", L"lockapp", L"textinputhost",
                      L"backgroundtaskhost", L"systemsettings", L"msmpeng", L"securityhealthservice",
                      L"securityhealthsystray", L"trustedinstaller", L"tiworker", L"aggregatorhost", L"aihost",
                      L"aixhost", L"appactions", L"autocathost", L"appvshnotify", L"usoclient",
                      L"mousocoreworker", L"ngciso", L"smartscreen", L"nissrv"}))
        return Group::System;
    return Group::User;
}

std::wstring_view family_key(const Process& process) {
    const auto& name = process.search_name;
    if (one_of(name, {L"chrome.exe", L"chrome_proxy.exe"}))
        return L"chrome.exe";
    if (one_of(name, {L"msedge.exe", L"msedge_proxy.exe"}))
        return L"msedge.exe";
    if (one_of(name, {L"steam.exe", L"steamwebhelper.exe"}))
        return L"steam.exe";
    if (one_of(name, {L"epicgameslauncher.exe", L"epicwebhelper.exe"}))
        return L"epicgameslauncher.exe";
    return name;
}

std::wstring_view family_label(const Process& process) {
    const auto key = family_key(process);
    if (key == L"chrome.exe") return L"Google Chrome";
    if (key == L"msedge.exe") return L"Microsoft Edge";
    if (key == L"firefox.exe") return L"Firefox";
    if (key == L"brave.exe") return L"Brave";
    if (key == L"steam.exe") return L"Steam";
    if (key == L"epicgameslauncher.exe") return L"Epic Games Launcher";
    if (key == L"msedgewebview2.exe") return L"Edge WebView2";
    if (key == L"explorer.exe") return L"File Explorer";
    if (key == L"quietprocesses.exe") return L"Quiet Processes";
    if (key == L"quietswitch.exe") return L"Quiet Switch";
    if (key == L"python.exe" || key == L"pythonw.exe") return L"Python";
    if (key == L"code.exe") return L"Visual Studio Code";
    if (key == L"codex.exe") return L"Codex";
    if (key == L"windowsterminal.exe") return L"Windows Terminal";
    if (key == L"powershell.exe") return L"Windows PowerShell";
    if (key == L"pwsh.exe") return L"PowerShell";
    if (key == L"svchost.exe") return L"Service Host";
    if (key == L"msmpeng.exe") return L"Microsoft Defender";
    if (key == L"dwm.exe") return L"Desktop Window Manager";
    if (key == L"winword.exe") return L"Microsoft Word";
    if (key == L"excel.exe") return L"Microsoft Excel";
    if (key == L"powerpnt.exe") return L"Microsoft PowerPoint";
    if (key == L"outlook.exe" || key == L"olk.exe") return L"Microsoft Outlook";
    if (key == L"onedrive.exe") return L"Microsoft OneDrive";
    if (key == L"vlc.exe") return L"VLC media player";
    if (key == L"notepad.exe") return L"Notepad";
    if (key == L"taskmgr.exe") return L"Task Manager";
    if (key.ends_with(L".exe") && process.name.size() > 4)
        return std::wstring_view(process.name).substr(0, process.name.size() - 4);
    return process.name;
}

void measure_cpu(std::vector<Process>& current, const std::vector<Process>& previous,
                 std::uint64_t interval, unsigned processors) {
    if (!interval || !processors || previous.empty())
        return;
    std::unordered_map<std::uint32_t, const Process*> by_pid;
    by_pid.reserve(previous.size());
    for (const auto& entry : previous)
        if (entry.created)
            by_pid.emplace(entry.pid, &entry);
    const double capacity = static_cast<double>(interval) * processors;
    for (auto& entry : current) {
        const auto old = by_pid.find(entry.pid);
        if (old == by_pid.end() || old->second->created != entry.created ||
            old->second->cpu_ticks > entry.cpu_ticks)
            continue;
        const auto delta = entry.cpu_ticks - old->second->cpu_ticks;
        entry.usage.cpu = std::min(static_cast<double>(delta) * 100 / capacity, 100.0);
    }
}

View make_view(const std::vector<Process>& processes, Scope scope, int category,
               std::wstring_view query, Column sort, bool ascending) {
    View view;
    view.sort = sort;
    view.ascending = ascending;
    const auto first = query.find_first_not_of(L" \t\r\n");
    const auto last = query.find_last_not_of(L" \t\r\n");
    const auto needle = first == query.npos ? std::wstring{} : fold(query.substr(first, last - first + 1));
    const bool could_be_pid = !needle.empty() && needle.find_first_not_of(L"0123456789") == needle.npos;
    view.rows.reserve(processes.size());
    for (std::size_t index = 0; index < processes.size(); ++index) {
        const auto& process = processes[index];
        if ((scope == Scope::Background && process.has_window) ||
            (scope == Scope::Windowed && !process.has_window))
            continue;
        const auto group = static_cast<std::size_t>(process.group);
        ++view.scope_count;
        ++view.group_counts[group];
        if (category >= 0 && static_cast<std::size_t>(category) != group)
            continue;
        if (needle.empty() || (could_be_pid ? std::to_wstring(process.pid) == needle :
            (process.search_name.find(needle) != std::wstring::npos ||
             (family_label(process) != process.name && fold(family_label(process)).find(needle) != needle.npos))))
            view.rows.push_back(index);
    }
    std::sort(view.rows.begin(), view.rows.end(), [&](std::size_t a, std::size_t b) {
        const auto& left = processes[a];
        const auto& right = processes[b];
        if (sort == Column::Cpu && left.usage.cpu != right.usage.cpu)
            return metric_less(left.usage.cpu, right.usage.cpu, ascending);
        if (sort == Column::Memory && left.usage.memory != right.usage.memory)
            return metric_less(left.usage.memory, right.usage.memory, ascending);
        auto order = compare(left, right, sort);
        if (order != 0)
            return ascending ? order < 0 : order > 0;
        if (left.search_name != right.search_name)
            return left.search_name < right.search_name;
        return left.pid < right.pid;
    });
    return view;
}

Tree make_tree(const std::vector<Process>& processes, const View& view,
               const Expansion& exceptions, bool expand_all) {
    constexpr auto missing = std::size_t(-1);
    struct Node {
        std::size_t data, family, parent = missing;
        std::vector<std::size_t> children;
        bool seen = false;
    };
    struct Family {
        std::wstring_view key;
        std::vector<std::size_t> members;
        std::vector<std::size_t> roots;
        Usage total{};
        bool partial_cpu = false;
        bool partial_memory = false;
    };
    std::vector<Node> nodes;
    std::vector<Family> families;
    std::unordered_map<std::wstring_view, std::size_t> family_indexes;
    std::unordered_map<std::uint32_t, std::size_t> pid_indexes;
    nodes.reserve(view.rows.size());
    for (const auto index : view.rows) {
        const auto& process = processes[index];
        const auto key = family_key(process);
        const auto [family, inserted] = family_indexes.try_emplace(key, families.size());
        if (inserted)
            families.push_back({key, {}, {}});
        auto& group = families[family->second];
        group.members.push_back(nodes.size());
        if (process.usage.cpu)
            group.total.cpu = std::min(100.0, group.total.cpu.value_or(0) + *process.usage.cpu);
        else
            group.partial_cpu = true;
        if (process.usage.memory)
            group.total.memory = group.total.memory.value_or(0) + *process.usage.memory;
        else
            group.partial_memory = true;
        pid_indexes.emplace(process.pid, nodes.size());
        nodes.push_back({index, family->second, missing, {}, false});
    }
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        auto& node = nodes[i];
        const auto parent_pid = processes[node.data].parent_pid;
        const auto parent = pid_indexes.find(parent_pid);
        if (parent_pid && parent != pid_indexes.end() && parent->second != i &&
            nodes[parent->second].family == node.family) {
            const auto parent_start = processes[nodes[parent->second].data].created;
            const auto child_start = processes[node.data].created;
            if (!parent_start || !child_start || parent_start <= child_start) {
                node.parent = parent->second;
                nodes[node.parent].children.push_back(i);
                continue;
            }
        }
        families[node.family].roots.push_back(i);
    }

    std::vector<std::pair<std::size_t, std::size_t>> order;
    order.reserve(families.size());
    for (const auto& family : families) {
        const auto& candidates = family.roots.empty() ? family.members : family.roots;
        const auto primary = *std::min_element(candidates.begin(), candidates.end(),
            [&](std::size_t a, std::size_t b) {
                const auto& first = processes[nodes[a].data];
                const auto& second = processes[nodes[b].data];
                if (first.has_window != second.has_window)
                    return first.has_window;
                return first.pid < second.pid;
            });
        order.emplace_back(primary, nodes[primary].family);
    }
    std::sort(order.begin(), order.end(), [&](const auto& a, const auto& b) {
        const auto& left = families[a.second].total;
        const auto& right = families[b.second].total;
        if (view.sort == Column::Cpu && left.cpu != right.cpu)
            return metric_less(left.cpu, right.cpu, view.ascending);
        if (view.sort == Column::Memory && left.memory != right.memory)
            return metric_less(left.memory, right.memory, view.ascending);
        return a.first < b.first;
    });

    Tree tree{families.size(), {}};
    tree.rows.reserve(view.rows.size());
    std::vector<std::pair<std::size_t, std::size_t>> pending;
    for (const auto& [primary, family_index] : order) {
        const auto& family = families[family_index];
        const bool open = family.members.size() > 1 &&
            (expand_all != exceptions.contains(std::wstring(family.key)));
        tree.rows.push_back({nodes[primary].data, 0, family.members.size(), open,
                             family.total, family.partial_cpu, family.partial_memory});
        if (!open)
            continue;
        nodes[primary].seen = true;
        const auto visit = [&](std::size_t index, std::size_t depth) {
            pending.emplace_back(index, depth);
            while (!pending.empty()) {
                const auto [member, level] = pending.back();
                pending.pop_back();
                auto& node = nodes[member];
                if (node.seen)
                    continue;
                node.seen = true;
                tree.rows.push_back({node.data, level, 0, false});
                for (auto child = node.children.rbegin(); child != node.children.rend(); ++child)
                    pending.emplace_back(*child, level + 1);
            }
        };
        for (const auto child : nodes[primary].children)
            visit(child, 1);
        for (const auto root : family.roots)
            visit(root, 1);
        for (const auto member : family.members)
            visit(member, 1);
    }
    return tree;
}

} // namespace qp
