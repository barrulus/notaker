#include <algorithm>
#include <charconv>
#include <chrono>
#include <map>
#include <nlohmann/json.hpp>
#include <notaker/markdown.hpp>
#include <notaker/tasks.hpp>
#include <set>
#include <stdexcept>

namespace notaker {
namespace {
std::string_view trim(std::string_view text) {
    const auto start = text.find_first_not_of(" \t\r\n");
    if (start == text.npos)
        return {};
    return text.substr(start, text.find_last_not_of(" \t\r\n") - start + 1);
}

bool identifier(std::string_view text) {
    const auto alnum = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    };
    return !text.empty() && text.size() <= 128 && alnum(text.front()) &&
           std::all_of(text.begin(), text.end(),
                       [&](char c) { return alnum(c) || c == '_' || c == '-' || c == '.'; });
}

bool single_line(std::string_view text) {
    return std::none_of(text.begin(), text.end(),
                        [](unsigned char c) { return c < 32 || c == 127; });
}

std::string description_error(std::string_view text) {
    if (std::any_of(text.begin(), text.end(), [](unsigned char c) {
            return (c < 32 && c != '\n' && c != '\r' && c != '\t') || c == 127;
        }))
        return "Description must not contain control characters other than tabs and newlines";
    try {
        // JSON's strict encoder validates UTF-8 without adding a runtime dependency.
        (void)nlohmann::json(text).dump();
    } catch (const nlohmann::json::exception&) {
        return "Description must contain valid UTF-8";
    }
    return {};
}

std::string scalar(std::string_view value, bool multiline = false) {
    value = trim(value);
    if (value.empty())
        throw std::invalid_argument("Empty value; use a JSON quoted string for an empty string");
    if (value.front() == '"') {
        const auto parsed = nlohmann::json::parse(value);
        if (!parsed.is_string())
            throw std::invalid_argument("Expected a string");
        auto result = parsed.get<std::string>();
        if (!multiline && !single_line(result))
            throw std::invalid_argument("Strings must be single-line");
        return result;
    }
    if (std::string_view("'|>&*!{[`%").find(value.front()) != std::string_view::npos ||
        !single_line(value))
        throw std::invalid_argument("Unsupported scalar syntax; use a JSON quoted string");
    return std::string(value);
}

std::vector<std::string> list(std::string_view value) {
    value = trim(value);
    if (value.size() < 2 || value.front() != '[' || value.back() != ']')
        throw std::invalid_argument("Expected an inline list, for example [first, second]");
    value = trim(value.substr(1, value.size() - 2));
    std::vector<std::string> result;
    while (!value.empty()) {
        bool quoted = false, escaped = false;
        std::size_t end = 0;
        for (; end < value.size(); ++end) {
            const auto c = value[end];
            if (escaped) {
                escaped = false;
                continue;
            }
            if (quoted && c == '\\') {
                escaped = true;
                continue;
            }
            if (c == '"')
                quoted = !quoted;
            if (c == ',' && !quoted)
                break;
        }
        if (quoted)
            throw std::invalid_argument("Unterminated quoted list item");
        result.push_back(scalar(value.substr(0, end)));
        if (end == value.size())
            break;
        value = trim(value.substr(end + 1));
        if (value.empty())
            throw std::invalid_argument("Trailing list comma is not supported");
    }
    return result;
}

std::string value_error(const Task& task) {
    if (!identifier(task.id))
        return "Task ID must contain 1–128 letters, digits, dots, underscores or hyphens, starting "
               "with a letter or digit";
    if (trim(task.title).empty() || !single_line(task.title))
        return "Task title must be nonempty and single-line";
    if (auto error = description_error(task.description); !error.empty())
        return error;
    if (task.target && !valid_task_date(*task.target))
        return "Target must be a valid YYYY-MM-DD calendar date";
    std::set<std::string> seen;
    for (const auto& dependency : task.depends_on) {
        if (!identifier(dependency))
            return "Invalid dependency ID: " + dependency;
        if (!seen.insert(dependency).second)
            return "Repeated dependency: " + dependency;
    }
    return {};
}

struct Field {
    std::size_t begin{}, end{};
    std::string prefix;
};

struct Parsed {
    TaskBlock block;
    std::map<std::string, Field> fields;
    std::size_t insert{};
    std::string newline, indent;
};

std::vector<Parsed> parse(std::string_view source, std::vector<TaskDiagnostic>& diagnostics) {
    std::vector<Parsed> result;
    for (const auto& fence : code_fences(source)) {
        if (fence.language != "task" || fence.nested)
            continue;
        auto opening = source.substr(fence.open_begin, fence.content_begin - fence.open_begin);
        const auto marker = opening.find_first_not_of(' ');
        if (marker == opening.npos || marker > 3 ||
            (opening[marker] != '`' && opening[marker] != '~'))
            continue;  // Quoted/list examples are not live tasks.
        auto info = opening.substr(marker);
        info.remove_prefix(info.find_first_not_of(info.front()));
        const auto first_diagnostic = diagnostics.size();
        bool valid = true;
        if (trim(info) != "task") {
            diagnostics.push_back(
                {{}, "Task fence must use the exact info string 'task'", fence.open_begin});
            valid = false;
        }
        if (!fence.closed) {
            diagnostics.push_back({{}, "Task block has no closing fence", fence.open_begin});
            valid = false;
        }
        Parsed parsed;
        parsed.block.begin = fence.open_begin;
        parsed.block.end = fence.close_end;
        parsed.block.original =
            std::string(source.substr(fence.open_begin, fence.close_end - fence.open_begin));
        parsed.newline = fence.newline;
        parsed.indent = std::string(marker, ' ');
        parsed.insert = fence.content_end;
        for (auto pos = fence.content_begin; pos < fence.content_end;) {
            auto next = source.find('\n', pos);
            next = next == source.npos ? fence.content_end : std::min(next + 1, fence.content_end);
            auto raw = source.substr(pos, next - pos);
            if (raw.ends_with('\n'))
                raw.remove_suffix(1);
            if (raw.ends_with('\r'))
                raw.remove_suffix(1);
            auto line = raw;
            std::size_t removed = 0;
            while (removed < marker && !line.empty() && line.front() == ' ') {
                line.remove_prefix(1);
                ++removed;
            }
            const auto error = [&](const std::string& message) {
                diagnostics.push_back({parsed.block.task.id, message, pos});
                valid = false;
            };
            if (!trim(line).empty() && !trim(line).starts_with('#')) {
                const auto colon = line.find(':');
                if (line.front() == ' ' || line.front() == '\t' || colon == line.npos ||
                    !identifier(line.substr(0, colon))) {
                    error("Unsupported task field syntax; use one key: value per line");
                } else {
                    const std::string key(line.substr(0, colon));
                    auto value = trim(line.substr(colon + 1));
                    const auto value_start = raw.size() - line.size() + colon + 1;
                    auto prefix = raw.substr(0, value_start);
                    while (prefix.size() < raw.size() &&
                           (raw[prefix.size()] == ' ' || raw[prefix.size()] == '\t'))
                        prefix = raw.substr(0, prefix.size() + 1);
                    if (!parsed.fields.emplace(key, Field{pos, next, std::string(prefix)}).second) {
                        error("Duplicate field: " + key);
                    } else {
                        try {
                            auto& task = parsed.block.task;
                            if (key == "id")
                                task.id = scalar(value);
                            else if (key == "title")
                                task.title = scalar(value);
                            else if (key == "description")
                                task.description = scalar(value, true);
                            else if (key == "done") {
                                if (value != "true" && value != "false")
                                    throw std::invalid_argument("done must be true or false");
                                task.done = value == "true";
                            } else if (key == "target") {
                                task.target = scalar(value);
                            } else if (key == "depends_on") {
                                task.depends_on = list(value);
                            } else if (key == "order") {
                                if (value.empty())
                                    throw std::invalid_argument(
                                        "order must be a signed 64-bit integer");
                                const auto conversion = std::from_chars(
                                    value.data(), value.data() + value.size(), task.order);
                                if (conversion.ec != std::errc{} ||
                                    conversion.ptr != value.data() + value.size())
                                    throw std::invalid_argument(
                                        "order must be a signed 64-bit integer");
                            } else if (value.starts_with('[')) {
                                (void)list(value);
                            } else {
                                (void)scalar(value);
                            }
                        } catch (const std::exception& e) {
                            error(key + ": " + e.what());
                        }
                    }
                }
            }
            pos = next;
        }
        const auto error = value_error(parsed.block.task);
        if (!error.empty()) {
            diagnostics.push_back({parsed.block.task.id, error, fence.open_begin});
            valid = false;
        }
        // A malformed field or opener may precede the ID. Associate all errors
        // with the eventual ID so an invalid duplicate cannot evade edit guards.
        for (auto i = first_diagnostic; i < diagnostics.size(); ++i)
            diagnostics[i].task_id = parsed.block.task.id;
        if (valid)
            result.push_back(std::move(parsed));
    }
    return result;
}

std::string encoded(std::string_view value) { return nlohmann::json(value).dump(); }

std::map<std::string, std::optional<std::string>> values(const Task& task) {
    return {{"id", encoded(task.id)},
            {"title", encoded(task.title)},
            {"description",
             task.description.empty() ? std::nullopt : std::optional(encoded(task.description))},
            {"done", task.done ? "true" : "false"},
            {"target", task.target ? std::optional(encoded(*task.target)) : std::nullopt},
            {"depends_on", nlohmann::json(task.depends_on).dump()},
            {"order", std::to_string(task.order)}};
}
}  // namespace

bool valid_task_date(std::string_view date) {
    if (date.size() != 10 || date[4] != '-' || date[7] != '-')
        return false;
    for (std::size_t i = 0; i < date.size(); ++i)
        if (i != 4 && i != 7 && (date[i] < '0' || date[i] > '9'))
            return false;
    const auto number = [&](std::size_t at, std::size_t length) {
        unsigned result{};
        std::from_chars(date.data() + at, date.data() + at + length, result);
        return result;
    };
    const auto year = number(0, 4);
    return year > 0 && std::chrono::year_month_day{std::chrono::year(static_cast<int>(year)),
                                                   std::chrono::month(number(5, 2)),
                                                   std::chrono::day(number(8, 2))}
                           .ok();
}

TaskParseResult parse_tasks(std::string_view source) {
    TaskParseResult result;
    std::map<std::string, std::size_t> counts;
    for (auto& parsed : parse(source, result.diagnostics)) {
        ++counts[parsed.block.task.id];
        result.blocks.push_back(std::move(parsed.block));
    }
    for (const auto& block : result.blocks)
        if (counts[block.task.id] > 1)
            result.diagnostics.push_back(
                {block.task.id, "Duplicate task ID: " + block.task.id, block.begin});
    return result;
}

std::vector<TaskDiagnostic> validate_tasks(const std::vector<Task>& tasks) {
    std::vector<TaskDiagnostic> result;
    std::map<std::string, std::vector<std::size_t>> by_id;
    for (std::size_t i = 0; i < tasks.size(); ++i) {
        by_id[tasks[i].id].push_back(i);
        const auto error = value_error(tasks[i]);
        if (!error.empty())
            result.push_back({tasks[i].id, error, 0});
    }
    for (const auto& task : tasks) {
        if (by_id[task.id].size() > 1)
            result.push_back({task.id, "Duplicate task ID: " + task.id, 0});
        for (const auto& dependency : task.depends_on)
            if (!by_id.contains(dependency))
                result.push_back({task.id, "Missing dependency: " + dependency, 0});
            else if (by_id[dependency].size() > 1)
                result.push_back({task.id, "Ambiguous dependency: " + dependency, 0});
    }
    // Iterative strongly connected components: every member of overlapping
    // cycles is diagnosed without native-stack limits on dependency depth.
    std::vector<std::vector<std::size_t>> edges(tasks.size()), reverse(tasks.size());
    for (std::size_t i = 0; i < tasks.size(); ++i)
        for (const auto& dependency : tasks[i].depends_on) {
            const auto found = by_id.find(dependency);
            if (found == by_id.end() || found->second.size() != 1)
                continue;
            const auto next = found->second.front();
            edges[i].push_back(next);
            reverse[next].push_back(i);
        }
    std::vector<bool> visited(tasks.size());
    std::vector<std::size_t> finished;
    std::set<std::size_t> cyclic;
    for (std::size_t root = 0; root < tasks.size(); ++root) {
        if (visited[root])
            continue;
        std::vector<std::pair<std::size_t, std::size_t>> stack{{root, 0}};
        visited[root] = true;
        while (!stack.empty()) {
            auto& [at, edge] = stack.back();
            if (edge == edges[at].size()) {
                finished.push_back(at);
                stack.pop_back();
                continue;
            }
            const auto next = edges[at][edge++];
            if (!visited[next]) {
                visited[next] = true;
                stack.emplace_back(next, 0);
            }
        }
    }
    std::fill(visited.begin(), visited.end(), false);
    for (auto it = finished.rbegin(); it != finished.rend(); ++it) {
        if (visited[*it])
            continue;
        std::vector<std::size_t> component, stack{*it};
        visited[*it] = true;
        while (!stack.empty()) {
            const auto at = stack.back();
            stack.pop_back();
            component.push_back(at);
            for (const auto next : reverse[at])
                if (!visited[next]) {
                    visited[next] = true;
                    stack.push_back(next);
                }
        }
        if (component.size() > 1 ||
            std::find(edges[*it].begin(), edges[*it].end(), *it) != edges[*it].end())
            cyclic.insert(component.begin(), component.end());
    }
    for (auto index : cyclic)
        result.push_back(
            {tasks[index].id, "Dependency cycle includes task: " + tasks[index].id, 0});
    return result;
}

bool task_blocked(const Task& task, const std::vector<Task>& tasks) {
    if (task.done)
        return false;
    const auto diagnostics = validate_tasks(tasks);
    if (std::any_of(diagnostics.begin(), diagnostics.end(),
                    [&](const auto& diagnostic) { return diagnostic.task_id == task.id; }))
        return true;
    for (const auto& dependency : task.depends_on) {
        const auto found = std::find_if(tasks.begin(), tasks.end(), [&](const auto& candidate) {
            return candidate.id == dependency;
        });
        if (found == tasks.end() || !found->done)
            return true;
    }
    return false;
}

std::vector<Task> ordered_tasks(const std::vector<Task>& tasks) {
    auto result = tasks;
    std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return a.order != b.order ? a.order < b.order : a.id < b.id;
    });
    return result;
}

std::vector<Task> tasks_on_date(const std::vector<Task>& tasks, std::string_view date) {
    std::vector<Task> result;
    for (const auto& task : tasks)
        if (task.target && *task.target == date)
            result.push_back(task);
    return ordered_tasks(result);
}

TaskEditResult update_task(std::string_view source, const TaskBlock& expected,
                           const Task& replacement) {
    if (expected.begin > expected.end || expected.end > source.size() ||
        source.substr(expected.begin, expected.end - expected.begin) != expected.original)
        return {{}, "Task source changed; reload before editing"};
    if (replacement.id != expected.task.id)
        return {{}, "Changing an existing task ID is not supported"};
    const auto error = value_error(replacement);
    if (!error.empty())
        return {{}, error};
    std::vector<TaskDiagnostic> diagnostics;
    auto parsed = parse(source, diagnostics);
    if (std::any_of(diagnostics.begin(), diagnostics.end(),
                    [&](const auto& diagnostic) { return diagnostic.task_id == replacement.id; }))
        return {{},
                "Another malformed task may use this ID; resolve its diagnostics before editing"};
    std::size_t matches{};
    Parsed* current{};
    for (auto& candidate : parsed) {
        if (candidate.block.task.id == replacement.id)
            ++matches;
        if (candidate.block.begin == expected.begin && candidate.block.end == expected.end &&
            candidate.block.task.id == replacement.id)
            current = &candidate;
    }
    if (matches != 1 || !current)
        return {{}, "Task is missing, malformed or its ID is ambiguous"};
    const auto before = values(current->block.task), after = values(replacement);

    struct Edit {
        std::size_t begin, end;
        std::string text;
    };

    std::vector<Edit> edits;
    std::string appended;
    for (const auto& [key, value] : after) {
        if (before.at(key) == value)
            continue;
        const auto field = current->fields.find(key);
        if (field != current->fields.end()) {
            edits.push_back({field->second.begin, field->second.end,
                             value ? field->second.prefix + *value + current->newline : ""});
        } else if (value) {
            appended += current->indent + key + ": " + *value + current->newline;
        }
    }
    if (!appended.empty())
        edits.push_back({current->insert, current->insert, appended});
    std::sort(edits.begin(), edits.end(),
              [](const auto& a, const auto& b) { return a.begin > b.begin; });
    std::string result(source);
    for (const auto& edit : edits)
        result.replace(edit.begin, edit.end - edit.begin, edit.text);
    return {std::move(result), {}};
}

std::string task_block(const Task& task) {
    const auto error = value_error(task);
    if (!error.empty())
        throw std::invalid_argument(error);
    const auto fields = values(task);
    std::string result = "```task\n";
    for (const auto* key : {"id", "title", "description", "done", "target", "depends_on", "order"})
        if (fields.at(key))
            result += std::string(key) + ": " + *fields.at(key) + "\n";
    return result + "```\n";
}

std::optional<std::size_t> task_trigger_at(std::string_view source, std::size_t caret) {
    if (caret > source.size())
        return {};
    std::size_t begin = caret;
    for (auto trigger : {std::string_view("::Task::"), std::string_view("::task")})
        if (caret >= trigger.size() &&
            source.substr(caret - trigger.size(), trigger.size()) == trigger) {
            begin = caret - trigger.size();
            break;
        }
    if (begin == caret || (begin && source[begin - 1] != ' ' && source[begin - 1] != '\t' &&
                           source[begin - 1] != '\n'))
        return {};
    std::size_t last_fence_end{};
    for (const auto& fence : code_fences(source)) {
        if (begin >= fence.open_begin && begin < fence.close_end)
            return {};
        if (fence.close_end <= begin)
            last_fence_end = fence.close_end;
    }
    const auto line_start = source.rfind('\n', begin ? begin - 1 : 0);
    const auto start = line_start == source.npos ? 0 : line_start + 1;
    const auto line = source.substr(start, begin - start);
    if (line.starts_with("    ") || line.starts_with('\t'))
        return {};
    // Inline code can span newlines within a paragraph. Match equal-length
    // backtick delimiters and conservatively suppress unclosed inline code too.
    auto paragraph = source.rfind("\n\n", begin);
    paragraph = paragraph == source.npos ? 0 : paragraph + 2;
    paragraph = std::max(paragraph, last_fence_end);
    std::size_t delimiter{};
    for (auto pos = paragraph; pos < begin;) {
        if (source[pos] == '\\' && !delimiter) {
            pos += std::min<std::size_t>(2, begin - pos);
            continue;
        }
        if (source[pos] != '`') {
            ++pos;
            continue;
        }
        const auto run = pos;
        while (pos < begin && source[pos] == '`')
            ++pos;
        const auto count = pos - run;
        if (!delimiter)
            delimiter = count;
        else if (delimiter == count)
            delimiter = 0;
    }
    return delimiter ? std::nullopt : std::optional(begin);
}
}  // namespace notaker
