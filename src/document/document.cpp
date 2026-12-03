#include "notaker/document.hpp"

#include <algorithm>
#include <stdexcept>
#include <utf8proc.h>

namespace notaker {
namespace {
bool boundary(std::string_view value, std::size_t offset) {
    return offset == value.size() ||
           (offset < value.size() && (static_cast<unsigned char>(value[offset]) & 0xc0U) != 0x80U);
}
}  // namespace

Document::Document(std::string value) { reset(std::move(value)); }

bool Document::valid_utf8(std::string_view value) {
    std::size_t i = 0;
    while (i < value.size()) {
        utf8proc_int32_t cp;
        const auto count =
            utf8proc_iterate(reinterpret_cast<const utf8proc_uint8_t*>(value.data() + i),
                             static_cast<utf8proc_ssize_t>(value.size() - i), &cp);
        if (count <= 0)
            return false;
        i += static_cast<std::size_t>(count);
    }
    return true;
}

void Document::reset(std::string value) {
    if (!valid_utf8(value))
        throw std::invalid_argument("Document is not valid UTF-8");
    original_ = std::move(value);
    added_.clear();
    pieces_.clear();
    size_ = original_.size();
    if (size_)
        pieces_.push_back({false, 0, size_});
    undo_.clear();
    redo_.clear();
    grouping_ = false;
    edit_caret_ = size_;
    ++version_;
}

std::string Document::text() const {
    std::string result;
    result.reserve(size_);
    for (const auto& p : pieces_)
        result.append(p.added ? added_ : original_, p.start, p.length);
    return result;
}

void Document::replace(std::size_t offset, std::size_t length, std::string_view replacement,
                       bool group) {
    const auto old = text();
    if (offset > size_ || length > size_ - offset || !boundary(old, offset) ||
        !boundary(old, offset + length))
        throw std::out_of_range("Edit range must be inside the document on UTF-8 boundaries");
    if (!valid_utf8(replacement))
        throw std::invalid_argument("Replacement is not valid UTF-8");
    Edit edit{offset, old.substr(offset, length), std::string(replacement)};
    if (edit.before == edit.after)
        return;
    bool merge = false;
    Edit combined = edit;
    if (group && grouping_ && !undo_.empty()) {
        const auto& last = undo_.back();
        if (last.before.empty() && edit.before.empty() &&
            last.offset + last.after.size() == offset) {
            combined = {last.offset, {}, last.after + edit.after};
            merge = true;
        } else if (last.after.empty() && edit.after.empty() &&
                   offset + edit.before.size() == last.offset) {
            combined = {offset, edit.before + last.before, {}};
            merge = true;
        } else if (last.after.empty() && edit.after.empty() && offset == last.offset) {
            combined = {offset, last.before + edit.before, {}};
            merge = true;
        }
    }
    // Allocate history before mutation; swapping the prepared record cannot throw.
    if (!merge)
        undo_.push_back(edit);
    try {
        apply(offset, length, replacement);
    } catch (...) {
        if (!merge)
            undo_.pop_back();
        throw;
    }
    if (merge)
        std::swap(undo_.back(), combined);
    grouping_ = group;
    edit_caret_ = offset + replacement.size();
    redo_.clear();
}

void Document::apply(std::size_t offset, std::size_t length, std::string_view replacement) {
    std::vector<Piece> result;
    result.reserve(pieces_.size() + 2);
    auto append = [&](Piece p) {
        if (!p.length)
            return;
        if (!result.empty() && result.back().added == p.added &&
            result.back().start + result.back().length == p.start)
            result.back().length += p.length;
        else
            result.push_back(p);
    };
    auto slice = [&](std::size_t begin, std::size_t end) {
        std::size_t pos = 0;
        for (const auto& p : pieces_) {
            const auto left = std::max(begin, pos), right = std::min(end, pos + p.length);
            if (left < right)
                append({p.added, p.start + left - pos, right - left});
            pos += p.length;
            if (pos >= end)
                break;
        }
    };
    slice(0, offset);
    const auto added_at = added_.size();
    append({true, added_at, replacement.size()});
    slice(offset + length, size_);
    added_.append(replacement);
    pieces_.swap(result);
    size_ = size_ - length + replacement.size();
    ++version_;
}

bool Document::undo() {
    if (undo_.empty())
        return false;
    const auto edit = undo_.back();
    redo_.push_back(edit);
    try {
        apply(edit.offset, edit.after.size(), edit.before);
    } catch (...) {
        redo_.pop_back();
        throw;
    }
    undo_.pop_back();
    grouping_ = false;
    edit_caret_ = edit.offset + edit.before.size();
    return true;
}

bool Document::redo() {
    if (redo_.empty())
        return false;
    const auto edit = redo_.back();
    undo_.push_back(edit);
    try {
        apply(edit.offset, edit.before.size(), edit.after);
    } catch (...) {
        undo_.pop_back();
        throw;
    }
    redo_.pop_back();
    grouping_ = false;
    edit_caret_ = edit.offset + edit.after.size();
    return true;
}

void Document::index() const {
    if (indexed_version_ == version_)
        return;
    const auto value = text();
    lines_ = {0};
    graphemes_ = {0};
    utf8proc_int32_t previous = -1, state = 0;
    for (std::size_t pos = 0; pos < value.size();) {
        utf8proc_int32_t cp;
        const auto count =
            utf8proc_iterate(reinterpret_cast<const utf8proc_uint8_t*>(value.data() + pos),
                             static_cast<utf8proc_ssize_t>(value.size() - pos), &cp);
        if (previous >= 0 && utf8proc_grapheme_break_stateful(previous, cp, &state))
            graphemes_.push_back(pos);
        if (cp == '\n')
            lines_.push_back(pos + 1);
        previous = cp;
        pos += static_cast<std::size_t>(count);
    }
    if (graphemes_.back() != size_)
        graphemes_.push_back(size_);
    indexed_version_ = version_;
}

std::size_t Document::line_count() const {
    index();
    return lines_.size();
}

std::size_t Document::line_start(std::size_t line) const {
    index();
    return lines_.at(line);
}

std::size_t Document::line_at(std::size_t offset) const {
    index();
    offset = std::min(offset, size_);
    return static_cast<std::size_t>(std::upper_bound(lines_.begin(), lines_.end(), offset) -
                                    lines_.begin() - 1);
}

std::size_t Document::previous_grapheme(std::size_t offset) const {
    index();
    const auto it = std::lower_bound(graphemes_.begin(), graphemes_.end(), std::min(offset, size_));
    return it == graphemes_.begin() ? 0 : *std::prev(it);
}

std::size_t Document::next_grapheme(std::size_t offset) const {
    index();
    const auto it = std::upper_bound(graphemes_.begin(), graphemes_.end(), offset);
    return it == graphemes_.end() ? size_ : *it;
}
}  // namespace notaker
