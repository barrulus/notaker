#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <notaker/library.hpp>
#include <stdexcept>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace notaker;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void write(const fs::path& path, std::string_view bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(out), "fixture write failed");
}

template <class F>
void rejects(F&& action, const char* message) {
    bool rejected = false;
    try {
        action();
    } catch (const std::exception&) {
        rejected = true;
    }
    require(rejected, message);
}

std::map<std::string, std::string> contents(const fs::path& root) {
    std::map<std::string, std::string> result;
    for (const auto& entry : fs::recursive_directory_iterator(root))
        result[entry.path().lexically_relative(root).string()] =
            entry.is_regular_file() ? read(entry.path()) : "directory";
    return result;
}

int main() {
    const auto root =
        fs::temp_directory_path() / ("notaker-storage-faults-" + std::to_string(::getpid()));
    try {
        fs::remove_all(root);
        const auto library_root = root / "original";
        std::string source_bytes(256 * 1024, '\0');
        for (std::size_t i = 0; i < source_bytes.size(); ++i)
            source_bytes[i] = static_cast<char>(i % 251);
        const auto source = root / "source.bin";
        write(source, source_bytes);
        Note note, markdown;
        std::string attachment;
        {
            Library library(library_root);
            note = library.create_source("Work", "code.cpp", "initial\n");
            markdown = library.create_note("Work", "Journal-like", "A body\n");
            library.checkpoint(note, "initial");
            const auto before = contents(library_root / "attachments");
            std::stop_source stopped;
            stopped.request_stop();
            bool cancelled = false;
            try {
                (void)library.import_attachment(note, source, stopped.get_token());
            } catch (const CancelledError&) {
                cancelled = true;
            }
            require(cancelled && contents(library_root / "attachments") == before,
                    "pre-cancelled import creates no files");
            for (bool from_file : {true, false}) {
                std::stop_source stop;
                std::uint64_t observed = 0;
                auto progress = [&](std::uint64_t copied, std::uint64_t total) {
                    require(total == source_bytes.size() && copied >= observed,
                            "progress reports stable total and monotonic bytes");
                    observed = copied;
                    if (copied > 0)
                        stop.request_stop();
                };
                cancelled = false;
                try {
                    if (from_file)
                        (void)library.import_attachment(note, source, stop.get_token(), progress);
                    else
                        (void)library.import_bytes(note, "clipboard.bin", source_bytes,
                                                   stop.get_token(), progress);
                } catch (const CancelledError&) {
                    cancelled = true;
                }
                require(cancelled && observed == 65536 &&
                            contents(library_root / "attachments") == before &&
                            read(source) == source_bytes,
                        "mid-copy cancellation removes partial destination and preserves source");
            }
            // A callback failure has the same cleanup guarantee as a failed filesystem write.
            rejects(
                [&] {
                    (void)library.import_attachment(note, source, {}, [](auto copied, auto) {
                        if (copied)
                            throw std::runtime_error("simulated progress sink failure");
                    });
                },
                "progress failure propagates");
            require(contents(library_root / "attachments") == before,
                    "callback failure leaves no partial attachment");
            auto child = ::fork();
            require(child >= 0, "fork attachment failure");
            if (child == 0) {
                std::signal(SIGXFSZ, SIG_IGN);
                const rlimit limit{32768, 32768};
                if (::setrlimit(RLIMIT_FSIZE, &limit) != 0)
                    ::_exit(2);
                try {
                    (void)library.import_attachment(note, source);
                    ::_exit(1);
                } catch (const std::exception&) {
                    ::_exit(0);
                }
            }
            int status = 0;
            require(::waitpid(child, &status, 0) == child && WIFEXITED(status) &&
                        WEXITSTATUS(status) == 0,
                    "file-size exhaustion fails the attachment write");
            require(
                contents(library_root / "attachments") == before && read(source) == source_bytes,
                "failed partial attachment write leaves no published file or changed source");
            attachment = library.import_attachment(note, source);
            require(read((note.path.parent_path() / attachment).lexically_normal()) == source_bytes,
                    "successful chunked copy preserves every binary byte");
            const auto unusual = library.import_bytes(note, std::string(200, '\xff'), source_bytes);
            const auto unusual_path = (note.path.parent_path() / unusual).lexically_normal();
            require(unusual_path.filename() == "Untitled" &&
                        unusual_path.parent_path().parent_path() == library_root / "attachments" &&
                        read(unusual_path) == source_bytes,
                    "non-UTF8 long filename retains a file inside its unique attachment directory");
            fs::permissions(note.path,
                            fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read);
            library.save(note, "saved\n");
            require((fs::status(note.path).permissions() & fs::perms::mask) ==
                        (fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read),
                    "atomic replacement preserves note file permissions");
            if (::geteuid() != 0) {
                const auto parent = note.path.parent_path();
                const auto permissions = fs::status(parent).permissions();
                fs::permissions(parent, fs::perms::owner_read | fs::perms::owner_exec);
                bool failed = false;
                try {
                    library.save(note, "permission denied\n");
                } catch (const std::exception&) {
                    failed = true;
                }
                fs::permissions(parent, permissions);
                require(failed && read(note.path) == "saved\n" && note.body == "saved\n",
                        "permission failure preserves disk and in-memory save baseline");
            }
            // Default SIGXFSZ terminates the writer inside its temporary-file write,
            // without executing catch cleanup; this is a deterministic interrupted save.
            child = ::fork();
            require(child >= 0, "fork interrupted writer");
            if (child == 0) {
                std::signal(SIGXFSZ, SIG_DFL);
                const rlimit core_limit{0, 0}, file_limit{128, 128};
                if (::setrlimit(RLIMIT_CORE, &core_limit) || ::setrlimit(RLIMIT_FSIZE, &file_limit))
                    ::_exit(2);
                library.save(note, std::string(1024 * 1024, 'x'));
                ::_exit(1);
            }
            require(::waitpid(child, &status, 0) == child && WIFSIGNALED(status) &&
                        WTERMSIG(status) == SIGXFSZ,
                    "writer terminated inside a partial write");
            require(read(note.path) == "saved\n", "interrupted save keeps previous durable file");
        }
        const auto manifest = library_root / ".notaker/library.json";
        const auto original_manifest = read(manifest);
        // Version 1 plus an unknown extension is forward-compatible without rewriting it.
        const auto extended_manifest = std::string("{\"format_version\":1,\"future_extension\":") +
                                       "{\"preserve\":[1,2,3]}}\n";
        write(manifest, extended_manifest);
        {
            Library reopened(library_root);
            require(reopened.load(note.path).body == "saved\n", "reopen ignores interrupted temp");
            require(reopened.load(note.path).id == note.id && read(manifest) == extended_manifest,
                    "supported format and unknown manifest fields survive reopen unchanged");
        }
        for (const auto version : {"{\"format_version\":2}", "{\"format_version\":0}",
                                   "{\"format_version\":\"1\"}", "{}", "broken json"}) {
            write(manifest, version);
            const auto before = contents(library_root);
            rejects([&] { Library unsupported(library_root); }, "unsupported format rejected");
            require(contents(library_root) == before,
                    "unsupported format open makes no filesystem changes");
        }
        write(manifest, original_manifest);
        const auto relocated_root = root / "relocated";
        const auto note_relative = note.path.lexically_relative(library_root);
        const auto markdown_relative = markdown.path.lexically_relative(library_root);
        fs::rename(library_root, relocated_root);
        {
            Library relocated(relocated_root);
            auto loaded = relocated.load(note_relative);
            require(loaded.id == note.id && loaded.body == "saved\n" &&
                        relocated.load(markdown_relative).id == markdown.id,
                    "relocation preserves source and Markdown identities and content");
            require(
                read((loaded.path.parent_path() / attachment).lexically_normal()) == source_bytes,
                "relative attachment links survive library relocation");
            const auto revisions = relocated.history(loaded);
            require(!revisions.empty() &&
                        relocated.revision_body(loaded, revisions.back()) == "initial\n",
                    "history and checksums survive library relocation");
            relocated.save(loaded, "after relocation\n");
        }
        {
            Library reopened(relocated_root);
            require(reopened.load(note_relative).body == "after relocation\n",
                    "relocated library remains writable and reopenable");
        }
        fs::remove_all(root);
        std::cout << "storage fault, cancellation and format tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << " (fixtures " << root << ")\n";
        return 1;
    }
}
