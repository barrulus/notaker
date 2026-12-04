#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace notaker {
struct Task {
    std::string id, title;
    bool done{};
    std::optional<std::string> target;
    std::vector<std::string> depends_on;
    std::int64_t order{};
    std::string description{};  // Optional Markdown; JSON-quoted with escaped newlines on disk.
};

struct TaskDiagnostic {
    std::string task_id, message;
    std::size_t begin{};  // Byte offset, or zero for collection diagnostics.
};

struct TaskBlock {
    Task task;
    std::size_t begin{}, end{};  // Complete fenced block, including closing newline.
    std::string original;        // Exact expected source for safe edits.
};

struct TaskParseResult {
    std::vector<TaskBlock> blocks;  // Only syntactically valid blocks.
    std::vector<TaskDiagnostic> diagnostics;
};

struct TaskEditResult {
    std::string source, error;

    explicit operator bool() const { return error.empty(); }
};

// Top-level ```task / ~~~task blocks. Restricted YAML-like, single-line fields:
// id/title/target are plain or JSON quoted strings; done is true/false;
// depends_on is an inline list of plain or JSON quoted IDs; order is an int64.
// description is an optional string; JSON escapes encode its newlines/tabs.
// id and title are required; other fields default false/none/[]/0/empty. Unknown
// single-line fields and comments are retained. Unsupported syntax is diagnosed.
TaskParseResult parse_tasks(std::string_view source);
bool valid_task_date(std::string_view date);
// Library-wide duplicate IDs, absent dependency IDs and cycles. Dates do not
// participate in priority or dependency ordering.
std::vector<TaskDiagnostic> validate_tasks(const std::vector<Task>& tasks);
bool task_blocked(const Task& task, const std::vector<Task>& tasks);
std::vector<Task> ordered_tasks(const std::vector<Task>& tasks);
std::vector<Task> tasks_on_date(const std::vector<Task>& tasks, std::string_view date);
// Refuses stale spans, ambiguous IDs, invalid replacements or changing task ID.
// Only changed known fields are rewritten; all other bytes remain identical.
TaskEditResult update_task(std::string_view source, const TaskBlock& expected,
                           const Task& replacement);
// Throws std::invalid_argument for invalid task values.
std::string task_block(const Task& task);
// Returns start of a complete trigger immediately before caret, outside fenced
// and inline code. Empty otherwise. Source offsets/caret are UTF-8 byte offsets.
std::optional<std::size_t> task_trigger_at(std::string_view source, std::size_t caret);
}  // namespace notaker
