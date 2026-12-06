#pragma once
#include <notaker/tasks.hpp>

#include "editor.hpp"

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
    std::string error;
    void refresh();
    void draw(ui::Renderer&, ui::Rect, const Palette&);
    bool pointer(const ui::PointerEvent&);
    bool key(const ui::KeyEvent&);
    void insert(const std::string&);
    void select_source(std::size_t cursor, std::size_t anchor);
    std::size_t source_cursor() const;
    std::size_t source_anchor() const;
    void format(unsigned flag);
    std::string link_target();
    void set_link(const std::string& target);

private:
    struct Mapping {
        std::size_t begin{}, end{}, source_begin{}, source_end{};
        bool editable{true}, verbatim{};
        bool separator{};
    };

    struct Control {
        std::size_t begin{}, end{};
        std::string task_id, label;
        std::optional<std::size_t> marker{};
        bool checked{}, source_only{}, task_toggle{};
    };

    std::shared_ptr<Document> source_;
    std::uint64_t version_{~std::uint64_t{0}};
    std::string original_, visible_;
    MarkdownDocument parsed_;
    std::vector<Mapping> mappings_;
    std::vector<Control> controls_;
    std::vector<std::pair<ui::Rect, std::size_t>> hits_;
    std::optional<std::size_t> focused_control_;
    std::optional<std::pair<std::size_t, std::size_t>> insertion_caret_;
    std::shared_ptr<int> lifetime_ = std::make_shared<int>(0);
    std::size_t source_offset(std::size_t, bool right = true) const;
    std::size_t visible_offset(std::size_t) const;
    std::optional<std::size_t> replace(std::size_t, std::size_t, const std::string&, bool);
    void publish(const std::string&, bool);
    void build();
    void activate(const Control&, std::uint64_t version);
};
}  // namespace notaker
