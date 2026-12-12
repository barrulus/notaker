#pragma once
#include <notaker/tasks.hpp>

#include "editor.hpp"
#include "markup.hpp"
#include "table_editing.hpp"

namespace notaker {
// A disposable rendered-text projection. Only source_ owns persistent content and
// undo history; every accepted edit changes a precise source range atomically.
class FormattedEditor {
public:
    explicit FormattedEditor(std::shared_ptr<Document> source);
    Editor editor;
    std::function<void()> changed;
    std::function<bool()> can_edit;
    std::function<void(const std::string&)> edit_task;
    std::function<void(const std::string&)> toggle_task;
    std::function<void()> edit_source;
    std::function<std::string(const std::string&)> task_status;
    std::function<void(ui::Renderer&, const MarkdownRun&, ui::Rect)> draw_image;
    std::function<void(const std::string&)> open_image;
    std::function<void(ui::Rect, const std::string&)> tooltip;
    std::string error;
    void refresh();
    void draw(ui::Renderer&, ui::Rect, const Palette&);
    bool pointer(const ui::PointerEvent&);
    bool key(const ui::KeyEvent&);
    void insert(const std::string&);
    void select_source(std::size_t cursor, std::size_t anchor);
    std::size_t source_cursor() const;
    std::size_t source_anchor() const;
    std::string selected() const;
    void format(unsigned flag);
    void apply_markup(Markup, std::string_view argument = {});
    std::pair<std::size_t, std::size_t> source_selection() const;
    std::string link_target();
    void set_link(const std::string& target);
    // The header is additional to body_rows. Invalid dimensions leave source unchanged.
    void insert_table(std::size_t body_rows = 3, std::size_t columns = 2);
    bool in_table() const;
    void edit_table(TableOperation);

private:
    struct Mapping {
        std::size_t begin{}, end{}, source_begin{}, source_end{};
        bool editable{true}, verbatim{};
        bool separator{};
        bool whitespace{};
        bool previous_heading{}, next_heading{};
    };

    struct Control {
        std::size_t begin{}, end{};
        std::string task_id, label;
        std::optional<std::size_t> marker{};
        bool checked{}, source_only{}, task_toggle{};
        std::optional<std::size_t> image{};
        unsigned image_action{};
    };

    struct ImageBlock {
        std::size_t begin{}, end{};
        MarkdownRun run;
    };

    struct TableCell {
        std::size_t begin{}, end{}, source_begin{}, source_end{}, table{}, column{};
    };

    struct TableRow {
        std::size_t begin{}, end{}, table{}, first_cell{}, last_cell{};
        bool header{};
    };

    struct Table {
        std::size_t source_end{}, columns{}, begin{}, end{};
    };

    std::shared_ptr<Document> source_;
    std::uint64_t version_{~std::uint64_t{0}};
    std::string original_, visible_;
    MarkdownDocument parsed_;
    std::vector<Mapping> mappings_;
    std::vector<Control> controls_;
    std::vector<ImageBlock> images_;
    std::vector<std::pair<ui::Rect, std::size_t>> image_hits_;
    std::vector<TableCell> cells_;
    std::vector<Table> tables_;
    std::vector<TableRow> table_rows_;
    std::vector<float> cell_widths_, table_totals_, table_scroll_;
    std::vector<std::vector<float>> column_widths_;
    std::vector<std::pair<ui::Rect, std::size_t>> cell_hits_, table_hits_;
    std::optional<std::size_t> dragging_cell_;
    std::optional<std::pair<std::size_t, std::size_t>> last_table_selection_;
    std::uint64_t measured_version_{~std::uint64_t{0}};
    float measured_font_{}, measured_scale_{}, table_view_width_{};
    std::vector<std::pair<ui::Rect, std::size_t>> hits_;
    std::optional<std::size_t> focused_control_;
    std::optional<std::pair<std::size_t, std::size_t>> insertion_caret_;
    std::shared_ptr<int> lifetime_ = std::make_shared<int>(0);
    std::size_t source_offset(std::size_t, bool right = true) const;
    std::size_t whitespace_offset(const Mapping&, std::size_t) const;
    std::size_t visible_offset(std::size_t) const;
    std::optional<std::size_t> replace(std::size_t, std::size_t, const std::string&, bool);
    void publish(const std::string&, bool);
    void build();
    void activate(const Control&, std::uint64_t version);
    std::optional<std::size_t> cell_at(std::size_t begin, std::size_t end) const;
    bool next_cell(bool backwards);
    void layout_tables(ui::Renderer&, ui::Rect);
    void draw_tables(ui::Renderer&, ui::Rect, const Palette&);
};
}  // namespace notaker
