#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace qp {

enum class Group : std::size_t { System, User };
inline constexpr std::array<std::wstring_view, 2> group_names{L"System", L"User apps"};

enum class Scope { All, Background, Windowed };
enum class Column { Name, Executable, Pid, Scope, Threads, Cpu, Memory };

struct Usage {
    std::optional<double> cpu;
    std::optional<std::uint64_t> memory;
};

struct Process {
    std::wstring name;
    std::wstring search_name;
    std::uint32_t pid;
    std::uint32_t parent_pid;
    std::uint32_t threads;
    bool has_window;
    Group group;
    std::wstring services;
    std::uint64_t created = 0;
    std::uint64_t cpu_ticks = 0;
    Usage usage{};
};

struct View {
    std::size_t scope_count = 0;
    std::array<std::size_t, group_names.size()> group_counts{};
    std::vector<std::size_t> rows;
    Column sort = Column::Name;
    bool ascending = true;
};

struct TreeRow {
    std::size_t process;
    std::size_t depth;
    std::size_t family_size;
    bool expanded;
    Usage total{};
    bool partial_cpu = false;
    bool partial_memory = false;
};

struct Tree {
    std::size_t families = 0;
    std::vector<TreeRow> rows;
};

using Expansion = std::unordered_set<std::wstring>;

std::wstring fold(std::wstring_view text);
Group classify(std::wstring_view folded_name, bool has_services, bool session_zero = false);
std::wstring_view family_key(const Process& process);
std::wstring_view family_label(const Process& process);
std::wstring memory_text(std::optional<std::uint64_t> value);
inline bool displays_family_total(const TreeRow& row) { return row.family_size > 1 && !row.expanded; }
inline const Usage& displayed_usage(const TreeRow& row, const Process& process) {
    return displays_family_total(row) ? row.total : process.usage;
}
void measure_cpu(std::vector<Process>& current, const std::vector<Process>& previous,
                 std::uint64_t interval, unsigned processors);
View make_view(const std::vector<Process>& processes, Scope scope, int category,
               std::wstring_view query, Column sort, bool ascending);
Tree make_tree(const std::vector<Process>& processes, const View& view,
               const Expansion& exceptions, bool expand_all);

} // namespace qp
