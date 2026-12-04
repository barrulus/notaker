#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <notaker/document.hpp>
#include <notaker/library.hpp>
#include <notaker/tasks.hpp>
#include <stdexcept>
#include <string>
#include <vector>

using namespace notaker;
namespace fs = std::filesystem;

namespace {
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

Task task(std::string id, std::int64_t order = 0) {
    Task result;
    result.id = std::move(id);
    result.title = "Task " + result.id;
    result.order = order;
    return result;
}

bool diagnostic_for(const std::vector<TaskDiagnostic>& diagnostics, std::string_view id) {
    return std::any_of(diagnostics.begin(), diagnostics.end(),
                       [&](const auto& diagnostic) { return diagnostic.task_id == id; });
}

void lossless_edits() {
    const std::string source =
        "# Journal café\r\n\r\nKeep **prose** and [links](file.txt).\r\n\r\n"
        "~~~task\r\n"
        "# A handwritten comment\r\n"
        "id: alpha\r\n"
        "title: \"Prepare release: café\"\r\n"
        "done: false\r\n"
        "target: 2028-02-29\r\n"
        "depends_on: []\r\n"
        "order: 7000\r\n"
        "custom: keep this exact spacing  \r\n"
        "~~~\r\n\r\n"
        "```cpp\r\nint value = 1;\r\n```\r\n"
        "More prose.\r\n";
    const auto parsed = parse_tasks(source);
    require(parsed.diagnostics.empty() && parsed.blocks.size() == 1,
            "a CRLF task with comments and an unknown field parses");
    const auto& block = parsed.blocks.front();
    require(source.substr(block.begin, block.end - block.begin) == block.original,
            "task spans describe the exact complete block");
    require(block.task.title == "Prepare release: café" && block.task.order == 7000,
            "quoted Unicode title and priority retain their meaning");
    const auto unchanged = update_task(source, block, block.task);
    require(unchanged && unchanged.source == source, "a no-op edit preserves every byte");
    auto completed = block.task;
    completed.done = true;
    const auto done_edit = update_task(source, block, completed);
    auto expected = source;
    expected.replace(expected.find("done: false"), std::string("done: false").size(), "done: true");
    require(done_edit && done_edit.source == expected,
            "checkbox edit changes only its field, including CRLF and unknown fields");
    auto changed = parse_tasks(done_edit.source).blocks.front();
    auto retargeted = changed.task;
    retargeted.target = "2029-03-01";
    const auto target_edit = update_task(done_edit.source, changed, retargeted);
    require(static_cast<bool>(target_edit), "target-date edit succeeds");
    const auto final_task = parse_tasks(target_edit.source).blocks.front().task;
    require(final_task.done && final_task.target == "2029-03-01" && final_task.order == 7000,
            "checkbox and calendar edits leave manual priority untouched");
    require(target_edit.source.substr(0, block.begin) == source.substr(0, block.begin) &&
                target_edit.source.ends_with(source.substr(block.end)),
            "task edits preserve surrounding prose and code fences");
    require(target_edit.source.find("custom: keep this exact spacing  \r\n") != std::string::npos &&
                target_edit.source.find("# A handwritten comment\r\n") != std::string::npos,
            "calendar edit retains extensions and comments");
    retargeted.target.reset();
    const auto cleared =
        update_task(target_edit.source, parse_tasks(target_edit.source).blocks[0], retargeted);
    require(cleared && !parse_tasks(cleared.source).blocks[0].task.target,
            "clearing a target produces an undated task");

    const std::string minimal = "Before\n```task\nid: minimal\ntitle: Minimal\n```\nAfter\n";
    const auto minimal_block = parse_tasks(minimal).blocks.at(0);
    auto with_fields = minimal_block.task;
    with_fields.done = true;
    with_fields.target = "2028-02-29";
    with_fields.depends_on = {"alpha", "beta"};
    with_fields.order = -42;
    const auto inserted = update_task(minimal, minimal_block, with_fields);
    require(
        inserted && inserted.source.starts_with("Before\n") && inserted.source.ends_with("After\n"),
        "missing optional fields can be inserted without touching surrounding text");
    const auto inserted_task = parse_tasks(inserted.source).blocks.at(0).task;
    require(inserted_task.done && inserted_task.target == with_fields.target &&
                inserted_task.depends_on == with_fields.depends_on && inserted_task.order == -42,
            "inserted optional values round-trip");
}

void descriptions() {
    auto described = task("described", 8);
    described.description =
        "# Release notes café 🗒️\n\n- Preserve **Markdown** and [links](https://example.test).\n"
        "```cpp\nstd::string path = \"C:\\\\notes\";\n```\n\tIndented detail\r\n";
    const auto serialized = task_block(described);
    const auto parsed = parse_tasks(serialized);
    require(parsed.diagnostics.empty() && parsed.blocks.size() == 1 &&
                parsed.blocks[0].task.description == described.description,
            "multiline Unicode Markdown description round-trips without escaping its task fence");
    require(serialized.find("description: \"") != std::string::npos &&
                serialized.find("\\n") != std::string::npos,
            "description is stored as a portable JSON-quoted string on one source line");
    const auto another = task("another");
    const auto multiple = parse_tasks(serialized + "\nProse between.\n" + task_block(another));
    require(multiple.blocks.size() == 2 && multiple.blocks[1].task.id == another.id,
            "fences inside a description never create extra live tasks or hide following tasks");

    const std::string source =
        "Before description.\r\n```task\r\n"
        "id: described\r\ntitle: Task described\r\n"
        "description: \"First\\n\\n**bold**\\t\\\\path\\n\\u00e9\"  \r\n"
        "order: 8\r\ndone: false\r\ncustom: keep exactly\r\n"
        "# Keep this comment\r\n```\r\nAfter description.\r\n";
    const auto original = parse_tasks(source);
    require(original.diagnostics.empty() && original.blocks.size() == 1 &&
                original.blocks[0].task.description == "First\n\n**bold**\t\\path\né",
            "escaped description source decodes without normalizing its handwritten bytes");
    auto checked = original.blocks[0].task;
    checked.done = true;
    const auto completion = update_task(source, original.blocks[0], checked);
    auto expected = source;
    expected.replace(expected.find("done: false"), std::string("done: false").size(), "done: true");
    require(completion && completion.source == expected,
            "checking a task preserves exact description escape spelling and CRLF whitespace");
    require(update_task(source, original.blocks[0], original.blocks[0].task).source == source,
            "a no-op edit preserves the exact complete description source");

    auto changed = original.blocks[0].task;
    changed.description = described.description;
    const auto edit = update_task(source, original.blocks[0], changed);
    require(edit && parse_tasks(edit.source).blocks[0].task.description == described.description,
            "editing a description persists all its Markdown and newline characters");
    auto without_description = [](std::string text) {
        const auto begin = text.find("description:");
        if (begin != std::string::npos)
            text.erase(begin, text.find('\n', begin) + 1 - begin);
        return text;
    };
    require(without_description(edit.source) == without_description(source),
            "description editing leaves prose, other fields, comments and extensions exact");
    changed.description.clear();
    const auto clear = update_task(edit.source, parse_tasks(edit.source).blocks[0], changed);
    require(clear && clear.source == without_description(source) &&
                parse_tasks(clear.source).blocks[0].task.description.empty(),
            "clearing a description removes only that optional field");

    const auto legacy = task_block(task("legacy"));
    require(legacy.find("description:") == std::string::npos &&
                parse_tasks(legacy).blocks[0].task.description.empty(),
            "legacy tasks and empty descriptions need no additional stored field");
    const auto plain =
        parse_tasks("```task\nid: plain\ntitle: Plain\ndescription: A short note\n```\n");
    require(plain.diagnostics.empty() && plain.blocks.size() == 1 &&
                plain.blocks[0].task.description == "A short note",
            "a handwritten single-line plain description remains supported");

    for (const auto& invalid :
         std::vector<std::string>{std::string("a\0b", 3), std::string("bad\x01", 4),
                                  std::string("bad\x7f", 4), std::string("\xc3\x28", 2)}) {
        auto bad = described;
        bad.description = invalid;
        require(!validate_tasks({bad}).empty() && !update_task(serialized, parsed.blocks[0], bad),
                "invalid controls or UTF-8 in descriptions are rejected before source mutation");
        bool rejected = false;
        try {
            (void)task_block(bad);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "serializer rejects invalid description text");
    }
    for (const auto value : {"\"bad\\u0000text\"", "\"bad\\u0001text\"", "\"bad\\u007ftext\"",
                             "\"bad\\ud800text\"", "[not, text]", "\"unterminated"}) {
        const auto malformed = parse_tasks(
            "```task\nid: bad\ntitle: Bad\ndescription: " + std::string(value) + "\n```\n");
        require(malformed.blocks.empty() && diagnostic_for(malformed.diagnostics, "bad"),
                "malformed description fields remain diagnosed and are not indexed as tasks");
    }
}

void source_guards() {
    const auto alpha = task("alpha", 12);
    const auto beta = task("beta", 24);
    const std::string source = "Prefix\n" + task_block(alpha) + "Between\n" + task_block(beta);
    const auto blocks = parse_tasks(source).blocks;
    require(blocks.size() == 2 && blocks[0].end <= blocks[1].begin,
            "multiple source blocks have distinct nonoverlapping spans");
    auto replacement = blocks[1].task;
    replacement.done = true;
    const auto edited = update_task(source, blocks[1], replacement);
    require(edited && edited.source.substr(0, blocks[1].begin) == source.substr(0, blocks[1].begin),
            "editing the second block leaves the first block and separating prose exact");
    require(!update_task("extra\n" + source, blocks[1], replacement),
            "a shifted stale span cannot edit the wrong source range");
    auto altered = source;
    altered.replace(altered.find("Task beta"), 9, "Elsewhere");
    require(!update_task(altered, blocks[1], replacement),
            "a same-length concurrent task edit is detected by original-source guard");
    replacement.id = "different";
    require(!update_task(source, blocks[1], replacement),
            "task identity cannot be changed by edit");
    replacement = blocks[1].task;
    replacement.target = "2027-02-29";
    require(!update_task(source, blocks[1], replacement), "invalid replacement values are refused");
    const auto duplicate = task_block(alpha) + task_block(alpha);
    require(!update_task(duplicate, parse_tasks(duplicate).blocks[0], alpha),
            "ambiguous duplicate task IDs cannot be edited");
    const auto malformed_duplicate =
        source + "```task\nunsupported syntax\nid: alpha\ntitle: Broken duplicate\n```\n";
    const auto malformed_parsed = parse_tasks(malformed_duplicate);
    require(diagnostic_for(malformed_parsed.diagnostics, "alpha") &&
                !update_task(malformed_duplicate, malformed_parsed.blocks[0], alpha),
            "errors before an ID still identify malformed duplicates and prevent ambiguous edits");
    const auto unfinished_duplicate = source + "```task\nid: alpha\ntitle: Unclosed duplicate\n";
    require(
        diagnostic_for(parse_tasks(unfinished_duplicate).diagnostics, "alpha") &&
            !update_task(unfinished_duplicate, parse_tasks(unfinished_duplicate).blocks[0], alpha),
        "an unclosed task still associates diagnostics with its parsed ID");
}

void parsing_and_commands() {
    const auto actual = task("actual");
    const std::string nested = "````markdown\n```task\nid: hidden\ntitle: Example\n```\n````\n";
    const auto parsed = parse_tasks(nested + task_block(actual));
    require(parsed.blocks.size() == 1 && parsed.blocks[0].task.id == "actual",
            "a task example inside a larger Markdown fence is not a live task");
    require(parse_tasks("```cpp\n// ::task\n```\n").blocks.empty(),
            "ordinary language fences are ignored");
    const auto list_example =
        parse_tasks("- Example\n\n  ```task\n  id: nested\n  title: Example\n  ```\n");
    require(list_example.blocks.empty() && list_example.diagnostics.empty(),
            "indented task examples inside list containers are not live tasks");
    const auto quoted_example = parse_tasks("> ```task\n> id: quoted\n> title: Example\n> ```\n");
    require(quoted_example.blocks.empty() && quoted_example.diagnostics.empty(),
            "quoted task examples are not live tasks");
    const auto indented = parse_tasks("  ```task\n  id: indented\n  title: Live task\n  ```\n");
    require(indented.blocks.size() == 1 && indented.diagnostics.empty(),
            "ordinary CommonMark indentation on a top-level task remains supported");
    for (const std::string malformed : {
             "```task\ntitle: Missing ID\n```\n",
             "```task\nid: missing-title\n```\n",
             "```task\nid: invalid id\ntitle: Title\n```\n",
             "```task\nid: alpha\nid: beta\ntitle: Title\n```\n",
             "```task\nid: alpha\ntitle: Title\ndone: maybe\n```\n",
             "```task\nid: alpha\ntitle: Title\ntarget: 2026-02-30\n```\n",
             "```task\nid: alpha\ntitle: Title\norder: lots\n```\n",
             "```task\nid: alpha\ntitle: Title\ndepends_on: [\n```\n",
             "```task\nid: alpha\ntitle: Title\n",
         }) {
        const auto invalid = parse_tasks(malformed);
        require(invalid.blocks.empty() && !invalid.diagnostics.empty(),
                "malformed task blocks are diagnosed instead of made editable");
    }
    auto escaped = task("escaped");
    escaped.title = "A \"quote\", slash \\, café";
    const auto roundtrip = parse_tasks(task_block(escaped));
    require(roundtrip.diagnostics.empty() && roundtrip.blocks.size() == 1 &&
                roundtrip.blocks[0].task.title == escaped.title,
            "serialization safely round-trips quoted and Unicode title text");
    require(task_trigger_at("Write ::task", 12) == 6 && task_trigger_at("::Task::", 8) == 0,
            "both inline task commands trigger at their end");
    require(!task_trigger_at("`::task", 7) && !task_trigger_at("```cpp\n::task", 13) &&
                !task_trigger_at("~~~\n::Task::", 12) && !task_trigger_at("::tas", 5),
            "commands inside inline/fenced code or incomplete commands do not activate");
    require(task_trigger_at("```cpp\ncode\n```\n::task", 22).has_value(),
            "commands resume after a closed code fence");
    const std::string backtick_example = "~~~js\nconst x = `unfinished\n~~~\n::task";
    require(task_trigger_at(backtick_example, backtick_example.size()).has_value(),
            "inline-code delimiters inside earlier fences do not suppress later commands");
    escaped.title = "Unsupported\nmultiline";
    bool rejected = false;
    try {
        task_block(escaped);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    require(rejected, "serializer rejects multiline titles outside the supported field subset");
}

void dates_and_priority() {
    for (const auto date : {"2028-02-29", "2000-02-29", "2026-12-31", "2026-01-01"})
        require(valid_task_date(date), "valid calendar date accepted");
    for (const auto date :
         {"2026-02-29", "1900-02-29", "2026-04-31", "2026-00-10", "2026-13-01", "2026-12-00",
          "2026-1-01", "2026-01-1", "today", "2026-01-01T12:00", ""})
        require(!valid_task_date(date), "invalid or noncanonical calendar date refused");

    auto future = task("future", 10);
    future.target = "2027-01-29";
    auto today = task("today", 30);
    today.target = "2026-12-04";
    auto today_high = task("today-high", 20);
    today_high.target = today.target;
    const auto undated = task("undated", 15);
    const std::vector<Task> unordered{today, undated, today_high, future};
    const auto ordered = ordered_tasks(unordered);
    require(ordered.size() == 4 && ordered[0].id == "future" && ordered[1].id == "undated" &&
                ordered[2].id == "today-high" && ordered[3].id == "today",
            "manual priority is independent of target date, including high-priority future work");
    const auto day = tasks_on_date(unordered, "2026-12-04");
    require(day.size() == 2 && day[0].id == "today-high" && day[1].id == "today",
            "tasks displayed on the same calendar day follow manual priority");
    require(tasks_on_date(unordered, "2026-12-05").empty(), "empty calendar date has no tasks");
    const auto ties = ordered_tasks({task("z", 1), task("a", 1), task("middle", 0)});
    require(ties[0].id == "middle" && ties[1].id == "a" && ties[2].id == "z",
            "equal priorities have deterministic identity ordering");
}

void dependencies() {
    auto prerequisite = task("prerequisite");
    auto dependant = task("dependant");
    dependant.depends_on = {prerequisite.id};
    require(validate_tasks({prerequisite, dependant}).empty() &&
                task_blocked(dependant, {prerequisite, dependant}),
            "an incomplete prerequisite blocks its dependent without being invalid");
    prerequisite.done = true;
    require(!task_blocked(dependant, {prerequisite, dependant}),
            "completing prerequisite unblocks the dependent");
    require(diagnostic_for(validate_tasks({dependant}), dependant.id) &&
                task_blocked(dependant, {dependant}),
            "missing prerequisite is diagnosed and remains blocked");
    prerequisite.depends_on = {dependant.id};
    prerequisite.done = false;
    const auto cycle = validate_tasks({prerequisite, dependant});
    require(diagnostic_for(cycle, prerequisite.id) && diagnostic_for(cycle, dependant.id),
            "every member of a dependency cycle is diagnosed");
    auto a = task("a"), b = task("b"), c = task("c");
    a.depends_on = {"b", "c"};
    b.depends_on = {"a"};
    c.depends_on = {"b"};
    const auto overlapping = validate_tasks({a, b, c});
    require(diagnostic_for(overlapping, "a") && diagnostic_for(overlapping, "b") &&
                diagnostic_for(overlapping, "c"),
            "overlapping dependency cycles diagnose all participating tasks");
    auto self = task("self");
    self.depends_on = {self.id};
    require(diagnostic_for(validate_tasks({self}), self.id), "self-dependency is diagnosed");
    const auto duplicate = validate_tasks({task("collision"), task("collision")});
    require(diagnostic_for(duplicate, "collision"),
            "library-wide duplicate task IDs are diagnosed");
}

std::string read_file(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    require(static_cast<bool>(input), "open task integration fixture");
    return {std::istreambuf_iterator<char>(input), {}};
}

void storage_integration() {
    struct TemporaryLibrary {
        fs::path path = fs::temp_directory_path() / ("notaker-task-test-" + Library::new_id());

        ~TemporaryLibrary() {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } temporary;

    Library library(temporary.path);
    auto first = task("first", 1000);
    first.target = "2028-02-29";
    first.description =
        "Release checklist\n\n- Preserve Markdown notes café.\n```text\nextra detail\n```";
    auto second = task("second", 2000);
    second.depends_on = {first.id};
    auto first_block = task_block(first);
    first_block.insert(first_block.rfind("```"), "extension: preserve this exact field\n");
    const std::string original = "# Tasks café\n\nProse before.\n\n" + first_block +
                                 "\nProse between.\n\n" + task_block(second) +
                                 "\n```cpp\nint keep = 1;\n```\n\nProse after.\n";
    auto note = library.create_note("Journal", "Task integration", original);
    const auto identity = note.id;
    const auto original_revision = library.history(note).front();
    const auto original_snapshot = read_file(original_revision.path);
    Document document(note.body);

    // Apply the same block-sized replacement used by the application, so a
    // checkbox click is one undo action rather than a replacement of the note.
    auto apply = [&](std::size_t index, const Task& replacement) {
        const auto source = document.text();
        const auto block = parse_tasks(source).blocks.at(index);
        const auto result = update_task(source, block, replacement);
        require(static_cast<bool>(result), "task edit prepares source for persistence");
        const auto suffix_size = source.size() - block.end;
        document.replace(
            block.begin, block.end - block.begin,
            result.source.substr(block.begin, result.source.size() - suffix_size - block.begin));
        require(document.text() == result.source,
                "block replacement in Document matches lossless task update");
    };
    first.done = true;
    apply(0, first);
    const auto checked = document.text();
    require(document.undo() && document.text() == original,
            "undo checkbox restores the complete original note");
    require(document.redo() && document.text() == checked,
            "redo checkbox restores the complete edited note");
    library.save(note, checked, "task edit");
    library.checkpoint(note, "save");
    const auto checkbox_revision = library.history(note).front();
    require(library.load(note.path).body == checked &&
                library.revision_body(note, checkbox_revision) == checked,
            "checkbox edit reaches both Markdown storage and native history");
    require(!checkbox_revision.timestamp.empty() &&
                checkbox_revision.sequence > original_revision.sequence &&
                library.revision_body(note, original_revision) == original,
            "task history is timestamped and retains the earlier note contents");

    second.order = 500;
    apply(1, second);
    const auto reordered = document.text();
    library.save(note, reordered, "task reorder");
    const auto reorder_revision = library.history(note).front();
    second.target = "2029-03-01";
    apply(1, second);
    const auto retargeted = document.text();
    require(document.undo() && document.text() == reordered && document.undo() &&
                document.text() == checked,
            "date and priority changes undo separately without damaging neighboring source");
    require(document.redo() && document.text() == reordered && document.redo() &&
                document.text() == retargeted,
            "redo restores full source for reordered and retargeted tasks");
    library.save(note, retargeted, "task date");
    library.checkpoint(note);
    const auto date_revision = library.history(note).front();
    const auto persisted = parse_tasks(library.load(note.path).body).blocks;
    require(persisted.size() == 2 && persisted[0].task.done && persisted[0].task.order == 1000 &&
                persisted[0].task.target == "2028-02-29" &&
                persisted[0].task.description == first.description &&
                persisted[1].task.order == 500 && persisted[1].task.target == "2029-03-01" &&
                persisted[1].task.depends_on == std::vector<std::string>{"first"},
            "reorder and date saves retain independent completion, priority and dependencies");
    require(library.revision_body(note, checkbox_revision) == checked &&
                library.revision_body(note, reorder_revision) == reordered &&
                library.revision_body(note, date_revision) == retargeted &&
                retargeted.find("extension: preserve this exact field\n") != std::string::npos &&
                retargeted.starts_with("# Tasks café\n\nProse before.\n\n") &&
                retargeted.find("\nProse between.\n\n") != std::string::npos &&
                retargeted.ends_with("\n```cpp\nint keep = 1;\n```\n\nProse after.\n"),
            "task history preserves extension fields, prose and unrelated code across saves");

    library.restore(note, original_revision);
    require(note.id == identity && note.body == original &&
                library.load(note.path).body == original &&
                read_file(original_revision.path) == original_snapshot,
            "restore returns the original task state without changing identity or history bytes");
    const auto after_restore = library.history(note);
    require(after_restore.front().sequence > date_revision.sequence &&
                library.revision_body(note, after_restore.front()) == original &&
                library.revision_body(note, date_revision) == retargeted,
            "restore appends history while retaining the state it replaced");

    const auto pending = update_task(original, parse_tasks(original).blocks[0], first);
    require(static_cast<bool>(pending), "prepare a local checkbox edit before external conflict");
    const auto external = note.disk_content + "\nExternal writer's newer prose.\n";
    {
        std::ofstream output(note.path, std::ios::binary | std::ios::trunc);
        output << external;
        require(static_cast<bool>(output), "write external task fixture edit");
    }
    bool conflict = false;
    try {
        library.save(note, pending.source, "task edit");
    } catch (const ConflictError& error) {
        conflict = true;
        require(read_file(error.recovery_path).ends_with(pending.source),
                "task save conflict preserves the local full note in recovery");
    }
    require(conflict && read_file(note.path) == external && note.body == original &&
                library.history(note).size() == after_restore.size(),
            "external edit causes ConflictError without overwrite or false saved history");
    require(!fs::exists(temporary.path / ".git"),
            "task saves and native history never initialize a Git repository");
}
}  // namespace

int main() {
    try {
        lossless_edits();
        descriptions();
        source_guards();
        parsing_and_commands();
        dates_and_priority();
        dependencies();
        storage_integration();
        std::cout << "Embedded task source, priority, date and dependency tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
