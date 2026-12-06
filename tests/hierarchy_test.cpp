#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <notaker/library.hpp>
#include <stdexcept>

using namespace notaker;
namespace fs = std::filesystem;
using Json = nlohmann::json;

void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

template <class Action>
void rejects(Action action) {
    bool rejected{};
    try {
        action();
    } catch (const std::exception&) {
        rejected = true;
    }
    require(rejected, "Invalid hierarchy operation accepted");
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::map<fs::path, std::string> files(const fs::path& root) {
    std::map<fs::path, std::string> result;
    for (const auto& entry : fs::recursive_directory_iterator(root))
        if (entry.is_regular_file())
            result[entry.path().lexically_relative(root)] = read(entry.path());
    return result;
}

int main() {
    const auto root = fs::temp_directory_path() / ("notaker-hierarchy-" + Library::new_id());
    try {
        Note parent, child, grandchild;
        {
            Library library(root);
            library.create_section("Work", "Projects/Empty");
            require(library.sections("Work") ==
                        std::vector<std::string>{"", "Projects", "Projects/Empty"},
                    "Nested sections are discoverable without pages");
            require(fs::exists(root / "Notebooks/Work/Projects/Empty/.notaker-section.json"),
                    "Empty sections have a Git-portable marker");
            for (const auto& bad : {"../outside", "/absolute", "hidden/.section", "a//b", "a/"})
                rejects([&] { library.create_section("Work", bad); });
            rejects([&] { library.create_section("Journal", "Projects"); });
            parent = library.create_note("Work", "Parent", "# Parent\n", "Projects");
            child = library.create_note("Work", "Child", "[parent](Parent.md)\n", "Projects",
                                        parent.id);
            grandchild = library.create_note("Work", "Grandchild", "[child](Child.md)\n",
                                             "Projects", child.id);
            auto sibling = library.create_note("Work", "Sibling", "sibling", "Projects",
                                                parent.id);
            require(sibling.order > child.order && child.section == "Projects" &&
                        child.parent_id == parent.id,
                    "New subpages append within their parent");
            rejects([&] { library.set_page_hierarchy(parent, grandchild.id, 0); });
            rejects([&] { library.set_page_hierarchy(child, child.id, 0); });
            rejects([&] { library.set_page_hierarchy(child, "missing-parent", 0); });
            auto other = library.create_note("Work", "Other", "", "Projects/Empty");
            rejects([&] { library.set_page_hierarchy(child, other.id, 0); });
            rejects([&] { (void)library.create_note("Journal", "Bad", "", "", parent.id); });
            rejects([&] { library.move(parent, "Journal"); });
            auto source = library.create_source("Work", "sample.cpp", "int value;\n", "Projects");
            library.set_page_hierarchy(source, parent.id, 128);
            require(read(source.path) == "int value;\n" &&
                        library.load(source.path).parent_id == parent.id,
                    "Source pages retain plain source bytes and portable hierarchy");

            const auto body_before = read(child.path);
            auto stale = child;
            library.set_page_hierarchy(child, parent.id, -1024);
            require(read(child.path) == body_before, "Ordering does not rewrite note text");
            rejects([&] { library.save(stale, "stale body"); });
            rejects([&] { library.set_page_hierarchy(stale, "", 0); });
            rejects([&] { library.move(stale, "Elsewhere"); });
            rejects([&] { (void)library.trash(stale); });
            require(library.load(child.path).order == -1024 && read(child.path) == body_before,
                    "Stale sessions cannot overwrite changed hierarchy or body");
            const auto meta_path = root / ".notaker/metadata" / (child.id + ".json");
            auto meta = Json::parse(read(meta_path));
            meta["custom_extension"] = Json{{"keep", true}};
            meta["order"] = 1.5;
            std::ofstream(meta_path) << meta.dump(2) << '\n';
            const auto invalid = read(meta_path);
            rejects([&] { (void)library.load(child.path); });
            require(read(meta_path) == invalid, "Malformed ordering is rejected without rewriting");
            meta["order"] = child.order;
            std::ofstream(meta_path) << meta.dump(2) << '\n';
            child = library.load(child.path);
            library.set_page_hierarchy(child, parent.id, child.order);
            require(Json::parse(read(meta_path)).at("custom_extension").at("keep") == true,
                    "Hierarchy edits preserve unknown metadata extensions");

            auto incoming = library.create_note("Other", "References",
                "[parent](../Work/Projects/Parent.md)\n"
                "[child](../Work/Projects/Child.md)\n"
                "[grandchild](../Work/Projects/Grandchild.md)\n");
            const auto attachment = library.import_bytes(child, "file.txt", "attachment");
            library.save(child, "[parent](Parent.md)\n[file](" + attachment + ")\n");
            const auto child_path = child.path;
            library.move(parent, "Other", "Filed/Notes");
            const auto pages = library.list_notes("Other");
            const auto find = [&](const std::string& id) {
                auto it = std::find_if(pages.begin(), pages.end(),
                                       [&](const auto& item) { return item.id == id; });
                require(it != pages.end(), "Moved subtree page exists");
                return *it;
            };
            child = find(child.id);
            grandchild = find(grandchild.id);
            require(!fs::exists(child_path) && child.parent_id == parent.id &&
                        grandchild.parent_id == child.id && child.section == "Filed/Notes" &&
                        parent.parent_id.empty(),
                    "Subtree moves preserve identities and descendant relationships");
            require(child.body.find("[parent](Parent.md)") != std::string::npos &&
                        grandchild.body == "[child](Child.md)\n" &&
                        child.body.find("../../../../attachments/") != std::string::npos,
                    "Subtree internal links and outgoing assets retain their targets");
            incoming = library.load(incoming.path);
            require(incoming.body.find("Filed/Notes/Parent.md") != std::string::npos &&
                        incoming.body.find("Filed/Notes/Child.md") != std::string::npos &&
                        incoming.body.find("Filed/Notes/Grandchild.md") != std::string::npos,
                    "Incoming links to every subtree member follow the move");
            library.set_page_hierarchy(child, "", 512);
            require(library.load(child.path).parent_id.empty(), "Promotion persists");
            library.rename(parent, "Renamed parent");
            require(library.load(parent.path).title == "Renamed parent", "Rename remains safe");
            auto orphan = library.create_note("Other", "Orphan", "keep", "Filed/Notes", parent.id);
            (void)library.trash(parent);
            require(library.load(orphan.path).body == "keep", "Trashing a parent retains subpages");
            library.set_page_hierarchy(orphan, "", 0);
            require(orphan.parent_id.empty(), "Orphaned pages can be promoted");
            library.set_notebook_order({"Other", "Work", "Journal"});
            rejects([&] { library.set_notebook_order({"Work", "Work"}); });
            require(library.notebook_order() == std::vector<std::string>{"Other", "Work", "Journal"},
                    "Notebook order is stored separately from machine state");
        }
        const auto before = files(root);
        {
            Library reopened(root);
            (void)reopened.list_notes();
            (void)reopened.sections("Other");
            (void)reopened.notebook_order();
        }
        require(files(root) == before, "Reopening and discovery do not rewrite content metadata");
        fs::remove_all(root);
        std::cout << "Sections, hierarchy, subtree links, conflicts and ordering passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\nFixture: " << root << '\n';
        return 1;
    }
}
