#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace notaker {
// Automatic titles follow the complete first line, including later corrections.
inline std::string first_line_title(std::string_view body) {
    auto first = body.substr(0, body.find_first_of("\r\n"));
    return first.empty() ? "Untitled" : std::string(first);
}

struct Note {
    std::string id, title, kind, notebook, created, modified;
    // Sections are notebook-relative directories. Parent IDs and sibling order are
    // portable content metadata; Journal remains a chronological, flat collection.
    std::string section, parent_id;
    std::int64_t order{};
    std::filesystem::path path;  // absolute
    std::string body;
    // Save guards and preserved front matter; applications should not modify these.
    std::string disk_content, front_matter;
    bool managed_front_matter{};
    bool automatic_title{};
};

struct Revision {
    std::string id, timestamp, reason, content_hash;
    std::filesystem::path path;
    std::uint64_t sequence{};
    std::filesystem::path source_path;  // library-relative location when captured
};

struct HistoryLimits {
    unsigned max_revisions{};  // Per note; 0 means unlimited.
    unsigned max_age_days{};   // 0 means unlimited. Always retain the newest revision.
    bool operator==(const HistoryLimits&) const = default;
};

class ConflictError : public std::runtime_error {
public:
    ConflictError(const std::string& message, std::filesystem::path recovery)
        : std::runtime_error(message), recovery_path(std::move(recovery)) {}

    std::filesystem::path recovery_path;
};

class CancelledError : public std::runtime_error {
public:
    CancelledError() : std::runtime_error("Attachment import cancelled") {}
};

using ImportProgress = std::function<void(std::uint64_t copied, std::uint64_t total)>;

class Library {
public:
    explicit Library(std::filesystem::path root, bool acquire_lock = true);
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }

    [[nodiscard]] std::vector<std::string> notebooks() const;  // includes Journal
    void create_notebook(const std::string& name);
    [[nodiscard]] std::vector<std::string> notebook_order() const;
    void set_notebook_order(const std::vector<std::string>& order);
    [[nodiscard]] std::vector<std::string> sections(const std::string& notebook) const;
    void create_section(const std::string& notebook, const std::string& section);
    // Loads lock individually, allowing saves between files. The returned collection
    // is not a transaction snapshot; callers must discard it after concurrent writes.
    // Concurrent filesystem removals may throw and should trigger a discovery retry.
    [[nodiscard]] std::vector<Note> list_notes(const std::string& notebook = {},
                                               std::stop_token stop = {});
    [[nodiscard]] Note load(const std::filesystem::path& path);
    [[nodiscard]] Note create_note(const std::string& notebook, const std::string& title,
                                   const std::string& body = {}, const std::string& section = {},
                                   const std::string& parent_id = {}, bool automatic_title = false);
    [[nodiscard]] Note create_source(const std::string& notebook, const std::string& filename,
                                     const std::string& body = {}, const std::string& section = {});
    void set_page_hierarchy(Note& note, const std::string& parent_id, std::int64_t order);
    void save(Note& note, const std::string& body, const std::string& reason = "autosave");
    [[nodiscard]] std::vector<Revision> history(const Note& note) const;
    void checkpoint(const Note& note, const std::string& reason = "save");
    [[nodiscard]] HistoryLimits history_limits() const;
    // Persists limits atomically. Pruning runs when a note next creates a checkpoint.
    void set_history_limits(HistoryLimits);
    // Copies the entire library to a new/empty destination, keeping this library as a backup.
    // Holds the writer lock throughout; does not merge or overwrite another library.
    void copy_library(const std::filesystem::path& destination);
    [[nodiscard]] std::string revision_body(const Note& note, const Revision& revision) const;
    void restore(Note& note, const Revision& revision);
    void rename(Note& note, const std::string& title);
    // Moves the complete subtree and rewrites incoming/outgoing local links.
    void move(Note& note, const std::string& notebook, const std::string& section = {});
    [[nodiscard]] std::filesystem::path trash(const Note& note);
    // Returned path is percent-encoded, relative to the note, ready for Markdown links.
    [[nodiscard]] std::string import_attachment(const Note& note, const std::filesystem::path& file,
                                                std::stop_token stop = {},
                                                ImportProgress progress = {});
    [[nodiscard]] std::string import_bytes(const Note& note, const std::string& name,
                                           std::string_view bytes, std::stop_token stop = {},
                                           ImportProgress progress = {});
    [[nodiscard]] std::vector<std::filesystem::path> recovery_files() const;
    [[nodiscard]] std::filesystem::path preserve_recovery(const Note& note,
                                                          const std::string& body);
    [[nodiscard]] static std::string timestamp();
    [[nodiscard]] static std::string new_id();

private:
    std::filesystem::path root_, state_;
    int lock_fd_{-1};
    mutable std::recursive_mutex mutex_;
    bool metadata_loaded_{};
    HistoryLimits history_limits_;
    std::array<std::uint64_t, 6> metadata_stamp_{};
    std::map<std::string, std::string> path_ids_;
    std::map<std::string, std::string> id_paths_;
    void index_identity(const std::string& id, const std::string& relative);
    std::filesystem::path checked(const std::filesystem::path& path) const;
    void metadata(const Note& note);
    void ensure_metadata();
    void verify_writer_lock() const;
    bool disk_matches(const Note& note);
    void validate_parent(const Note& note, const std::string& parent_id);
    [[nodiscard]] std::int64_t next_page_order(const Note& note);
    std::string serialize(const Note& note, const std::string& body) const;
    void snapshot(const Note& note, const std::string& bytes, const std::string& reason);
    void prune_history(const Note& note);
    void recover_moves();
};
}  // namespace notaker
