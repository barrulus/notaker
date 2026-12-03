#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace notaker {
// UTF-8 source offsets are bytes; editing rejects invalid UTF-8 and split code points.
// Piece references retain source buffers, while undo stores only changed spans.
class Document {
public:
    explicit Document(std::string text = {});
    [[nodiscard]] std::string text() const;

    [[nodiscard]] std::size_t size() const noexcept { return size_; }

    [[nodiscard]] std::uint64_t version() const noexcept { return version_; }

    void reset(std::string text);
    void replace(std::size_t offset, std::size_t length, std::string_view text, bool group = false);

    void break_undo_group() noexcept { grouping_ = false; }

    [[nodiscard]] std::size_t edit_caret() const noexcept { return edit_caret_; }

    void insert(std::size_t offset, std::string_view text) { replace(offset, 0, text); }

    void erase(std::size_t offset, std::size_t length) { replace(offset, length, {}); }

    bool undo();
    bool redo();

    [[nodiscard]] bool can_undo() const noexcept { return !undo_.empty(); }

    [[nodiscard]] bool can_redo() const noexcept { return !redo_.empty(); }

    [[nodiscard]] std::size_t line_count() const;
    [[nodiscard]] std::size_t line_start(std::size_t line) const;
    [[nodiscard]] std::size_t line_at(std::size_t offset) const;
    [[nodiscard]] std::size_t previous_grapheme(std::size_t offset) const;
    [[nodiscard]] std::size_t next_grapheme(std::size_t offset) const;
    [[nodiscard]] static bool valid_utf8(std::string_view text);

private:
    struct Piece {
        bool added;
        std::size_t start, length;
    };

    struct Edit {
        std::size_t offset;
        std::string before, after;
    };

    std::string original_, added_;
    std::vector<Piece> pieces_;
    std::vector<Edit> undo_, redo_;
    std::size_t size_{};
    std::size_t edit_caret_{};
    bool grouping_{};
    std::uint64_t version_{};
    mutable std::uint64_t indexed_version_{~std::uint64_t{0}};
    mutable std::vector<std::size_t> lines_, graphemes_;
    void apply(std::size_t offset, std::size_t length, std::string_view text);
    void index() const;
};
}  // namespace notaker
