#include <algorithm>
#include <barrier>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <random>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

#include "notaker/document.hpp"
#include "notaker/library.hpp"

using namespace notaker;
namespace fs = std::filesystem;

void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class F>
void rejects(F fn, const char* message) {
    try {
        fn();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void write(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out << bytes;
}

int main() {
    const auto directory =
        fs::temp_directory_path() / ("notaker-core-test-" + std::to_string(::getpid()));
    fs::remove_all(directory);
    try {
        {
            const auto root = directory / "readme";
            const auto readme = root / "README.md";
            {
                Library library(root);
                check(read(readme).starts_with("# Reading this NoTaker library\n"),
                      "new library includes a readable format guide");
                check(library.list_notes().empty(), "root README is not discovered as a note");
                const auto copy = directory / "readme-copy";
                library.copy_library(copy);
                check(read(copy / "README.md") == read(readme),
                      "library transfer preserves the portable guide");
            }
            write(readme, "# My library\nPersonal documentation.\n");
            {
                Library reopened(root);
                check(read(readme) == "# My library\nPersonal documentation.\n",
                      "reopening preserves edited documentation");
            }
            fs::remove(readme);
            {
                Library reopened(root);
                check(!fs::exists(readme), "existing libraries do not gain or recreate a README");
            }
            const auto existing = directory / "existing-readme";
            fs::create_directories(existing);
            write(existing / "README.md", "Existing repository documentation\n");
            {
                Library adopted(existing);
                check(read(existing / "README.md") == "Existing repository documentation\n",
                      "initializing an existing folder preserves its README");
            }
            const auto linked = directory / "linked-readme";
            const auto target = directory / "missing-readme-target";
            fs::create_directories(linked);
            fs::create_symlink(target, linked / "README.md");
            {
                Library adopted(linked);
                check(fs::is_symlink(fs::symlink_status(linked / "README.md")) &&
                          fs::read_symlink(linked / "README.md") == target && !fs::exists(target),
                      "initialization preserves dangling README links without following them");
            }
        }
        {
            Library titles(directory / "titles");
            auto note = titles.create_note("Journal", "Untitled", "Fir", {}, {}, true);
            const auto path = note.path;
            titles.save(note, "First complete line after an autosave\nBody");
            check(note.title == "First complete line after an autosave",
                  "automatic title froze at first autosave");
            note = titles.load(path);
            const auto full = std::string(120, 'x') + " 日本";
            titles.save(note, full + "\r\nSecond line");
            check(note.title == full, "automatic title truncated the first line or retained CR");
            check(note.path == path, "title updates changed note identity or path");
            titles.rename(note, "Chosen title");
            note = titles.load(path);
            titles.save(note, "Corrected first line\nBody");
            check(note.title == "Chosen title" && !note.automatic_title,
                  "explicit title did not survive reload and body edits");
            auto pinned = titles.create_note("Journal", "", "Same title", {}, {}, true);
            titles.rename(pinned, "Same title");
            titles.save(pinned, "Changed first line");
            check(pinned.title == "Same title", "accepting the automatic title did not pin it");
            auto legacy = titles.create_note("Journal", "Existing title", "Original");
            titles.save(legacy, "Changed");
            check(legacy.title == "Existing title", "legacy explicit title changed");
        }
        {
            Library concurrent(directory / "concurrent");
            auto target = concurrent.create_source("Work", "target.cpp", "initial\n");
            for (int i = 0; i < 80; ++i)
                write(target.path.parent_path() / ("import-" + std::to_string(i) + ".md"),
                      "# Imported\n");
            std::barrier start(2);
            std::exception_ptr discovery_error;
            std::jthread discovery([&] {
                start.arrive_and_wait();
                try {
                    for (int i = 0; i < 4; ++i)
                        check(concurrent.list_notes().size() == 81,
                              "concurrent discovery preserves complete collection");
                } catch (...) {
                    discovery_error = std::current_exception();
                }
            });
            start.arrive_and_wait();
            for (int i = 0; i < 12; ++i)
                concurrent.save(target, "saved " + std::to_string(i) + "\n");
            discovery.join();
            if (discovery_error)
                std::rethrow_exception(discovery_error);
            std::stop_source cancelled;
            cancelled.request_stop();
            rejects([&] { (void)concurrent.list_notes({}, cancelled.get_token()); },
                    "cancelled discovery stops before scanning");
            const auto loaded = concurrent.load(target.path);
            check(loaded.body == "saved 11\n" && loaded.id == target.id,
                  "concurrent adoption and save preserve final bytes and identity");
        }
        Note recovery_note;
        Document doc("one\ntwo\n");
        check(doc.line_count() == 3 && doc.line_start(1) == 4 && doc.line_at(8) == 2,
              "line indexing");
        doc.replace(4, 3, "three");
        check(doc.text() == "one\nthree\n", "replace across pieces");
        check(doc.undo() && doc.text() == "one\ntwo\n", "undo");
        check(doc.redo() && doc.text() == "one\nthree\n", "redo");
        doc.insert(0, "prefix ");
        check(!doc.can_redo(), "edit invalidates redo");
        Document grouped;
        grouped.replace(0, 0, "a", true);
        grouped.replace(1, 0, "b", true);
        grouped.replace(2, 0, "c", true);
        check(grouped.undo() && grouped.text().empty() && grouped.edit_caret() == 0,
              "grouped typing undo");
        check(grouped.redo() && grouped.text() == "abc" && grouped.edit_caret() == 3,
              "grouped redo caret");
        grouped.break_undo_group();
        grouped.replace(2, 1, "", true);
        grouped.replace(1, 1, "", true);
        check(grouped.undo() && grouped.text() == "abc", "grouped backspace");
        Document unicode("e\xcc\x81\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb!");
        check(unicode.next_grapheme(0) == 3, "combining marks are one grapheme");
        check(unicode.next_grapheme(3) == unicode.size() - 1, "ZWJ emoji is one grapheme");
        check(unicode.previous_grapheme(unicode.size() - 1) == 3, "reverse grapheme navigation");
        rejects([&] { unicode.replace(2, 0, "x"); }, "reject split UTF-8 edit");
        rejects([] { Document invalid(std::string("\xff", 1)); }, "reject invalid UTF-8");
        std::mt19937 rng(22);
        std::string reference;
        Document random;
        std::vector<std::string> states;
        for (int i = 0; i < 1500; ++i) {
            const auto at = static_cast<std::size_t>(rng()) % (reference.size() + 1);
            const auto count = static_cast<std::size_t>(rng()) % (reference.size() - at + 1);
            const auto added = std::string(static_cast<std::size_t>(rng()) % 7,
                                           static_cast<char>('a' + rng() % 26));
            auto next = reference;
            next.replace(at, count, added);
            if (next == reference)
                continue;
            states.push_back(reference);
            reference = next;
            random.replace(at, count, added);
            check(random.text() == reference, "random piece-table edit matches reference");
        }
        for (auto it = states.rbegin(); it != states.rend(); ++it) {
            check(random.undo(), "random undo available");
            check(random.text() == *it, "random undo matches history");
        }
        {
            Library library(directory);
            rejects([&] { Library second(directory); }, "one writer per library");
            library.create_notebook("Work");
            rejects([&] { (void)library.create_note("Work", "NUL", std::string("x\0y", 3)); },
                    "reject unreadable NUL text at creation");
            check(library.notebooks().size() == 2, "notebook discovery");
            auto note = library.create_note("Work", "Meeting", "# Hello\n");
            const auto id = note.id;
            rejects([&] { library.save(note, std::string("x\0y", 3)); },
                    "reject NUL text before modifying durable note");
            check(note.body == "# Hello\n" && note.path.extension() == ".md", "new markdown note");
            library.save(note, "# Updated\n", "save");
            auto revisions = library.history(note);
            check(revisions.size() >= 2, "timestamped revisions");
            check(library.revision_body(note, revisions.back()) == "# Hello\n",
                  "revision body excludes front matter");
            library.restore(note, revisions.back());
            check(note.body == "# Hello\n" && note.id == id,
                  "restore original content and identity");
            library.rename(note, "Renamed");
            check(library.load(note.path).title == "Renamed", "rename persists");
            library.save(note, "pending saved\n");
            const auto raw = read(note.path);
            library.save(note, note.body);
            check(read(note.path) == raw, "no-op autosave preserves timestamps");
            auto stale = note;
            write(note.path, "external\n");
            bool conflict = false;
            try {
                library.save(stale, "local unsaved\n");
            } catch (const ConflictError& error) {
                conflict = true;
                check(read(error.recovery_path).find("local unsaved") != std::string::npos,
                      "conflict preserves local content");
            }
            check(conflict && read(note.path) == "external\n",
                  "conflict preserves external content");
            note = library.load(note.path);
            const auto target =
                library.import_bytes(note, "sample image.png", std::string("a\0b", 3));
            check(target.find("sample%20image.png") != std::string::npos,
                  "attachment path escaped");
            library.create_notebook("Other");
            library.save(note, "![attachment](" + target + ")\n[web](https://example.com/x)\n",
                         "save");
            auto incoming = library.create_note(
                "Other", "Links",
                "[note](../Work/Meeting.md#hello)\n[reference][n]\n\n[n]: "
                "../Work/Meeting.md\n\n```md\n[example](../Work/Meeting.md)\n```\n");
            const auto original_path = note.path;
            const auto before_move_revision = library.history(note).front();
            const auto immutable_snapshot = read(before_move_revision.path);
            library.move(note, "Journal");
            check(!fs::exists(original_path) && fs::exists(note.path) && note.notebook == "Journal",
                  "move to journal");
            check(note.body.find("../../../attachments/") != std::string::npos,
                  "move adjusts outgoing attachment link");
            incoming = library.load(incoming.path);
            check(incoming.body.find("../../Journal/") != std::string::npos,
                  "move adjusts incoming inline and reference links");
            check(incoming.body.find("```md\n[example](../Work/Meeting.md)\n```") !=
                      std::string::npos,
                  "move leaves code fence untouched");
            check(note.body.find("https://example.com/x") != std::string::npos,
                  "move leaves remote URL untouched");
            check(library.revision_body(note, before_move_revision).find("../../../attachments/") !=
                      std::string::npos,
                  "pre-move history inspection rebases attachments to the current notebook");
            library.restore(note, before_move_revision);
            check(
                note.body.find("../../../attachments/") != std::string::npos &&
                    note.body.find("https://example.com/x") != std::string::npos &&
                    read(before_move_revision.path) == immutable_snapshot,
                "restoring pre-move history preserves portable links and immutable snapshot bytes");
            const auto journal = library.create_note("Journal", "Capture", "scratch\n");
            check(journal.kind == "journal" &&
                      journal.path.string().find("/Journal/") != std::string::npos,
                  "journal location");
            check(library.list_notes("Journal").size() == 2, "journal discovery");
            const auto trash = library.trash(journal);
            check(fs::exists(trash) && !fs::exists(journal.path), "recoverable trash");
            const auto created_code =
                library.create_source("Work", "created.cpp", "int answer = 42;\n");
            check(read(created_code.path) == "int answer = 42;\n" &&
                      created_code.path.extension() == ".cpp",
                  "create source preserves syntax and extension");
            check(library.load(created_code.path).id == created_code.id,
                  "created source identity survives load");
            const auto languages_before = library.list_notes("Work").size();
            const std::vector<std::string> source_extensions{
                ".js", ".jsx",  ".mjs", ".cjs", ".ts",  ".tsx",        ".mts", ".cts", ".rs",
                ".c",  ".C",    ".H",   ".cc",  ".cxx", ".hh",         ".hxx", ".zig", ".nix",
                ".sh", ".bash", ".lua", ".py",  ".pyi", ".customlang", ".rb",  ".cs"};
            for (const auto& extension : source_extensions) {
                const auto code = library.create_source("Work", "language" + extension, "source\n");
                check(read(code.path) == "source\n", "language source bytes remain intact");
                check(library.load(code.path).id == code.id,
                      "language source identity survives load");
            }
            check(library.list_notes("Work").size() == languages_before + source_extensions.size(),
                  "all formatter source extensions remain discoverable after creation");
            const auto limited = library.create_source("Work", "write-limit.txt", "tiny\n");
            const auto child = ::fork();
            check(child >= 0, "fork for write failure test");
            if (child == 0) {
                std::signal(SIGXFSZ, SIG_IGN);
                const rlimit limit{128, 128};
                if (::setrlimit(RLIMIT_FSIZE, &limit) != 0)
                    ::_exit(2);
                auto attempted = limited;
                try {
                    library.save(attempted, std::string(4096, 'x'));
                    ::_exit(1);
                } catch (const std::exception&) {
                    ::_exit(0);
                }
            }
            int status = 0;
            check(::waitpid(child, &status, 0) == child, "wait for write failure test");
            check(WIFEXITED(status) && WEXITSTATUS(status) == 0,
                  "short write fails rather than reporting saved");
            check(read(limited.path) == "tiny\n",
                  "failed replacement preserves prior durable file");
            for (const auto& file : fs::directory_iterator(limited.path.parent_path()))
                check(file.path().filename().string().find(".tmp-") == std::string::npos,
                      "failed temporary file cleaned up");
            const auto collision_code =
                library.create_source("Work", "created.cpp", "int answer = 43;\n");
            check(collision_code.path != created_code.path &&
                      collision_code.path.extension() == ".cpp" &&
                      read(created_code.path) == "int answer = 42;\n",
                  "source collision preserves original");
            rejects([&] { (void)library.create_source("Journal", "bad.py", ""); },
                    "source journal rejected");
            rejects([&] { (void)library.create_source("Work", "../bad.py", ""); },
                    "source path escape rejected");
            auto relocated = library.create_source("Work", "relocate.py", "print(1)\n");
            const auto vacated_path = relocated.path;
            const auto relocated_id = relocated.id;
            library.move(relocated, "Moved Sources");
            write(vacated_path, "print(2)\n");
            const auto replacement = library.load(vacated_path);
            check(replacement.id != relocated_id && library.load(relocated.path).id == relocated_id,
                  "reverse identity index removes old moved-source path");
            write(directory / "Notebooks/Work/example.cpp", "int main() {}\n");
            auto code = library.load("Notebooks/Work/example.cpp");
            library.save(code, "int main() { return 0; }\n", "save");
            check(read(code.path).starts_with("int main"), "code metadata stays out of source");
            check(library.revision_body(code, library.history(code).front()) == code.body,
                  "source revision body remains exact");
            const auto original_snapshot = library.history(code).front();
            write(original_snapshot.path, "tampered");
            rejects([&] { library.restore(code, original_snapshot); },
                    "reject corrupt history without changing current file");
            write(original_snapshot.path, code.disk_content);
            write(directory / "payload.bin", std::string("x\0y", 3));
            const auto imported = library.import_attachment(code, directory / "payload.bin");
            check(read((code.path.parent_path() / imported).lexically_normal()) ==
                      std::string("x\0y", 3),
                  "file attachment bytes unchanged");
            fs::remove(directory / "payload.bin");
            const auto recovery = library.preserve_recovery(code, "latest local edits");
            check(read(recovery) == "latest local edits",
                  "explicit recovery preserves latest code body");
            write(directory / "Notebooks/Work/external.md",
                  "---\r\ncustom: yes\r\n---\r\nOriginal\r\n");
            auto external = library.load("Notebooks/Work/external.md");
            library.save(external, "New\r\n", "save");
            check(read(external.path) == "---\r\ncustom: yes\r\n---\r\nNew\r\n",
                  "foreign front matter and CRLF preserved");
            rejects([&] { library.create_notebook("../escape"); }, "reject unsafe notebook");
            rejects([&] { (void)library.load("../outside.md"); }, "reject path escape");
            fs::create_directory_symlink(fs::temp_directory_path(), directory / "Notebooks/Linked");
            rejects([&] { (void)library.create_note("Linked", "Escape", "x"); },
                    "reject symbolic-link write escape");
            fs::remove(directory / "Notebooks/Linked");
            auto broken = library.create_note("Work", "Broken", "safe\n");
            fs::remove(broken.path);
            fs::create_directory(broken.path);
            rejects([&] { library.save(broken, "must fail\n"); },
                    "failed write cannot report success");
            fs::remove(broken.path);
            recovery_note = library.create_note("Work", "Interrupted move", "durable source\n");
            const auto duplicate = recovery_note.path.parent_path() / "Duplicate.md";
            fs::copy_file(recovery_note.path, duplicate);
            rejects([&] { (void)library.load(duplicate); }, "duplicate identity rejected");
            fs::remove(duplicate);
        }
        // Reproduce interruption after the destination was durable but before source removal.
        // This uses the documented transaction format so recovery can be checked without
        // a timing-dependent process kill between filesystem operations.
        const auto transaction_dir = directory / ".notaker/recovery/move-interrupted";
        fs::create_directories(transaction_dir);
        const auto destination = directory / "Notebooks/Other" / recovery_note.path.filename();
        write(transaction_dir / "0.before", recovery_note.disk_content);
        write(transaction_dir / "0.after", recovery_note.disk_content);
        auto meta = nlohmann::json::parse(
            read(directory / ".notaker/metadata" / (recovery_note.id + ".json")));
        meta["path"] = destination.lexically_relative(directory).generic_string();
        const nlohmann::json record{
            {"source", recovery_note.path.lexically_relative(directory).generic_string()},
            {"destination", destination.lexically_relative(directory).generic_string()},
            {"before_file", "0.before"},
            {"after_file", "0.after"},
            {"metadata", meta}};
        write(transaction_dir / "transaction.json",
              nlohmann::json{{"version", 1}, {"changes", nlohmann::json::array({record})}}.dump());
        write(destination, recovery_note.disk_content);
        {
            Library reopened(directory);
            check(!reopened.list_notes().empty(), "library survives reopen");
            const auto custom_sources = reopened.list_notes("Work");
            check(std::any_of(
                      custom_sources.begin(), custom_sources.end(),
                      [](const auto& note) { return note.path.extension() == ".customlang"; }),
                  "arbitrary source extensions remain discoverable after restart");
            check(fs::exists(destination) && !fs::exists(recovery_note.path),
                  "interrupted move completes after restart");
            check(!fs::exists(transaction_dir), "completed move recovery staging removed");
            check(reopened.load(destination).id == recovery_note.id,
                  "move recovery preserves identity");
        }
        // Recovery refuses an unexpected external version and leaves staged originals intact.
        fs::create_directories(transaction_dir);
        write(transaction_dir / "0.before", recovery_note.disk_content);
        write(transaction_dir / "0.after", recovery_note.disk_content);
        write(transaction_dir / "transaction.json",
              nlohmann::json{{"version", 1}, {"changes", nlohmann::json::array({record})}}.dump());
        write(destination, "external after interruption\n");
        rejects([&] { Library reopened(directory); },
                "move recovery does not overwrite external edits");
        check(read(destination) == "external after interruption\n" &&
                  fs::exists(transaction_dir / "0.before"),
              "recovery conflict keeps both versions");
        fs::remove_all(directory);
        std::cout << "document/storage tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << " (fixtures " << directory << ")\n";
        return 1;
    }
}
