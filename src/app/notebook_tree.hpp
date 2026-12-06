#pragma once

#include <algorithm>
#include <map>
#include <notaker/library.hpp>
#include <set>
#include <string>
#include <vector>

namespace notaker {
struct PageTreeRow {
    const Note* note{};
    std::size_t depth{};
    bool children{};
};

inline bool page_less(const Note* a, const Note* b) {
    if (a->order != b->order)
        return a->order < b->order;
    if (a->title != b->title)
        return a->title < b->title;
    return a->id < b->id;
}

// Build a forest without losing notes with missing, cross-section, or cyclic
// parents after an external Git merge. Invalid relationships appear as roots.
inline std::vector<PageTreeRow> page_tree(const std::vector<Note>& notes,
                                         const std::string& notebook,
                                         const std::string& section,
                                         const std::set<std::string>& collapsed = {}) {
    std::map<std::string, const Note*> indexed;
    for (const auto& note : notes)
        if (note.notebook == notebook && note.section == section)
            indexed.emplace(note.id, &note);
    std::map<std::string, std::string> parents;
    for (const auto& [id, note] : indexed)
        parents[id] = note->parent_id != id && indexed.contains(note->parent_id)
                          ? note->parent_id : "";
    // Break each cycle once, deterministically, using an iterative walk.
    std::set<std::string> complete;
    for (const auto& [id, note] : indexed) {
        (void)note;
        std::set<std::string> path;
        auto current = id;
        while (!current.empty() && !complete.contains(current)) {
            if (!path.insert(current).second) {
                parents[current].clear();
                break;
            }
            current = parents[current];
        }
        complete.insert(path.begin(), path.end());
    }
    std::map<std::string, std::vector<const Note*>> children;
    for (const auto& [id, note] : indexed)
        children[parents[id]].push_back(note);
    for (auto& [parent, siblings] : children) {
        (void)parent;
        std::sort(siblings.begin(), siblings.end(), page_less);
    }
    std::vector<PageTreeRow> result, pending;
    for (auto it = children[""].rbegin(); it != children[""].rend(); ++it)
        pending.push_back({*it, 0, !children[(*it)->id].empty()});
    while (!pending.empty()) {
        const auto row = pending.back();
        pending.pop_back();
        result.push_back(row);
        if (collapsed.contains(row.note->id))
            continue;
        const auto& nested = children[row.note->id];
        for (auto it = nested.rbegin(); it != nested.rend(); ++it)
            pending.push_back({*it, row.depth + 1, !children[(*it)->id].empty()});
    }
    return result;
}
}  // namespace notaker
