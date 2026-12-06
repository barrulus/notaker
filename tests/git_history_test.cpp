#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <notaker/library.hpp>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace notaker;

void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

std::string read(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

void write(const fs::path& path, std::string_view bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(stream), "fixture write");
}

std::map<std::string, std::string> contents(const fs::path& root) {
    std::map<std::string, std::string> files;
    for (const auto& entry : fs::recursive_directory_iterator(root))
        if (entry.is_regular_file())
            files[entry.path().lexically_relative(root).generic_string()] = read(entry.path());
    return files;
}

std::string git(const fs::path& root, std::initializer_list<std::string> args) {
    std::vector<std::string> strings{NOTAKER_TEST_GIT,
                                     "-C",
                                     root.string(),
                                     "-c",
                                     "user.name=NoTaker Test",
                                     "-c",
                                     "user.email=test@example.invalid",
                                     "-c",
                                     "commit.gpgsign=false",
                                     "-c",
                                     "core.hooksPath=/dev/null"};
    strings.insert(strings.end(), args);
    std::vector<char*> argv;
    for (auto& item : strings)
        argv.push_back(item.data());
    argv.push_back(nullptr);
    int output[2];
    require(::pipe(output) == 0, "Git output pipe");
    const auto child = ::fork();
    require(child >= 0, "fork Git");
    if (child == 0) {
        ::close(output[0]);
        ::dup2(output[1], STDOUT_FILENO);
        ::close(output[1]);
        ::setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
        ::setenv("GIT_CONFIG_SYSTEM", "/dev/null", 1);
        ::unsetenv("GIT_DIR");
        ::unsetenv("GIT_WORK_TREE");
        ::unsetenv("GIT_INDEX_FILE");
        ::execv(argv[0], argv.data());
        ::_exit(127);
    }
    ::close(output[1]);
    std::string text;
    char buffer[4096];
    ssize_t count;
    while ((count = ::read(output[0], buffer, sizeof buffer)) > 0)
        text.append(buffer, static_cast<std::size_t>(count));
    ::close(output[0]);
    int status = 0;
    require(::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
            "Git command failed");
    return text;
}

void commit(const fs::path& root, const std::string& message) {
    git(root, {"add", "."});
    git(root, {"commit", "-qm", message});
}

template <class Action>
void rejects(Action action, const char* message) {
    bool rejected = false;
    try {
        action();
    } catch (const std::exception&) {
        rejected = true;
    }
    require(rejected, message);
}

int main() {
    const auto fixture =
        fs::temp_directory_path() / ("notaker-git-history-" + std::to_string(::getpid()));
    try {
        fs::create_directories(fixture);
        const auto root = fixture / "original";
        fs::create_directory(root);
        git(root, {"init", "-q", "-b", "main"});
        write(root / ".gitignore", "user-local-only\n");
        const std::string root_attributes =
            "* text=auto ident\n*.custom -text\n"
            "/.notaker/history/** working-tree-encoding=UTF-16LE\n"
            "/attachments/** working-tree-encoding=UTF-16LE\n";
        write(root / ".gitattributes", root_attributes);
        Note note, source, section_parent, section_child;
        std::string attachment;
        {
            Library library(root);
            note = library.create_note("Work", "Notes", "initial\n");
            source = library.create_source("Work", "code.cpp", "same\n");
            library.create_section("Work", "Projects/Empty");
            section_parent = library.create_note("Work", "Project", "overview\n", "Projects");
            section_child = library.create_note("Work", "Details", "details\n", "Projects",
                                                section_parent.id);
            library.set_page_hierarchy(section_child, section_parent.id, -1024);
            library.set_notebook_order({"Work", "Journal"});
            attachment = library.import_bytes(note, "text.txt", "exact\r\nbytes\n$Id$\n");
            library.save(note, "[asset](" + attachment + ")\n", "save");
            write(root / ".notaker/ui.json", "{}\n");
            (void)library.preserve_recovery(note, "local recovery\n");
        }
        const auto note_path = note.path.lexically_relative(root);
        const auto source_path = source.path.lexically_relative(root);
        require(read(root / ".gitignore") == "user-local-only\n" &&
                    read(root / ".gitattributes") == root_attributes,
                "library never overwrites root Git rules");
        commit(root, "initial library");
        require(git(root, {"ls-files", ".notaker/lock", ".notaker/ui.json", ".notaker/recovery"})
                    .empty(),
                "process-local files are ignored by default");
        const auto history = contents(root / ".notaker/history");
        const auto attachments = contents(root / "attachments");
        require(git(root, {"check-attr", "working-tree-encoding", "--",
                           ".notaker/history/" + history.rbegin()->first})
                            .find("working-tree-encoding: unset") != std::string::npos &&
                    git(root, {"check-attr", "working-tree-encoding", "--",
                               (note_path.parent_path() / attachment).lexically_normal().string()})
                            .find("working-tree-encoding: unset") != std::string::npos,
                "app-owned attributes disable inherited encoding conversion");
        const auto clone = fixture / "clone";
        git(fixture, {"clone", "-q", root.string(), clone.string()});
        const auto original_git = contents(clone / ".git");
        {
            Library library(clone);
            auto copied = library.load(note_path);
            auto code = library.load(source_path);
            require(copied.id == note.id && copied.body == note.body && code.id == source.id &&
                        code.body == source.body,
                    "clone preserves Markdown and source identities and contents");
            for (const auto& revision : library.history(copied))
                (void)library.revision_body(copied, revision);
            require(library.history(code).size() == 1 &&
                        library.revision_body(code, library.history(code).front()) == "same\n",
                    "cloned source history is intact");
            require(fs::exists((copied.path.parent_path() / attachment).lexically_normal()),
                    "relative attachment link resolves in clone");
            const auto child = library.load(section_child.path.lexically_relative(root));
            require(child.parent_id == section_parent.id && child.order == -1024 &&
                        child.section == "Projects",
                    "cloned sections retain stable nested page identities and order");
            const auto sections = library.sections("Work");
            require(std::find(sections.begin(), sections.end(), "Projects/Empty") != sections.end(),
                    "empty section survives a Git clone");
            require(library.notebook_order() == std::vector<std::string>{"Work", "Journal"},
                    "notebook order survives a clone without local ui.json");
            (void)library.list_notes();
        }
        require(contents(clone / ".git") == original_git,
                "Library reads never mutate Git internals");
        require(git(clone, {"status", "--porcelain"}).empty(),
                "opening a committed clone leaves Git clean");

        // Git's text checkout conversion must not invalidate checksummed snapshots.
        const auto crlf = fixture / "crlf";
        git(fixture, {"-c", "core.autocrlf=true", "clone", "-q", root.string(), crlf.string()});
        git(crlf, {"config", "core.autocrlf", "true"});
        require(contents(crlf / ".notaker/history") == history &&
                    contents(crlf / "attachments") == attachments,
                "Git attributes preserve history and attachment bytes with autocrlf enabled");
        const auto metadata_before = contents(crlf / ".notaker/metadata");
        {
            Library library(crlf);
            auto copied = library.load(note_path);
            for (const auto& revision : library.history(copied))
                (void)library.revision_body(copied, revision);
            (void)library.load(source_path);
        }
        require(contents(crlf / ".notaker/metadata") == metadata_before &&
                    git(crlf, {"status", "--porcelain"}).empty(),
                "equivalent CRLF sidecars are not rewritten on opening");

        git(root, {"switch", "-qc", "replacement"});
        fs::remove(root / source_path);
        fs::remove(root / ".notaker/metadata" / (source.id + ".json"));
        std::string replacement_id;
        {
            Library library(root);
            replacement_id = library.create_source("Work", "code.cpp", "same\n").id;
        }
        commit(root, "replace identity with identical source bytes");
        git(root, {"switch", "-q", "main"});
        {
            Library library(root);
            auto stale = library.load(source_path);
            require(stale.id == source.id, "original branch identity");
            git(root, {"switch", "-q", "replacement"});
            const auto git_before = contents(root / ".git");
            bool conflict = false;
            try {
                library.save(stale, "local pending changes\n", "save");
            } catch (const ConflictError& error) {
                conflict = read(error.recovery_path) == "local pending changes\n";
            }
            require(conflict && read(root / source_path) == "same\n" &&
                        !fs::exists(root / ".notaker/metadata" / (source.id + ".json")),
                    "identity-only checkout preserves stale edits without reviving old identity");
            rejects([&] { library.checkpoint(stale); },
                    "stale checkpoint cannot append history to another branch identity");
            auto current = library.load(source_path);
            require(current.id == replacement_id && library.history(current).size() == 1,
                    "live checkout reload selects current sidecar and history despite same bytes");
            require(contents(root / ".git") == git_before &&
                        git(root, {"status", "--porcelain"}).empty(),
                    "live branch reload neither mutates Git nor dirties tracked data");
            git(root, {"switch", "-q", "main"});
            require(library.load(source_path).id == source.id,
                    "switching back restores the original identity in the same Library");
        }

        // Independently committed snapshots have UUID names. Merge both histories
        // while explicitly resolving the mutable current-file/sidecar choice.
        git(root, {"switch", "-qc", "left"});
        std::string left_revision;
        {
            Library library(root);
            auto code = library.load(source_path);
            library.save(code, "left\n", "save");
            left_revision = library.history(code).front().id;
        }
        commit(root, "left history");
        git(root, {"switch", "-q", "main"});
        git(root, {"switch", "-qc", "right"});
        std::string right_revision;
        {
            Library library(root);
            auto code = library.load(source_path);
            library.save(code, "right\n", "save");
            right_revision = library.history(code).front().id;
        }
        commit(root, "right history");
        git(root, {"merge", "-q", "--no-edit", "-X", "ours", "left"});
        {
            Library library(root);
            auto code = library.load(source_path);
            bool left = false, right = false;
            std::uint64_t largest = 0;
            for (const auto& revision : library.history(code)) {
                const auto body = library.revision_body(code, revision);
                left |= revision.id == left_revision && body == "left\n";
                right |= revision.id == right_revision && body == "right\n";
                largest = std::max(largest, revision.sequence);
            }
            require(left && right, "merged branch histories preserve both immutable snapshots");
            library.save(code, "after merge\n", "save");
            require(library.history(code).front().sequence > largest,
                    "new revision follows all merged sequence values");
            library.restore(code, library.history(code).back());
            require(code.body == "same\n", "old revision remains restorable after merge");
        }

        // A checkout of an accidentally tracked lock can replace its inode. Never
        // silently reacquire it while another writer might hold the new lock.
        const auto lock_root = fixture / "lock-replaced";
        {
            Library library(lock_root);
            auto code = library.create_source("Work", "code.py", "old\n");
            fs::rename(lock_root / ".notaker/lock", lock_root / ".notaker/old-lock");
            write(lock_root / ".notaker/lock", "");
            Library other(lock_root);
            const auto before = contents(lock_root);
            rejects([&] { library.save(code, "wrong writer\n", "save"); },
                    "replaced writer lock refuses save");
            rejects([&] { library.create_notebook("Wrong Writer"); },
                    "replaced writer lock refuses notebook creation");
            rejects([&] { (void)library.import_bytes(code, "x.txt", "wrong writer"); },
                    "replaced writer lock refuses attachment publication");
            require(contents(lock_root) == before, "rejected old writer creates no files");
        }
        const auto importing = fixture / "import-lock-replaced";
        {
            Library library(importing);
            auto code = library.create_source("Work", "code.py", "old\n");
            const auto before = contents(importing / "attachments");
            bool replaced = false;
            rejects(
                [&] {
                    (void)library.import_bytes(code, "large.txt", std::string(128 * 1024, 'x'), {},
                                               [&](auto copied, auto) {
                                                   if (!copied || replaced)
                                                       return;
                                                   replaced = true;
                                                   fs::rename(importing / ".notaker/lock",
                                                              importing / ".notaker/old-lock");
                                                   write(importing / ".notaker/lock", "");
                                               });
                },
                "lock replacement during copying prevents attachment publication");
            require(replaced && contents(importing / "attachments") == before,
                    "interrupted writer leaves no partial or published attachment");
        }
        // Existing app-local rules are user-owned too, even when incomplete.
        const auto custom = fixture / "custom-rules";
        write(custom / ".notaker/.gitignore", "custom-ignore\n");
        write(custom / ".notaker/history/.gitattributes", "custom-history\n");
        write(custom / "attachments/.gitattributes", "custom-attachments\n");
        {
            Library library(custom);
        }
        require(read(custom / ".notaker/.gitignore") == "custom-ignore\n" &&
                    read(custom / ".notaker/history/.gitattributes") == "custom-history\n" &&
                    read(custom / "attachments/.gitattributes") == "custom-attachments\n",
                "existing local Git support files are never overwritten");
        fs::remove_all(fixture);
        std::cout << "Git clone, conversion, live checkout, merge and writer-lock tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << " (fixtures " << fixture << ")\n";
        return 1;
    }
}
