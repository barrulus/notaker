#include "app/notebook_tree.hpp"

#include <iostream>
#include <stdexcept>

using namespace notaker;

static void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

static Note page(std::string id, std::string title, std::string parent = {},
                 std::int64_t order = 0, std::string section = "Planning") {
    Note note;
    note.id = std::move(id);
    note.title = std::move(title);
    note.notebook = "Work";
    note.section = std::move(section);
    note.parent_id = std::move(parent);
    note.order = order;
    return note;
}

int main() {
    try {
        std::vector<Note> notes{page("a", "First", "", 1024),
                                page("b", "Second", "", 2048),
                                page("c", "Child", "a", 1024),
                                page("d", "Grandchild", "c", 1024),
                                page("e", "Earlier", "", 512),
                                page("other", "Other section", "", 0, "Other")};
        auto rows = page_tree(notes, "Work", "Planning");
        require(rows.size() == 5, "section filter");
        require(rows[0].note->id == "e" && rows[1].note->id == "a" &&
                    rows[2].note->id == "c" && rows[3].note->id == "d" &&
                    rows[4].note->id == "b", "depth-first manual order");
        require(rows[1].children && rows[2].depth == 1 && rows[3].depth == 2,
                "child flags and depth");
        rows = page_tree(notes, "Work", "Planning", {"a"});
        require(rows.size() == 3 && rows[1].children && rows[2].note->id == "b",
                "collapse hides the whole subtree");
        notes.push_back(page("orphan", "Orphan", "missing"));
        notes.push_back(page("cross", "Cross section", "other"));
        notes.push_back(page("self", "Self", "self"));
        notes.push_back(page("cycle1", "Cycle one", "cycle2"));
        notes.push_back(page("cycle2", "Cycle two", "cycle1"));
        rows = page_tree(notes, "Work", "Planning");
        require(rows.size() == 10, "external invalid relationships must not hide pages");
        std::set<std::string> ids;
        for (const auto& row : rows)
            require(ids.insert(row.note->id).second, "every page appears exactly once");
        const auto repeated = page_tree(notes, "Work", "Planning");
        for (std::size_t i = 0; i < rows.size(); ++i)
            require(rows[i].note->id == repeated[i].note->id, "deterministic cycle handling");
        require(page_tree(notes, "Missing", "Planning").empty(), "missing notebook");
        // A large imported nesting chain must not depend on the C++ stack.
        notes.clear();
        for (int i = 0; i < 10000; ++i)
            notes.push_back(page(std::to_string(i), "Page", i ? std::to_string(i - 1) : ""));
        rows = page_tree(notes, "Work", "Planning");
        require(rows.size() == notes.size() && rows.back().depth == 9999, "deep iterative tree");
        std::cout << "Notebook tree tests passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
