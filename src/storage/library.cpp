#include "notaker/library.hpp"
#include "library_readme.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <limits>
#include <md4c.h>
#include <nlohmann/json.hpp>
#include <random>
#include <set>
#include <sstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

#include "notaker/document.hpp"

namespace notaker {
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {
[[noreturn]] void io_error(const std::string& what) {
    throw std::system_error(errno, std::generic_category(), what);
}

std::array<std::uint64_t, 6> directory_stamp(const fs::path& path) {
    struct stat info{};
    if (::stat(path.c_str(), &info) < 0)
        io_error("Inspect metadata directory");
    return {static_cast<std::uint64_t>(info.st_dev),
            static_cast<std::uint64_t>(info.st_ino),
            static_cast<std::uint64_t>(info.st_mtim.tv_sec),
            static_cast<std::uint64_t>(info.st_mtim.tv_nsec),
            static_cast<std::uint64_t>(info.st_ctim.tv_sec),
            static_cast<std::uint64_t>(info.st_ctim.tv_nsec)};
}

void index_identity_maps(std::map<std::string, std::string>& paths,
                         std::map<std::string, std::string>& ids, const std::string& id,
                         const std::string& relative) {
    if (const auto old = ids.find(id); old != ids.end() && old->second != relative) {
        const auto path = paths.find(old->second);
        if (path != paths.end() && path->second == id)
            paths.erase(path);
    }
    if (const auto previous = paths.find(relative);
        previous != paths.end() && previous->second != id) {
        const auto old = ids.find(previous->second);
        if (old != ids.end() && old->second == relative)
            ids.erase(old);
    }
    paths[relative] = id;
    ids[id] = relative;
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot read " + path.string());
    std::ostringstream out;
    out << in.rdbuf();
    if (in.bad())
        throw std::runtime_error("Read failed: " + path.string());
    return out.str();
}

void sync_directory(const fs::path& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        io_error("Open directory " + path.string());
    const int result = ::fsync(fd);
    const int saved = errno;
    ::close(fd);
    if (result < 0) {
        errno = saved;
        io_error("Flush directory " + path.string());
    }
}

void durable_directories(const fs::path& directory) {
    std::vector<fs::path> missing;
    for (auto path = directory; !path.empty() && !fs::exists(path); path = path.parent_path())
        missing.push_back(path);
    for (auto it = missing.rbegin(); it != missing.rend(); ++it) {
        fs::create_directory(*it);
        sync_directory(it->parent_path());
    }
}

void atomic_write(const fs::path& path, std::string_view bytes, bool create_only = false) {
    durable_directories(path.parent_path());
    if (fs::is_symlink(fs::symlink_status(path)))
        throw std::runtime_error("Refusing to replace a symbolic link: " + path.string());
    const auto temp =
        path.parent_path() / ("." + path.filename().string() + ".tmp-" + Library::new_id());
    int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0)
        io_error("Create " + temp.string());
    try {
        struct stat info{};
        if (::stat(path.c_str(), &info) == 0 && ::fchmod(fd, info.st_mode & 0777) < 0)
            io_error("Preserve file mode");
        std::size_t offset = 0;
        while (offset < bytes.size()) {
            const auto n = ::write(fd, bytes.data() + offset, bytes.size() - offset);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                io_error("Write " + path.string());
            }
            if (n == 0)
                throw std::runtime_error("Short write: " + path.string());
            offset += static_cast<std::size_t>(n);
        }
        if (::fsync(fd) < 0)
            io_error("Flush " + path.string());
        const auto closed = ::close(fd);
        fd = -1;
        if (closed < 0)
            io_error("Close " + path.string());
        if (create_only) {
            // A hard link in the same directory publishes the complete file without ever
            // replacing an unexpectedly created destination.
            if (::link(temp.c_str(), path.c_str()) < 0)
                io_error("Create " + path.string());
            if (::unlink(temp.c_str()) < 0)
                io_error("Remove published temporary file");
        } else if (::rename(temp.c_str(), path.c_str()) < 0)
            io_error("Replace " + path.string());
        sync_directory(path.parent_path());
    } catch (...) {
        if (fd >= 0)
            ::close(fd);
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
}

void copy_attachment(const fs::path& path, std::uint64_t total, std::stop_token stop,
                     const ImportProgress& progress,
                     const std::function<std::size_t(char*, std::size_t)>& read_chunk,
                     const std::function<void()>& verify_writer) {
    auto cancelled = [&] {
        if (stop.stop_requested())
            throw CancelledError();
    };
    verify_writer();
    cancelled();
    const auto temp = path.parent_path() / ".importing";
    int fd = -1;
    bool temporary_created = false, published = false;
    try {
        durable_directories(path.parent_path());
        fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd < 0)
            io_error("Create imported attachment");
        temporary_created = true;
        if (progress)
            progress(0, total);
        std::array<char, 64 * 1024> buffer;
        std::uint64_t copied = 0;
        for (;;) {
            cancelled();
            const auto count = read_chunk(buffer.data(), buffer.size());
            if (count == 0)
                break;
            std::size_t offset = 0;
            while (offset < count) {
                cancelled();
                const auto written = ::write(fd, buffer.data() + offset, count - offset);
                if (written < 0) {
                    if (errno == EINTR)
                        continue;
                    io_error("Write imported attachment");
                }
                if (written == 0)
                    throw std::runtime_error("Short attachment write");
                offset += static_cast<std::size_t>(written);
            }
            copied += count;
            if (progress)
                progress(copied, total);
        }
        cancelled();
        if (::fsync(fd) < 0)
            io_error("Flush imported attachment");
        const auto closed = ::close(fd);
        fd = -1;
        if (closed < 0)
            io_error("Close imported attachment");
        cancelled();
        // Publication is the commit boundary: a cancellation after this point may
        // finish successfully, and no reader can observe a partial attachment.
        verify_writer();
        if (::link(temp.c_str(), path.c_str()) < 0)
            io_error("Publish imported attachment");
        published = true;
        if (::unlink(temp.c_str()) < 0)
            io_error("Remove imported temporary file");
        sync_directory(path.parent_path());
    } catch (...) {
        if (fd >= 0)
            ::close(fd);
        std::error_code ignored;
        if (temporary_created)
            fs::remove(temp, ignored);
        if (!published) {
            fs::remove(path.parent_path(), ignored);
            // Directory cleanup is best effort if the storage device has failed.
        }
        throw;
    }
}

std::string hash(std::string_view bytes) {
    std::uint64_t value = 14695981039346656037ULL;
    for (unsigned char c : bytes) {
        value ^= c;
        value *= 1099511628211ULL;
    }
    std::ostringstream out;
    out << "fnv1a64:" << std::hex << std::setw(16) << std::setfill('0') << value;
    return out.str();
}

std::string trim(std::string text) {
    const auto begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos)
        return {};
    return text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
}

std::string scalar(std::string value) {
    value = trim(std::move(value));
    if (!value.empty() && value.front() == '"') {
        try {
            return Json::parse(value).get<std::string>();
        } catch (...) {
            return value;
        }
    }
    if (value.size() > 1 && value.front() == '\'' && value.back() == '\'')
        return value.substr(1, value.size() - 2);
    return value;
}

std::map<std::string, std::string> fields(const std::string& front) {
    std::map<std::string, std::string> out;
    std::istringstream in(front);
    std::string line;
    while (std::getline(in, line)) {
        const auto colon = line.find(':');
        if (colon != std::string::npos && !line.empty() && line.front() != ' ' &&
            line.front() != '\t')
            out[trim(line.substr(0, colon))] = scalar(line.substr(colon + 1));
    }
    return out;
}

void parse_content(Note& note, const std::string& value) {
    note.front_matter.clear();
    note.body = value;
    if (!(value.starts_with("---\n") || value.starts_with("---\r\n")))
        return;
    std::size_t pos = value.find('\n') + 1;
    while (pos < value.size()) {
        const auto end = value.find('\n', pos);
        const auto line = std::string_view(value).substr(
            pos, end == std::string::npos ? value.size() - pos : end - pos);
        if (line == "---" || line == "---\r" || line == "..." || line == "...\r") {
            const auto body = end == std::string::npos ? value.size() : end + 1;
            note.front_matter = value.substr(0, body);
            note.body = value.substr(body);
            return;
        }
        if (end == std::string::npos)
            break;
        pos = end + 1;
    }
}

bool valid_id(std::string_view id) {
    return id.size() >= 8 && id.size() <= 80 &&
           std::all_of(id.begin(), id.end(),
                       [](unsigned char c) { return std::isalnum(c) || c == '-' || c == '_'; });
}

std::string filename(std::string_view title) {
    std::string name;
    for (unsigned char c : title) {
        if (c == '/' || c == '\\' || c < 32 || c == ':' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|')
            name += '-';
        else
            name += static_cast<char>(c);
    }
    name = trim(name);
    while (!name.empty() && (name.back() == '.' || name.back() == ' '))
        name.pop_back();
    if (name.empty() || name == "." || name == ".." || name.front() == '.')
        name = "Untitled";
    if (name.size() > 160) {
        name.resize(160);
        while (!Document::valid_utf8(name))
            name.pop_back();
    }
    // A long Linux filename can consist entirely of non-UTF-8 bytes. Trimming
    // must never turn its destination into the UUID directory itself.
    if (name.empty())
        name = "Untitled";
    return name;
}

void notebook_name(const std::string& name) {
    if (name.empty() || name == "." || name == ".." || name.front() == '.' ||
        name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
        name.find('\0') != std::string::npos || !Document::valid_utf8(name))
        throw std::invalid_argument("Notebook name must be a single non-hidden folder name");
    for (unsigned char c : name)
        if (c < 32)
            throw std::invalid_argument("Notebook name contains a control character");
}

void section_name(const std::string& notebook, const std::string& section) {
    notebook_name(notebook);
    if (section.empty())
        return;
    if (notebook == "Journal")
        throw std::invalid_argument("Journal does not have sections");
    const fs::path path(section);
    if (path.is_absolute() || path.generic_string() != section || section.back() == '/')
        throw std::invalid_argument("Section must be a relative folder path");
    for (const auto& part : path)
        notebook_name(part.string());
}

std::int64_t page_order(const Json& metadata) {
    const auto found = metadata.find("order");
    if (found == metadata.end())
        return 0;
    if (!found->is_number_integer() ||
        (found->is_number_unsigned() &&
         found->get<std::uint64_t>() >
             static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())))
        throw std::runtime_error("Invalid page ordering value");
    return found->get<std::int64_t>();
}

Json note_metadata(const Note& note, const fs::path& root, const fs::path& meta_path) {
    Json data = fs::exists(meta_path) ? Json::parse(read_file(meta_path)) : Json::object();
    data["id"] = note.id;
    data["title"] = note.title;
    if (note.automatic_title || data.contains("automatic_title"))
        data["automatic_title"] = note.automatic_title;
    data["kind"] = note.kind;
    data["created"] = note.created;
    data["modified"] = note.modified;
    data["path"] = note.path.lexically_relative(root).generic_string();
    data["managed_front_matter"] = note.managed_front_matter;
    // Do not add defaults while adopting an older library. Existing optional
    // fields (and unknown extension fields) retain their representation.
    if (!note.parent_id.empty() || data.contains("parent_id"))
        data["parent_id"] = note.parent_id;
    if (note.order != 0 || data.contains("order"))
        data["order"] = note.order;
    return data;
}

std::string url_path(const fs::path& path) {
    const auto raw = path.generic_string();
    std::ostringstream out;
    out << std::hex << std::uppercase;
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~')
            out << static_cast<char>(c);
        else
            out << '%' << std::setw(2) << std::setfill('0') << static_cast<unsigned>(c);
    }
    return out.str();
}

std::string decode_url_path(std::string_view value) {
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9')
                    return c - '0';
                if (c >= 'a' && c <= 'f')
                    return c - 'a' + 10;
                if (c >= 'A' && c <= 'F')
                    return c - 'A' + 10;
                return -1;
            };
            const auto a = hex(value[i + 1]), b = hex(value[i + 2]);
            if (a >= 0 && b >= 0) {
                out += static_cast<char>((a << 4) | b);
                i += 2;
                continue;
            }
        }
        out += value[i];
    }
    return out;
}

std::string relocate_links(const Note& note, const fs::path& destination,
                           const std::map<fs::path, fs::path>& moves) {
    if (note.path.extension() != ".md" && note.path.extension() != ".markdown")
        return note.body;

    struct Replacement {
        std::size_t offset, length;
        std::string value;
    };

    struct Context {
        const Note& note;
        const fs::path& destination;
        const std::map<fs::path, fs::path>& moves;
        std::map<std::size_t, Replacement> replacements;
        std::string error;
    } context{note, destination, moves, {}, {}};

    MD_PARSER parser{};
    parser.flags = MD_DIALECT_GITHUB;
    parser.enter_block = [](MD_BLOCKTYPE, void*, void*) { return 0; };
    parser.leave_block = parser.enter_block;
    parser.leave_span = [](MD_SPANTYPE, void*, void*) { return 0; };
    parser.text = [](MD_TEXTTYPE, const MD_CHAR*, MD_SIZE, void*) { return 0; };
    parser.enter_span = [](MD_SPANTYPE type, void* detail, void* user) {
        auto& c = *static_cast<Context*>(user);
        if (type != MD_SPAN_A && type != MD_SPAN_IMG)
            return 0;
        const auto attr = type == MD_SPAN_A ? static_cast<MD_SPAN_A_DETAIL*>(detail)->href
                                            : static_cast<MD_SPAN_IMG_DETAIL*>(detail)->src;
        std::string url(attr.text, attr.size);
        if (url.empty() || url[0] == '#' || url[0] == '/' || url.find(':') != std::string::npos)
            return 0;
        const auto tail = url.find_first_of("?#");
        const auto raw_path = url.substr(0, tail);
        auto target = (c.note.path.parent_path() / decode_url_path(raw_path)).lexically_normal();
        const auto moved = c.moves.find(target);
        if (c.note.path == c.destination && moved == c.moves.end())
            return 0;
        if (moved != c.moves.end())
            target = moved->second;
        const auto replacement = url_path(target.lexically_relative(c.destination.parent_path())) +
                                 (tail == std::string::npos ? "" : url.substr(tail));
        if (replacement == url)
            return 0;
        const auto ptr = reinterpret_cast<std::uintptr_t>(attr.text);
        const auto begin = reinterpret_cast<std::uintptr_t>(c.note.body.data());
        if (ptr < begin || ptr > begin + c.note.body.size() ||
            attr.size > begin + c.note.body.size() - ptr) {
            c.error =
                "Cannot safely relocate an escaped or multiline link destination; use a "
                "percent-encoded destination first";
            return 1;
        }
        if (raw_path.find('&') != std::string::npos && raw_path.find(';') != std::string::npos) {
            c.error =
                "Cannot safely relocate an entity-encoded destination; use a percent-encoded "
                "destination first";
            return 1;
        }
        const auto offset = static_cast<std::size_t>(ptr - begin);
        c.replacements[offset] = {offset, attr.size, replacement};
        return 0;
    };
    if (note.body.size() > std::numeric_limits<MD_SIZE>::max())
        throw std::runtime_error("Note too large to relocate links safely");
    if (md_parse(note.body.data(), static_cast<MD_SIZE>(note.body.size()), &parser, &context) != 0)
        throw std::runtime_error(context.error.empty() ? "Markdown parse failed during move"
                                                       : context.error);
    auto result = note.body;
    for (auto it = context.replacements.rbegin(); it != context.replacements.rend(); ++it)
        result.replace(it->second.offset, it->second.length, it->second.value);
    return result;
}

std::string relocate_links(const Note& note, const fs::path& destination,
                           const fs::path& moved_source, const fs::path& moved_destination) {
    return relocate_links(note, destination, {{moved_source, moved_destination}});
}

bool is_note(const fs::path& path) {
    const auto extension = path.extension().string();
    static const std::array extensions{
        ".md",   ".markdown", ".txt", ".cpp",  ".C",    ".H",    ".c",    ".h",   ".hpp", ".py",
        ".rs",   ".zig",      ".js",  ".json", ".yaml", ".yml",  ".toml", ".sh",  ".nix", ".css",
        ".html", ".sql",      ".go",  ".ts",   ".tsx",  ".jsx",  ".mjs",  ".cjs", ".mts", ".cts",
        ".cc",   ".cxx",      ".hh",  ".hxx",  ".lua",  ".bash", ".pyi"};
    return std::find(extensions.begin(), extensions.end(), extension) != extensions.end();
}
}  // namespace

std::string Library::timestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto time = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
    ::gmtime_r(&time, &utc);
    std::ostringstream out;
    out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S") << '.' << std::setw(3) << std::setfill('0')
        << std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() %
               1000
        << 'Z';
    return out.str();
}

std::string Library::new_id() {
    std::array<unsigned char, 16> bytes{};
    std::random_device random;
    for (auto& byte : bytes)
        byte = static_cast<unsigned char>(random());
    bytes[6] = static_cast<unsigned char>((bytes[6] & 15U) | 64U);
    bytes[8] = static_cast<unsigned char>((bytes[8] & 63U) | 128U);
    std::ostringstream out;
    out << std::hex << std::setfill('0');
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            out << '-';
        out << std::setw(2) << static_cast<unsigned>(bytes[i]);
    }
    return out.str();
}

Library::Library(fs::path root, bool acquire_lock) {
    fs::create_directories(root);
    root_ = fs::canonical(root);
    state_ = checked(root_ / ".notaker");
    // Validate before creating locks/layout or replaying recovery transactions. A
    // newer writer may use incompatible recovery and metadata representations.
    const auto manifest = checked(state_ / "library.json");
    if (fs::exists(manifest)) {
        const auto data = Json::parse(read_file(manifest));
        if (!data.is_object() || !data.contains("format_version") ||
            !data["format_version"].is_number_integer() || data["format_version"] != 1)
            throw std::runtime_error("Unsupported NoTaker library format version");
    }
    durable_directories(state_);
    if (acquire_lock) {
        lock_fd_ =
            ::open((state_ / "lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (lock_fd_ < 0)
            io_error("Open library lock");
        if (::flock(lock_fd_, LOCK_EX | LOCK_NB) < 0) {
            ::close(lock_fd_);
            lock_fd_ = -1;
            throw std::runtime_error("This library is already open in another NoTaker process");
        }
    }
    try {
        for (const auto& relative : {"Journal", "Notebooks", "attachments", ".notaker/metadata",
                                     ".notaker/history", ".notaker/recovery", ".notaker/trash"})
            durable_directories(checked(root_ / relative));
        if (!fs::exists(state_ / "library.json")) {
            // Seed documentation only on initialization. Any existing entry (including
            // a dangling symlink) belongs to the user and must not be followed/replaced.
            const auto readme = root_ / "README.md";
            if (!fs::exists(fs::symlink_status(readme)))
                atomic_write(readme, library_readme, true);
            atomic_write(
                state_ / "library.json",
                Json{{"format_version", 1}, {"id", new_id()}, {"created", timestamp()}}.dump(2) +
                    '\n');
        }
        // These rules belong to the library, never to its enclosing repository.
        // Existing user rules are authoritative and must not be overwritten.
        for (const auto& [relative, bytes] :
             std::initializer_list<std::pair<fs::path, std::string_view>>{
                 {".notaker/.gitignore",
                  "# Local process and recovery state\n/lock\n/ui.json\n/recovery/\n.*.tmp-*\n"},
                 {".notaker/history/.gitattributes",
                  "# Snapshot checksums require exact bytes\n* -text -filter -ident "
                  "-working-tree-encoding\n"},
                 {"attachments/.gitattributes",
                  "# Imported files retain their original bytes\n* -text -filter -ident "
                  "-working-tree-encoding\n"}}) {
            const auto path = checked(root_ / relative);
            if (!fs::exists(path))
                atomic_write(path, bytes, true);
        }
        recover_moves();
        const auto limits_path = checked(state_ / "history.json");
        if (fs::exists(limits_path)) {
            const auto limits = Json::parse(read_file(limits_path));
            for (const auto* key : {"max_revisions", "max_age_days"})
                if (!limits.contains(key) || !limits[key].is_number_unsigned() ||
                    limits[key].get<std::uint64_t>() > 100000)
                    throw std::runtime_error("Invalid history limits: " + limits_path.string());
            history_limits_ = {limits["max_revisions"].get<unsigned>(),
                               limits["max_age_days"].get<unsigned>()};
        }
    } catch (...) {
        if (lock_fd_ >= 0)
            ::close(lock_fd_);
        lock_fd_ = -1;
        throw;
    }
}

Library::~Library() {
    if (lock_fd_ >= 0)
        ::close(lock_fd_);
}

void Library::verify_writer_lock() const {
    if (lock_fd_ < 0)
        return;  // Explicit acquire_lock=false is reserved for coordinated callers/tests.
    struct stat held{}, current{};
    if (::fstat(lock_fd_, &held) < 0 || ::lstat((state_ / "lock").c_str(), &current) < 0 ||
        !S_ISREG(current.st_mode) || held.st_dev != current.st_dev || held.st_ino != current.st_ino)
        throw std::runtime_error(
            "Library lock changed externally; close and reopen NoTaker before saving");
}

fs::path Library::checked(const fs::path& input) const {
    const auto path = fs::weakly_canonical(input.is_absolute() ? input : root_ / input);
    auto a = root_.begin(), b = path.begin();
    for (; a != root_.end(); ++a, ++b)
        if (b == path.end() || *a != *b)
            throw std::invalid_argument("Path escapes the note library");
    // Refuse symlinks even if they currently resolve inside the library.
    fs::path walk = root_;
    for (const auto& part : (input.is_absolute() ? input.lexically_relative(root_) : input)) {
        walk /= part;
        if (fs::is_symlink(fs::symlink_status(walk)))
            throw std::invalid_argument("Library paths must not traverse symbolic links");
    }
    return path;
}

std::vector<std::string> Library::notebooks() const {
    std::lock_guard lock(mutex_);
    std::vector<std::string> result{"Journal"};
    for (const auto& entry : fs::directory_iterator(checked(root_ / "Notebooks")))
        if (entry.is_directory() && !entry.is_symlink() &&
            !entry.path().filename().string().starts_with('.'))
            result.push_back(entry.path().filename().string());
    std::sort(result.begin() + 1, result.end());
    return result;
}

void Library::create_notebook(const std::string& name) {
    std::lock_guard lock(mutex_);
    verify_writer_lock();
    notebook_name(name);
    if (name == "Journal")
        return;
    durable_directories(checked(root_ / "Notebooks" / name));
    const auto marker = checked(root_ / "Notebooks" / name / ".notaker-notebook.json");
    if (!fs::exists(marker))
        atomic_write(marker, "{\"version\": 1}\n", true);
    sync_directory(root_ / "Notebooks");
}

std::vector<std::string> Library::notebook_order() const {
    std::lock_guard lock(mutex_);
    const auto path = checked(state_ / "notebooks.json");
    const auto legacy = checked(state_ / "ui.json");
    if (!fs::exists(path) && !fs::exists(legacy))
        return {};
    const auto data = Json::parse(read_file(fs::exists(path) ? path : legacy));
    if (fs::exists(path) && data.value("version", 0) != 1)
        throw std::runtime_error("Unsupported notebook order format");
    const auto key = fs::exists(path) ? "order" : "notebook_order";
    std::vector<std::string> result;
    for (const auto& item : data.value(key, Json::array())) {
        const auto name = item.get<std::string>();
        notebook_name(name);
        if (std::find(result.begin(), result.end(), name) == result.end())
            result.push_back(name);
    }
    return result;
}

void Library::set_notebook_order(const std::vector<std::string>& order) {
    std::lock_guard lock(mutex_);
    verify_writer_lock();
    std::set<std::string> seen;
    for (const auto& name : order) {
        notebook_name(name);
        if (!seen.insert(name).second)
            throw std::invalid_argument("Duplicate notebook in ordering");
    }
    const auto path = checked(state_ / "notebooks.json");
    Json data = fs::exists(path) ? Json::parse(read_file(path)) : Json{{"version", 1}};
    if (data.value("version", 0) != 1)
        throw std::runtime_error("Unsupported notebook order format");
    data["order"] = order;
    if (!fs::exists(path) || Json::parse(read_file(path)) != data)
        atomic_write(path, data.dump(2) + '\n');
}

std::vector<std::string> Library::sections(const std::string& notebook) const {
    std::lock_guard lock(mutex_);
    notebook_name(notebook);
    std::vector<std::string> result{std::string{}};
    if (notebook == "Journal")
        return result;
    const auto base = checked(root_ / "Notebooks" / notebook);
    if (!fs::exists(base))
        return result;
    for (auto iter = fs::recursive_directory_iterator(base);
         iter != fs::recursive_directory_iterator{}; ++iter) {
        if (iter->is_symlink() || iter->path().filename().string().starts_with('.')) {
            if (iter->is_directory())
                iter.disable_recursion_pending();
            continue;
        }
        if (iter->is_directory())
            result.push_back(iter->path().lexically_relative(base).generic_string());
    }
    std::sort(result.begin(), result.end());
    return result;
}

void Library::create_section(const std::string& notebook, const std::string& section) {
    std::lock_guard lock(mutex_);
    verify_writer_lock();
    section_name(notebook, section);
    create_notebook(notebook);
    if (section.empty())
        return;
    const auto dir = checked(root_ / "Notebooks" / notebook / section);
    durable_directories(dir);
    const auto marker = checked(dir / ".notaker-section.json");
    if (!fs::exists(marker))
        atomic_write(marker, "{\"version\": 1}\n", true);
}

void Library::ensure_metadata() {
    const auto stamp = directory_stamp(state_ / "metadata");
    if (metadata_loaded_ && stamp == metadata_stamp_)
        return;
    std::map<std::string, std::string> paths, ids;
    for (const auto& entry : fs::directory_iterator(state_ / "metadata")) {
        if (!entry.is_regular_file() || entry.is_symlink() || entry.path().extension() != ".json")
            continue;
        const auto data = Json::parse(read_file(entry.path()));
        const auto id = data.value("id", "");
        if (valid_id(id))
            index_identity_maps(paths, ids, id, data.value("path", ""));
    }
    if (directory_stamp(state_ / "metadata") != stamp)
        throw std::runtime_error("Document metadata changed during discovery; retry loading");
    path_ids_ = std::move(paths);
    id_paths_ = std::move(ids);
    metadata_stamp_ = stamp;
    metadata_loaded_ = true;
}

bool Library::disk_matches(const Note& note) {
    ensure_metadata();
    const auto known = path_ids_.find(note.path.lexically_relative(root_).generic_string());
    const auto meta_path = checked(state_ / "metadata" / (note.id + ".json"));
    if (fs::exists(meta_path)) {
        const auto meta = Json::parse(read_file(meta_path));
        if (meta.value("parent_id", "") != note.parent_id ||
            page_order(meta) != note.order)
            return false;
    } else if (!note.parent_id.empty() || note.order != 0)
        return false;
    return (known == path_ids_.end() || known->second == note.id) && fs::exists(note.path) &&
           read_file(note.path) == note.disk_content;
}

void Library::index_identity(const std::string& id, const std::string& relative) {
    // A moved document has one former path, so updating its identity is logarithmic,
    // rather than walking every note for every file encountered during discovery.
    index_identity_maps(path_ids_, id_paths_, id, relative);
}

void Library::metadata(const Note& note) {
    verify_writer_lock();
    ensure_metadata();
    if (!valid_id(note.id))
        throw std::invalid_argument("Invalid document identity");
    const auto relative = checked(note.path).lexically_relative(root_).generic_string();
    const auto meta_path = checked(state_ / "metadata" / (note.id + ".json"));
    const auto data = note_metadata(note, root_, meta_path);
    const auto encoded = data.dump(2) + '\n';
    // Git may convert JSON line endings. Equivalent sidecars need no rewrite.
    if (!fs::exists(meta_path) || Json::parse(read_file(meta_path)) != data)
        atomic_write(meta_path, encoded);
    index_identity(note.id, relative);
    metadata_stamp_ = directory_stamp(state_ / "metadata");
}

Note Library::load(const fs::path& input) {
    std::lock_guard lock(mutex_);
    ensure_metadata();
    Note note;
    note.path = checked(input);
    const auto relative = note.path.lexically_relative(root_);
    auto it = relative.begin();
    if (it == relative.end() || (*it != "Journal" && *it != "Notebooks"))
        throw std::invalid_argument("Notes must live in Journal or Notebooks");
    note.notebook = *it == "Journal" ? "Journal" : (++it != relative.end() ? it->string() : "");
    if (note.notebook != "Journal") {
        const auto section = note.path.parent_path().lexically_relative(root_ / "Notebooks" /
                                                                        note.notebook);
        note.section = section == "." ? "" : section.generic_string();
    }
    note.kind = note.notebook == "Journal" ? "journal" : "note";
    note.disk_content = read_file(note.path);
    if (!Document::valid_utf8(note.disk_content) ||
        note.disk_content.find('\0') != std::string::npos)
        throw std::runtime_error("Note is not UTF-8 text: " + note.path.string());
    const auto extension = note.path.extension();
    if (extension == ".md" || extension == ".markdown")
        parse_content(note, note.disk_content);
    else
        note.body = note.disk_content;
    const auto front = fields(note.front_matter);
    auto value = [&](const std::string& key) {
        const auto f = front.find(key);
        return f == front.end() ? std::string{} : f->second;
    };
    note.id = value("id");
    note.title = value("title");
    note.created = value("created");
    note.modified = value("modified");
    note.managed_front_matter = valid_id(note.id) && !note.title.empty() && !note.created.empty() &&
                                !note.modified.empty() &&
                                (value("kind") == "journal" || value("kind") == "note");
    if (!valid_id(note.id)) {
        const auto known = path_ids_.find(relative.generic_string());
        note.id = known == path_ids_.end() ? new_id() : known->second;
    }
    const auto meta_path = checked(state_ / "metadata" / (note.id + ".json"));
    if (fs::exists(meta_path)) {
        const auto meta = Json::parse(read_file(meta_path));
        const auto known_path = checked(root_ / meta.value("path", ""));
        if (known_path != note.path && fs::exists(known_path))
            throw std::runtime_error("Duplicate document identity: " + note.id);
        if (note.title.empty())
            note.title = meta.value("title", "");
        if (note.created.empty())
            note.created = meta.value("created", "");
        if (note.modified.empty())
            note.modified = meta.value("modified", "");
        note.managed_front_matter = meta.value("managed_front_matter", false);
        note.automatic_title = meta.value("automatic_title", false);
        // An externally edited title is an explicit choice too.
        if (note.title != meta.value("title", note.title))
            note.automatic_title = false;
        note.parent_id = meta.value("parent_id", "");
        note.order = page_order(meta);
        if (!note.parent_id.empty() && !valid_id(note.parent_id))
            throw std::runtime_error("Invalid parent page identity");
    }
    if (note.managed_front_matter) {
        std::istringstream header(note.front_matter);
        std::string line;
        while (std::getline(header, line)) {
            if (line.starts_with('"') || line.starts_with('\'') || line.starts_with('?')) {
                note.managed_front_matter = false;
                break;
            }
            const auto colon = line.find(':');
            if (colon == std::string::npos)
                continue;
            const auto key = line.substr(0, colon), raw = trim(line.substr(colon + 1));
            if ((key == "id" || key == "title" || key == "kind" || key == "created" ||
                 key == "modified") &&
                !raw.empty() && (raw[0] == '|' || raw[0] == '>')) {
                note.managed_front_matter = false;
                break;
            }
        }
    }
    if (note.title.empty())
        note.title = note.path.stem().string();
    if (note.created.empty())
        note.created = timestamp();
    if (note.modified.empty())
        note.modified = note.created;
    metadata(note);
    return note;
}

std::vector<Note> Library::list_notes(const std::string& notebook, std::stop_token stop) {
    // root_ is immutable; iteration and results are local to this call. Each load()
    // protects sidecar adoption and identity maps, but release that lock between
    // files so discovery cannot hold up an unrelated save for the whole library.
    // Concurrent filesystem moves/deletes can throw; callers retry the snapshot.
    if (stop.stop_requested())
        throw std::runtime_error("Library discovery cancelled");
    if (!notebook.empty())
        notebook_name(notebook);
    std::vector<Note> notes;
    std::vector<fs::path> bases;
    if (notebook.empty() || notebook == "Journal")
        bases.push_back(root_ / "Journal");
    if (notebook.empty())
        bases.push_back(root_ / "Notebooks");
    else if (notebook != "Journal")
        bases.push_back(root_ / "Notebooks" / notebook);
    for (const auto& base : bases) {
        if (!fs::exists(checked(base)))
            continue;
        for (auto iter = fs::recursive_directory_iterator(base);
             iter != fs::recursive_directory_iterator{}; ++iter) {
            if (stop.stop_requested())
                throw std::runtime_error("Library discovery cancelled");
            if (iter->is_symlink() || iter->path().filename().string().starts_with('.')) {
                if (iter->is_directory())
                    iter.disable_recursion_pending();
                continue;
            }
            if (iter->is_regular_file()) {
                bool recognized = is_note(iter->path());
                if (!recognized) {
                    // Explicitly created source files may use any extension.
                    // Keep discovering them without treating attachments as notes.
                    std::lock_guard lock(mutex_);
                    ensure_metadata();
                    recognized =
                        path_ids_.contains(iter->path().lexically_relative(root_).generic_string());
                }
                if (recognized)
                    notes.push_back(load(iter->path()));
            }
        }
    }
    std::sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) {
        return a.modified != b.modified ? a.modified > b.modified : a.path < b.path;
    });
    return notes;
}

std::string Library::serialize(const Note& note, const std::string& body) const {
    if (!note.managed_front_matter)
        return note.front_matter + body;
    const auto newline = note.front_matter.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    const std::map<std::string, std::string> managed{{"id", note.id},
                                                     {"title", note.title},
                                                     {"kind", note.kind},
                                                     {"created", note.created},
                                                     {"modified", note.modified}};
    std::string header = "---" + std::string(newline);
    std::istringstream in(note.front_matter);
    std::string line;
    // Keep all unowned fields exactly as text (including multiline values).
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line == "---" || line == "...")
            continue;
        const auto colon = line.find(':');
        if (colon != std::string::npos && managed.contains(line.substr(0, colon)))
            continue;
        header += line + newline;
    }
    for (const auto& [key, value] : managed)
        header += key + ": " + Json(value).dump() + newline;
    header += "---" + std::string(newline);
    return header + body;
}

Note Library::create_note(const std::string& notebook, const std::string& title,
                          const std::string& body, const std::string& section,
                          const std::string& parent_id, bool automatic_title) {
    std::lock_guard lock(mutex_);
    section_name(notebook, section);
    if (!Document::valid_utf8(body) || body.find('\0') != std::string::npos)
        throw std::invalid_argument("Note body must be UTF-8 text without NUL bytes");
    Note note;
    note.id = new_id();
    note.automatic_title = automatic_title;
    note.title = automatic_title ? first_line_title(body) : title.empty() ? "Untitled" : title;
    note.notebook = notebook;
    note.section = section;
    note.parent_id = parent_id;
    validate_parent(note, parent_id);
    note.order = notebook == "Journal" ? 0 : next_page_order(note);
    create_section(notebook, section);
    note.created = note.modified = timestamp();
    note.kind = notebook == "Journal" ? "journal" : "note";
    note.managed_front_matter = true;
    if (notebook == "Journal") {
        auto name = note.created.substr(0, 19);
        std::replace(name.begin(), name.end(), ':', '-');
        note.path = root_ / "Journal" / note.created.substr(0, 4) / note.created.substr(5, 2) /
                    (name + "-" + note.id.substr(0, 8) + ".md");
    } else
        note.path = root_ / "Notebooks" / notebook / section / (filename(note.title) + ".md");
    note.path = checked(note.path);
    if (fs::exists(note.path))
        note.path = note.path.parent_path() /
                    (note.path.stem().string() + "-" + note.id.substr(0, 8) + ".md");
    const auto raw = serialize(note, body);
    atomic_write(note.path, raw, true);
    note.disk_content = raw;
    parse_content(note, raw);
    metadata(note);
    snapshot(note, raw, "created");
    return note;
}

Note Library::create_source(const std::string& notebook, const std::string& name,
                            const std::string& body, const std::string& section) {
    std::lock_guard lock(mutex_);
    if (notebook == "Journal")
        throw std::invalid_argument("Source files belong in a notebook, not Journal");
    notebook_name(name);
    const fs::path file(name);
    if (file.extension().string().size() < 2 || file.extension() == ".md" ||
        file.extension() == ".markdown")
        throw std::invalid_argument(
            "Choose a source or plain text extension, such as .cpp, .py or .txt");
    if (!Document::valid_utf8(body) || body.find('\0') != std::string::npos)
        throw std::invalid_argument("Source must be UTF-8 text without NUL bytes");
    create_section(notebook, section);
    Note note;
    note.id = new_id();
    note.title = name;
    note.kind = "note";
    note.notebook = notebook;
    note.section = section;
    note.order = next_page_order(note);
    note.created = note.modified = timestamp();
    note.body = body;
    note.disk_content = body;
    note.path = checked(root_ / "Notebooks" / notebook / section / file);
    if (fs::exists(note.path))
        note.path = note.path.parent_path() /
                    (file.stem().string() + "-" + note.id.substr(0, 8) + file.extension().string());
    atomic_write(note.path, body, true);
    metadata(note);
    snapshot(note, body, "created");
    return note;
}

void Library::validate_parent(const Note& note, const std::string& parent_id) {
    if (parent_id.empty())
        return;
    if (note.notebook == "Journal")
        throw std::invalid_argument("Journal entries cannot be subpages");
    if (!valid_id(parent_id))
        throw std::invalid_argument("Invalid parent page identity");
    ensure_metadata();
    std::set<std::string> seen{note.id};
    auto current = parent_id;
    while (!current.empty()) {
        if (!seen.insert(current).second)
            throw std::invalid_argument("A page cannot be nested inside itself or its subpages");
        const auto found = id_paths_.find(current);
        if (found == id_paths_.end() || !fs::exists(checked(found->second)))
            throw std::invalid_argument("Parent page no longer exists");
        const auto parent = load(found->second);
        if (parent.notebook != note.notebook || parent.section != note.section)
            throw std::invalid_argument("Parent page must be in the same notebook and section");
        current = parent.parent_id;
    }
}

std::int64_t Library::next_page_order(const Note& note) {
    std::int64_t maximum{};
    for (const auto& sibling : list_notes(note.notebook))
        if (sibling.section == note.section && sibling.parent_id == note.parent_id)
            maximum = std::max(maximum, sibling.order);
    if (maximum > std::numeric_limits<std::int64_t>::max() - 1024)
        throw std::runtime_error("Page ordering is exhausted; reorder existing pages first");
    return maximum + 1024;
}

void Library::set_page_hierarchy(Note& note, const std::string& parent_id, std::int64_t order) {
    std::lock_guard lock(mutex_);
    verify_writer_lock();
    if (note.notebook == "Journal")
        throw std::invalid_argument("Journal entries use chronological ordering");
    if (!disk_matches(note))
        throw std::runtime_error("Page changed externally; reload before organising");
    validate_parent(note, parent_id);
    Note next = note;
    next.parent_id = parent_id;
    next.order = order;
    metadata(next);
    note = std::move(next);
}

void Library::snapshot(const Note& note, const std::string& bytes, const std::string& reason) {
    verify_writer_lock();
    const auto revisions = history(note);
    if (!revisions.empty() && revisions.front().content_hash == hash(bytes)) {
        prune_history(note);
        return;
    }
    auto now = timestamp();
    std::string id = now;
    std::replace(id.begin(), id.end(), ':', '-');
    id += "-" + new_id();
    const auto dir = checked(state_ / "history" / note.id);
    durable_directories(dir);
    const auto path = checked(dir / (id + note.path.extension().string()));
    atomic_write(path, bytes, true);
    Json data{{"id", id},
              {"document_id", note.id},
              {"timestamp", now},
              {"reason", reason},
              {"path", path.filename().string()},
              {"source_path", note.path.lexically_relative(root_).generic_string()},
              {"content_hash", hash(bytes)},
              {"previous_revision", revisions.empty() ? "" : revisions.front().id},
              {"sequence", revisions.empty() ? 1 : revisions.front().sequence + 1}};
    atomic_write(dir / (id + ".revision.json"), data.dump(2) + '\n');
    prune_history(note);
}

HistoryLimits Library::history_limits() const {
    std::lock_guard lock(mutex_);
    return history_limits_;
}

void Library::set_history_limits(HistoryLimits limits) {
    std::lock_guard lock(mutex_);
    verify_writer_lock();
    if (limits.max_revisions > 100000 || limits.max_age_days > 100000)
        throw std::invalid_argument("History limits must be between 0 and 100000");
    atomic_write(
        checked(state_ / "history.json"),
        Json{{"max_revisions", limits.max_revisions}, {"max_age_days", limits.max_age_days}}.dump(
            2) +
            '\n');
    history_limits_ = limits;
}

void Library::prune_history(const Note& note) {
    if (!history_limits_.max_revisions && !history_limits_.max_age_days)
        return;
    const auto revisions = history(note);
    const auto cutoff =
        std::chrono::system_clock::now() - std::chrono::hours(24LL * history_limits_.max_age_days);
    for (std::size_t i = 1; i < revisions.size(); ++i) {
        const auto& revision = revisions[i];
        bool expired = false;
        if (history_limits_.max_age_days) {
            std::tm parsed{};
            std::istringstream input(revision.timestamp);
            input >> std::get_time(&parsed, "%Y-%m-%dT%H:%M:%S");
            if (!input.fail())
                expired = std::chrono::system_clock::from_time_t(timegm(&parsed)) < cutoff;
        }
        if (!expired && (!history_limits_.max_revisions || i < history_limits_.max_revisions))
            continue;
        const auto dir = checked(state_ / "history" / note.id);
        // Remove the index first, so an interrupted cleanup never leaves a visible
        // revision pointing at deleted bytes. Unindexed bytes are harmless.
        fs::remove(checked(dir / (revision.id + ".revision.json")));
        sync_directory(dir);
        fs::remove(checked(revision.path));
    }
}

void Library::copy_library(const fs::path& destination) {
    std::lock_guard lock(mutex_);
    verify_writer_lock();
    const auto target = fs::weakly_canonical(fs::absolute(destination));
    const auto relative = target.lexically_relative(root_);
    if (target == root_ || (!relative.empty() && *relative.begin() != ".."))
        throw std::invalid_argument("Choose a folder outside the current library");
    if (fs::exists(target) && (!fs::is_directory(target) || !fs::is_empty(target)))
        throw std::invalid_argument("The destination must be a new or empty folder");
    durable_directories(target.parent_path());
    const auto staging = target.parent_path() / (".notaker-move-" + new_id());
    try {
        durable_directories(staging);
        fs::permissions(staging, fs::perms::owner_all);
        std::vector<std::pair<fs::path, fs::perms>> directory_modes{
            {staging, fs::status(root_).permissions()}};
        for (const auto& entry : fs::recursive_directory_iterator(root_)) {
            const auto relative_path = entry.path().lexically_relative(root_);
            if (relative_path == ".notaker/lock")
                continue;
            const auto to = staging / relative_path;
            if (entry.is_symlink())
                throw std::runtime_error("Cannot transfer a library containing symbolic links: " +
                                         relative_path.string());
            if (entry.is_directory()) {
                durable_directories(to);
                directory_modes.emplace_back(to, entry.status().permissions());
            } else if (entry.is_regular_file()) {
                fs::copy_file(entry.path(), to);
                const int fd = ::open(to.c_str(), O_RDONLY | O_CLOEXEC);
                if (fd < 0)
                    io_error("Open transferred file");
                const auto flushed = ::fsync(fd);
                const auto error = errno;
                ::close(fd);
                if (flushed < 0) {
                    errno = error;
                    io_error("Flush transferred file");
                }
                sync_directory(to.parent_path());
            } else
                throw std::runtime_error("Cannot transfer special file: " + relative_path.string());
        }
        for (auto it = directory_modes.rbegin(); it != directory_modes.rend(); ++it) {
            fs::permissions(it->first, it->second);
            sync_directory(it->first);
        }
        // rename replaces only an empty directory; a concurrent nonempty target is rejected.
        fs::rename(staging, target);
        sync_directory(target.parent_path());
    } catch (...) {
        std::error_code ignored;
        fs::remove_all(staging, ignored);
        throw;
    }
}

void Library::save(Note& note, const std::string& body, const std::string& reason) {
    std::lock_guard lock(mutex_);
    verify_writer_lock();
    note.path = checked(note.path);
    if (!Document::valid_utf8(body) || body.find('\0') != std::string::npos)
        throw std::invalid_argument("Note body must be UTF-8 text without NUL bytes");
    if (!disk_matches(note)) {
        const auto path =
            checked(state_ / "recovery" /
                    (note.id + "-conflict-" + new_id() + note.path.extension().string()));
        atomic_write(path, serialize(note, body));
        throw ConflictError(
            "Note changed outside NoTaker; your edits are preserved at " + path.string(), path);
    }
    if (body == note.body && reason == "autosave")
        return;
    Note next = note;
    next.modified = timestamp();
    next.body = body;
    if (next.automatic_title)
        next.title = first_line_title(body);
    const auto bytes = serialize(next, body);
    atomic_write(
        checked(state_ / "recovery" / (note.id + "-previous" + note.path.extension().string())),
        note.disk_content);
    if (reason != "autosave")
        snapshot(note, note.disk_content, "before " + reason);
    atomic_write(note.path, bytes);
    next.disk_content = bytes;
    if (!next.front_matter.empty() || next.managed_front_matter)
        parse_content(next, bytes);
    note = std::move(next);
    metadata(note);
    if (reason != "autosave")
        snapshot(note, bytes, reason);
}

void Library::checkpoint(const Note& note, const std::string& reason) {
    std::lock_guard lock(mutex_);
    verify_writer_lock();
    if (!disk_matches(note))
        throw std::runtime_error(
            "Note identity or content changed externally; reload before checkpointing");
    snapshot(note, note.disk_content, reason);
}

std::vector<Revision> Library::history(const Note& note) const {
    std::lock_guard lock(mutex_);
    if (!valid_id(note.id))
        throw std::invalid_argument("Invalid document identity");
    const auto dir = checked(state_ / "history" / note.id);
    std::vector<Revision> result;
    if (!fs::exists(dir))
        return result;
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (!entry.is_regular_file() || entry.is_symlink() ||
            !entry.path().filename().string().ends_with(".revision.json"))
            continue;
        const auto data = Json::parse(read_file(entry.path()));
        if (data.at("id").get<std::string>() + ".revision.json" != entry.path().filename().string())
            throw std::runtime_error("Invalid history revision identity");
        auto path = checked(dir / data.at("path").get<std::string>());
        if (path.parent_path() != dir)
            throw std::runtime_error("Invalid history snapshot path");
        result.push_back({data.at("id"), data.at("timestamp"), data.at("reason"),
                          data.at("content_hash"), path, data.value("sequence", std::uint64_t{0}),
                          data.value("source_path", "")});
    }
    std::sort(result.begin(), result.end(), [](const Revision& a, const Revision& b) {
        return a.sequence != b.sequence     ? a.sequence > b.sequence
               : a.timestamp != b.timestamp ? a.timestamp > b.timestamp
                                            : a.id > b.id;
    });
    return result;
}

std::string Library::revision_body(const Note& note, const Revision& revision) const {
    std::lock_guard lock(mutex_);
    const auto path = checked(revision.path);
    if (path.parent_path() != checked(state_ / "history" / note.id))
        throw std::invalid_argument("Revision belongs to another document");
    const auto bytes = read_file(path);
    if (hash(bytes) != revision.content_hash)
        throw std::runtime_error("History snapshot checksum mismatch");
    Note old;
    if (note.path.extension() == ".md" || note.path.extension() == ".markdown")
        parse_content(old, bytes);
    else
        old.body = bytes;
    old.path = revision.source_path.empty() ? checked(note.path) : checked(revision.source_path);
    // Snapshot bytes remain immutable; interpret their relative destinations from
    // the captured location before restoring into a note moved to another book.
    return relocate_links(old, checked(note.path), old.path, checked(note.path));
}

void Library::restore(Note& note, const Revision& revision) {
    std::lock_guard lock(mutex_);
    save(note, revision_body(note, revision), "restore " + revision.id);
}

fs::path Library::trash(const Note& note) {
    std::lock_guard lock(mutex_);
    verify_writer_lock();
    const auto path = checked(note.path);
    if (!disk_matches(note))
        throw std::runtime_error("Note changed externally; reload before deleting");
    snapshot(note, note.disk_content, "before trash");
    const auto dir = checked(state_ / "trash" / (note.id + "-" + new_id()));
    durable_directories(dir);
    atomic_write(dir / "metadata.json",
                 Json{{"source_path", path.lexically_relative(root_).generic_string()},
                      {"id", note.id},
                      {"timestamp", timestamp()}}
                         .dump(2) +
                     '\n');
    fs::rename(path, dir / path.filename());
    sync_directory(path.parent_path());
    sync_directory(dir);
    return dir / path.filename();
}

std::string Library::import_attachment(const Note& note, const fs::path& file, std::stop_token stop,
                                       ImportProgress progress) {
    if (stop.stop_requested())
        throw CancelledError();
    const auto parent = checked(note.path).parent_path();
    // Attachment directories are unique and do not touch the identity maps. Copying
    // outside mutex_ lets unrelated saves/discovery progress during a large import.
    int source = ::open(file.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (source < 0)
        io_error("Open attachment source");
    try {
        struct stat info{};
        if (::fstat(source, &info) < 0)
            io_error("Inspect attachment source");
        if (!S_ISREG(info.st_mode))
            throw std::invalid_argument("Attachment must be a regular file");
        const auto path =
            checked(root_ / "attachments" / new_id() / filename(file.filename().string()));
        copy_attachment(
            path, static_cast<std::uint64_t>(info.st_size), stop, progress,
            [&](char* data, std::size_t size) {
                ssize_t count;
                do {
                    count = ::read(source, data, size);
                } while (count < 0 && errno == EINTR);
                if (count < 0)
                    io_error("Read attachment source");
                return static_cast<std::size_t>(count);
            },
            [this] { verify_writer_lock(); });
        const auto relative = url_path(path.lexically_relative(parent));
        ::close(source);
        source = -1;
        return relative;
    } catch (...) {
        if (source >= 0)
            ::close(source);
        throw;
    }
}

std::string Library::import_bytes(const Note& note, const std::string& name, std::string_view bytes,
                                  std::stop_token stop, ImportProgress progress) {
    if (stop.stop_requested())
        throw CancelledError();
    const auto parent = checked(note.path).parent_path();
    const auto path = checked(root_ / "attachments" / new_id() / filename(name));
    std::size_t offset = 0;
    copy_attachment(
        path, bytes.size(), stop, progress,
        [&](char* data, std::size_t size) {
            const auto count = std::min(size, bytes.size() - offset);
            if (count)
                std::memcpy(data, bytes.data() + offset, count);
            offset += count;
            return count;
        },
        [this] { verify_writer_lock(); });
    return url_path(path.lexically_relative(parent));
}

fs::path Library::preserve_recovery(const Note& note, const std::string& body) {
    std::lock_guard lock(mutex_);
    verify_writer_lock();
    if (!Document::valid_utf8(body))
        throw std::invalid_argument("Recovery body is not UTF-8");
    const auto path = checked(state_ / "recovery" /
                              ((valid_id(note.id) ? note.id : new_id()) + "-local-" + new_id() +
                               note.path.extension().string()));
    atomic_write(path, serialize(note, body));
    return path;
}

std::vector<fs::path> Library::recovery_files() const {
    std::lock_guard lock(mutex_);
    std::vector<fs::path> result;
    for (const auto& entry : fs::directory_iterator(checked(state_ / "recovery")))
        if (entry.is_regular_file() && !entry.is_symlink())
            result.push_back(entry.path());
    std::sort(result.begin(), result.end());
    return result;
}

void Library::rename(Note& note, const std::string& title) {
    std::lock_guard lock(mutex_);
    if (title.empty())
        throw std::invalid_argument("Title must not be empty");
    const auto old = note.title;
    const auto automatic = note.automatic_title;
    note.title = title;
    note.automatic_title = false;
    try {
        save(note, note.body, "rename");
    } catch (...) {
        note.title = old;
        note.automatic_title = automatic;
        throw;
    }
}

void Library::recover_moves() {
    verify_writer_lock();
    const auto recovery = checked(state_ / "recovery");
    for (const auto& entry : fs::directory_iterator(recovery)) {
        if (!entry.is_directory() || entry.is_symlink() ||
            !entry.path().filename().string().starts_with("move-"))
            continue;
        const auto manifest = checked(entry.path() / "transaction.json");
        if (!fs::exists(manifest))
            continue;  // Staging never reached the commit-ready boundary.
        const auto transaction = Json::parse(read_file(manifest));

        struct Change {
            fs::path source, destination;
            std::string before, after;
            Json metadata, metadata_before;
        };

        std::vector<Change> changes;
        for (const auto& record : transaction.at("changes")) {
            const auto before_file =
                checked(entry.path() / record.at("before_file").get<std::string>());
            const auto after_file =
                checked(entry.path() / record.at("after_file").get<std::string>());
            if (before_file.parent_path() != entry.path() ||
                after_file.parent_path() != entry.path())
                throw std::runtime_error("Invalid move recovery file");
            Change change{checked(record.at("source").get<std::string>()),
                          checked(record.at("destination").get<std::string>()),
                          read_file(before_file), read_file(after_file), record.at("metadata"),
                          record.value("metadata_before", Json{})};
            if (!change.metadata_before.is_null()) {
                const auto id = change.metadata.at("id").get<std::string>();
                if (!valid_id(id))
                    throw std::runtime_error("Invalid recovered document identity");
                const auto path = checked(state_ / "metadata" / (id + ".json"));
                const auto current = fs::exists(path) ? Json::parse(read_file(path)) : Json{};
                if (current != change.metadata_before && current != change.metadata)
                    throw std::runtime_error(
                        "Move recovery conflicts with external page metadata; originals are "
                        "preserved in " + entry.path().string());
            }
            if (fs::exists(change.source)) {
                const auto actual = read_file(change.source);
                if (actual != change.before &&
                    !(change.source == change.destination && actual == change.after))
                    throw std::runtime_error(
                        "Move recovery conflicts with external edits; originals are preserved in " +
                        entry.path().string());
            } else if (change.source == change.destination || !fs::exists(change.destination)) {
                throw std::runtime_error(
                    "Move recovery source was removed externally; originals are preserved in " +
                    entry.path().string());
            }
            if (fs::exists(change.destination)) {
                const auto actual = read_file(change.destination);
                if (actual != change.after &&
                    !(change.source == change.destination && actual == change.before))
                    throw std::runtime_error(
                        "Move destination changed externally; originals are preserved in " +
                        entry.path().string());
            }
            changes.push_back(std::move(change));
        }
        // All documents have been checked before any writes. Recovery can repeat these steps.
        for (const auto& change : changes) {
            if (fs::exists(change.destination)) {
                const auto actual = read_file(change.destination);
                if (actual == change.after)
                    continue;
                if (change.source != change.destination || actual != change.before)
                    throw std::runtime_error("Destination changed during move recovery");
            } else if (change.source == change.destination)
                throw std::runtime_error("Linked note was removed during move recovery");
            atomic_write(change.destination, change.after);
        }
        for (const auto& change : changes) {
            if (change.source != change.destination && fs::exists(change.source)) {
                if (read_file(change.source) != change.before)
                    throw std::runtime_error("Source changed during move recovery");
                fs::remove(change.source);
                sync_directory(change.source.parent_path());
            }
            const auto id = change.metadata.at("id").get<std::string>();
            if (!valid_id(id))
                throw std::runtime_error("Invalid recovered document identity");
            atomic_write(checked(state_ / "metadata" / (id + ".json")),
                         change.metadata.dump(2) + '\n');
            index_identity(id, change.destination.lexically_relative(root_).generic_string());
        }
        fs::remove_all(entry.path());
        sync_directory(recovery);
    }
}

void Library::move(Note& note, const std::string& notebook, const std::string& section) {
    std::lock_guard lock(mutex_);
    verify_writer_lock();
    section_name(notebook, section);
    if (note.notebook == notebook && note.section == section)
        return;
    if (!disk_matches(note))
        throw std::runtime_error("Note changed externally; reload before moving");
    const auto notes = list_notes();
    std::set<std::string> subtree{note.id};
    bool added = true;
    while (added) {
        added = false;
        for (const auto& other : notes)
            if (other.notebook == note.notebook && other.section == note.section &&
                subtree.contains(other.parent_id))
                added = subtree.insert(other.id).second || added;
    }
    if (notebook == "Journal" && subtree.size() > 1)
        throw std::invalid_argument("Promote subpages before moving their parent to Journal");
    std::map<fs::path, fs::path> moves;
    for (const auto& other : notes) {
        if (!subtree.contains(other.id))
            continue;
        const auto date = other.created.size() >= 7 ? other.created : timestamp();
        const auto destination = checked(
            notebook == "Journal" ? root_ / "Journal" / date.substr(0, 4) / date.substr(5, 2) /
                                        other.path.filename()
                                  : root_ / "Notebooks" / notebook / section / other.path.filename());
        if (fs::exists(destination))
            throw std::runtime_error("Destination already exists");
        moves.emplace(other.path, destination);
    }
    if (!moves.contains(checked(note.path)))
        throw std::runtime_error("Source note is missing from the library");
    create_section(notebook, section);

    struct Pending {
        Note before, after;
    };

    std::vector<Pending> pending;
    for (const auto& other : notes) {
        const auto moved = moves.find(other.path);
        const auto target = moved == moves.end() ? other.path : moved->second;
        const auto body = relocate_links(other, target, moves);
        if (moved == moves.end() && body == other.body)
            continue;
        Note updated = other;
        updated.path = target;
        updated.body = body;
        updated.modified = timestamp();
        if (moved != moves.end()) {
            updated.notebook = notebook;
            updated.section = section;
            updated.kind = notebook == "Journal" ? "journal" : "note";
            if (other.id == note.id) {
                updated.parent_id.clear();
                updated.order = notebook == "Journal" ? 0 : next_page_order(updated);
            }
        }
        updated.disk_content = serialize(updated, body);
        if (!updated.front_matter.empty() || updated.managed_front_matter)
            parse_content(updated, updated.disk_content);
        pending.push_back({other, std::move(updated)});
    }
    if (pending.empty())
        throw std::runtime_error("Source note is missing from the library");
    for (const auto& change : pending) {
        if (!disk_matches(change.before))
            throw std::runtime_error("A linked note changed during move preparation");
        snapshot(change.before, change.before.disk_content, "before move");
    }
    const auto dir = checked(state_ / "recovery" / ("move-" + new_id()));
    durable_directories(dir);
    Json transaction{{"version", 1}, {"changes", Json::array()}};
    for (std::size_t i = 0; i < pending.size(); ++i) {
        const auto& change = pending[i];
        const auto& next = change.after;
        const auto before = std::to_string(i) + ".before", after = std::to_string(i) + ".after";
        atomic_write(dir / before, change.before.disk_content);
        atomic_write(dir / after, next.disk_content);
        const auto meta = note_metadata(next, root_,
                                        checked(state_ / "metadata" / (next.id + ".json")));
        transaction["changes"].push_back(
            {{"source", change.before.path.lexically_relative(root_).generic_string()},
             {"destination", next.path.lexically_relative(root_).generic_string()},
             {"before_file", before},
             {"after_file", after},
             {"metadata_before", Json::parse(read_file(
                                     checked(state_ / "metadata" / (next.id + ".json"))))},
             {"metadata", meta}});
    }
    atomic_write(dir / "transaction.json", transaction.dump(2) + '\n');
    recover_moves();
    for (const auto& change : pending) {
        snapshot(change.after, change.after.disk_content, "move");
        if (change.after.id == note.id)
            note = change.after;
    }
}
}  // namespace notaker
