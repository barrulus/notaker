#pragma once
#include <functional>
#include <memory>
#include <notaker/document.hpp>
#include <notaker/markdown.hpp>
#include <notaker/tools.hpp>
#include <optional>
#include <rummage/ui/renderer.hpp>
#include <rummage/ui/seat.hpp>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "icon_style.hpp"

namespace notaker {
namespace ui = rummage::ui;

struct Palette {
    ui::Color background = ui::Color::rgb(0x17191f), panel = ui::Color::rgb(0x1d2027),
              raised = ui::Color::rgb(0x2b303b), text = ui::Color::rgb(0xe8eaf0),
              muted = ui::Color::rgb(0x9ba3b4), accent = ui::Color::rgb(0xa9b8fa),
              selection = ui::Color::rgb(0x394461), error = ui::Color::rgb(0xffa29b),
              keyword = ui::Color::rgb(0x9ebfff), string = ui::Color::rgb(0xa8d9a2),
              number = ui::Color::rgb(0xe5bd84), type = ui::Color::rgb(0xc7adeb);
    IconStyle icon_style{IconStyle::outline};
    static Palette light();
};

// Bounded UTF-8 display text; the original Diagnostic retains its full message.
std::string diagnostic_tooltip_text(const Diagnostic& diagnostic);

struct EditorFormat {
    std::size_t begin{}, end{};
    unsigned flags{};
};

// Rendered projections can reserve measured horizontal space without inserting
// padding characters into their editable content.
struct EditorSpacer {
    std::size_t begin{}, end{};
    float width{};
    bool operator==(const EditorSpacer&) const = default;
};

struct EditorUnwrappedLine {
    std::size_t begin{}, end{};
    float offset{};
    bool operator==(const EditorUnwrappedLine&) const = default;
};

class Editor {
public:
    explicit Editor(std::shared_ptr<Document> document);
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;
    Editor(Editor&&) = delete;
    Editor& operator=(Editor&&) = delete;
    std::shared_ptr<Document> document;
    std::function<void()> changed;
    std::function<bool()> can_edit;
    std::function<void(std::string)> copy_text;
    std::function<void()> paste_text;
    // Rendered text uses the source document's undo history and precise edits.
    std::function<std::optional<std::size_t>(std::size_t, std::size_t, const std::string&, bool)>
        replace_text;
    std::function<std::optional<std::size_t>(bool)> undo_text;
    bool formatted{};
    std::vector<EditorFormat> formats;
    std::vector<EditorSpacer> spacers;
    std::vector<EditorUnwrappedLine> unwrapped_lines;
    std::size_t cursor{}, anchor{};
    float font_size{16}, scroll{};
    bool focused{true};
    std::string language{"markdown"};
    std::vector<Diagnostic> diagnostics;
    void draw(ui::Renderer&, ui::Rect, const Palette&,
              const std::function<void()>& before_text = {});
    bool key(const ui::KeyEvent&);
    bool pointer(const ui::PointerEvent&);

    [[nodiscard]] bool dragging() const { return dragging_; }

    [[nodiscard]] bool composing() const { return !preedit_.empty(); }

    [[nodiscard]] bool needs_autoscroll() const;
    bool autoscroll(float elapsed_seconds);
    std::vector<Diagnostic> diagnostics_at(float x, float y);

    void insert(std::string text);
    std::string selected() const;
    std::pair<std::size_t, std::size_t> selection() const;
    void normalize_selection();
    rummage::core::AccessibleNode accessible_node();
    void select(std::size_t begin, std::size_t end);
    void find(const std::string& query);
    ui::TextInputState input_state() const;
    void ensure_visible();
    std::vector<ui::Rect> range_rects(std::size_t begin, std::size_t end);
    void invalidate_layout();

private:
    struct Stop {
        std::size_t byte{};
        float x{};
    };

    struct Segment {
        std::size_t begin{}, end{};
        float left{}, right{};
    };

    struct Row {
        std::size_t begin{}, end{};
        std::optional<ui::TextLayout> shape;
        std::vector<Stop> stops;
        std::vector<Segment> segments;
        float indent{};
        bool unwrapped{};
    };

    std::vector<Row> rows_;
    std::unordered_map<std::string, std::vector<std::size_t>> wraps_;
    std::vector<CodeFence> fences_;
    std::vector<SyntaxSpan> syntax_;
    std::string highlighted_language_;
    std::string text_, preedit_;
    ui::Rect bounds_{}, caret_bounds_{};
    ui::FontSystem* fonts_{};
    std::uint64_t version_{~std::uint64_t{0}};
    float width_{}, scale_{1}, cached_font_{};
    bool dragging_{}, reveal_caret_{true};
    std::optional<float> preferred_x_, affinity_x_;
    std::optional<std::pair<float, float>> pointer_position_;
    std::optional<std::size_t> affinity_row_;
    std::int32_t preedit_begin_{}, preedit_end_{};

    float line_height() const { return font_size * 1.55F; }

    float text_x() const { return bounds_.x + (formatted ? 30 : 58); }

    void layout(ui::Renderer&);
    void rebuild();
    Row& shape_row(std::size_t);
    std::size_t row_at(std::size_t) const;
    float width(std::string_view) const;
    ui::TextLayout shape(std::size_t begin, std::size_t end) const;
    float caret_x(std::size_t row);
    std::size_t hit(float, float);
    void move(std::size_t, bool, bool vertical = false);
    void edit(std::size_t, std::size_t, const std::string&, bool group = false);
    void indent(bool remove);
    std::size_t boundary(std::size_t) const;
    // Accessibility snapshots may outlive a view until the next rendered frame.
    std::shared_ptr<int> lifetime_ = std::make_shared<int>(0);
};
}  // namespace notaker
