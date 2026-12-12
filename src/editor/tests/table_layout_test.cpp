#include <cmath>
#include <iostream>
#include <rummage/ui/offscreen.hpp>
#include <stdexcept>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "formatted_editor.hpp"

using namespace notaker;

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

int main() {
    try {
        ui::Offscreen context{1200, 900};
        ui::FontSystem fonts;
        ui::Renderer renderer{fonts};
        for (const auto newline : {std::string("\n"), std::string("\r\n")})
            for (const auto scale : {1.F, 1.5F})
                for (const auto size : {16.F, 20.F}) {
                    std::string markdown;
                    for (const auto* line :
                         {"Before", "", "| Column 1 | Column 2 |", "| --- | --- |", "|  | 123 |",
                          "| 123 | 123 |", "| 123 | 123 |"}) {
                        if (!markdown.empty())
                            markdown += newline;
                        markdown += line;
                    }
                    auto source = std::make_shared<Document>(markdown);
                    FormattedEditor table(source);
                    table.editor.font_size = size;
                    std::vector<rummage::core::AccessibleNode> cells;
                    auto draw = [&](float height = 500) {
                        ui::AccessibleFrame frame;
                        renderer.begin_frame(800, 600, scale, Palette{}.background);
                        table.draw(renderer, {0, 0, 500, height}, Palette{});
                        renderer.end_frame();
                        cells.clear();
                        for (const auto& node : frame.nodes)
                            if (node.id.starts_with("formatted-table-"))
                                cells.push_back(node);
                    };
                    draw();
                    require(cells.size() == 8, "Header and three body rows are exposed");
                    const auto row_height = cells.front().bounds.height;
                    for (std::size_t row = 1; row < 4; ++row) {
                        const auto above = cells[(row - 1) * 2].bounds;
                        const auto current = cells[row * 2].bounds;
                        require(current.height == row_height,
                                "Final row and empty rows have the same height as other rows");
                        require(std::abs(current.y - above.y - row_height) <= 1,
                                "Rows must meet edge-to-edge without overlapping click targets");
                    }
                    for (std::size_t cell = 2; cell < 8; ++cell) {
                        // Every part of a cell, including its bottom padding, must
                        // position the cursor on that cell's own text line.
                        const auto box = cells[cell].bounds;
                        for (const float fraction : {.15F, .6F, .9F}) {
                            table.pointer({.kind = ui::PointerEvent::Kind::press,
                                           .x = box.x + 15.F,
                                           .y = box.y + box.height * fraction,
                                           .button = ui::PointerButton::left});
                            table.pointer({.kind = ui::PointerEvent::Kind::release});
                            draw();
                            require(cells[cell].focused,
                                    "Clicking a body row must focus that row, not the row above");
                            const auto caret = table.editor.input_state().cursor_rect;
                            require(caret.y >= box.y &&
                                        caret.y + caret.height <= box.y + box.height + 1,
                                    "Cursor stays completely inside the selected cell");
                        }
                    }
                    require(source->text() == markdown, "Layout never changes Markdown source");
                    const auto empty = cells[2].bounds;
                    table.pointer({.kind = ui::PointerEvent::Kind::press,
                                   .x = empty.x + 15.F,
                                   .y = empty.y + empty.height * .8F,
                                   .button = ui::PointerButton::left});
                    table.pointer({.kind = ui::PointerEvent::Kind::release});
                    draw();
                    const auto before = table.editor.input_state().cursor_rect;
                    table.insert("Edited");
                    draw();
                    const auto offset = table.editor.document->text().find("Edited");
                    const auto text = table.editor.range_rects(offset, offset + 6).front();
                    require(std::abs(text.y - before.y) < 1 && std::abs(text.x - before.x) < 1,
                            "Typing into an empty cell appears exactly at the caret");
                    auto expected = markdown;
                    expected.insert(expected.find("|  |") + 3, "Edited");
                    require(source->text() == expected,
                            "Editing the empty first row changes only its selected cell");
                    table.key({.keysym = XKB_KEY_z, .modifiers = {.ctrl = true}});
                    require(source->text() == markdown,
                            "Cell edit undo preserves original line endings");
                    table.select_source(source->size() - 2, source->size() - 2);
                    draw(125);
                    table.pointer({.kind = ui::PointerEvent::Kind::scroll, .scroll_y = 10000});
                    draw(125);
                    require(cells.back().bounds.height >= row_height - 1,
                            "Final row padding remains fully scrollable at end of file");
                }
        std::cout << "Table row geometry, empty cells, pointer/caret alignment and EOF scrolling "
                     "passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
