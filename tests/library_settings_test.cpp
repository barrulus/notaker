#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <notaker/library.hpp>
#include <stdexcept>
#include <unistd.h>

using namespace notaker;
namespace fs = std::filesystem;
using Json = nlohmann::json;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class F>
void rejects(F action) {
    bool rejected{};
    try {
        action();
    } catch (const std::exception&) {
        rejected = true;
    }
    require(rejected, "Unsafe operation accepted");
}

int main() {
    const auto root = fs::temp_directory_path() / ("notaker-settings-" + Library::new_id());
    try {
        Note note;
        {
            Library library(root / "source");
            note = library.create_note("Work", "Keep this", "zero");
            for (int i = 0; i < 6; ++i)
                library.save(note, std::to_string(i), "save");
            const auto before = library.history(note);
            require(before.size() > 3, "Unlimited history is the default");
            library.set_history_limits({3, 0});
            require(library.history(note).size() == before.size(),
                    "Changing a limit does not immediately delete revisions");
            library.checkpoint(note);
            auto kept = library.history(note);
            require(kept.size() == 3 && kept.front().id == before.front().id,
                    "Checkpoint enforces count and retains newest");
            require(library.revision_body(note, kept.front()) == note.body,
                    "Retained snapshot checksum and content are intact");
            for (std::size_t i = 3; i < before.size(); ++i)
                require(!fs::exists(before[i].path), "Expired bytes are removed");
            library.set_history_limits({0, 7});
            for (std::size_t i = 1; i < kept.size(); ++i) {
                auto meta = kept[i].path.parent_path() / (kept[i].id + ".revision.json");
                std::ifstream input(meta);
                auto json = Json::parse(input);
                input.close();
                json["timestamp"] = "2000-01-01T00:00:00Z";
                std::ofstream(meta) << json;
            }
            library.checkpoint(note);
            require(library.history(note).size() == 1,
                    "Age limit removes old revisions but keeps the newest");
            library.set_history_limits({1, 0});
            library.save(note, "newest", "save");
            require(library.history(note).size() == 1 &&
                        library.revision_body(note, library.history(note).front()) == "newest",
                    "Limit of one retains the new revision");
            const auto attachment = library.import_bytes(note, "file.txt", "attachment bytes");
            rejects([&] { library.copy_library(root / "source" / "nested"); });
            fs::create_directories(root / "occupied");
            std::ofstream(root / "occupied" / "valuable") << "keep";
            rejects([&] { library.copy_library(root / "occupied"); });
            fs::permissions(root / "source", fs::perms::owner_all);
            library.copy_library(root / "moved");
            require(fs::status(root / "moved").permissions() ==
                        fs::status(root / "source").permissions(),
                    "Transfer preserves private directory permissions");
            require(fs::exists(note.path), "Original library remains as a backup");
            Library copied(root / "moved");
            auto moved =
                copied.load(root / "moved" / note.path.lexically_relative(root / "source"));
            require(moved.id == note.id && moved.body == note.body,
                    "Transfer preserves note identity and bytes");
            require(fs::exists(moved.path.parent_path() / attachment),
                    "Transfer retains relative attachment links");
            require(
                copied.history_limits() == HistoryLimits{1, 0} && copied.history(moved).size() == 1,
                "History and limits transfer together");
            require(copied.revision_body(moved, copied.history(moved).front()) == note.body,
                    "Transferred revisions remain readable");
            fs::create_symlink(root / "occupied" / "valuable", root / "source" / "symlink");
            rejects([&] { library.copy_library(root / "failed"); });
            require(!fs::exists(root / "failed") && fs::exists(note.path),
                    "Failed transfer leaves source intact and no partial target");
        }
        Library reopened(root / "moved");
        require(reopened.history_limits() == HistoryLimits{1, 0},
                "History policy persists on restart");
        fs::remove_all(root);
        std::cout << "History count/age retention, restart and complete library transfer passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        fs::remove_all(root);
        return 1;
    }
}
