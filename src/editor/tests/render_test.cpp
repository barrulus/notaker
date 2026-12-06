#include <GLES3/gl3.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <rummage/ui/offscreen.hpp>
#include <stdexcept>
#include <sys/resource.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "editor.hpp"
#include "formatted_editor.hpp"

using namespace notaker;

void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

int main(int argc, char** argv) {
    try {
        ui::Offscreen context(800, 500);
        ui::FontSystem fonts;
        ui::Renderer renderer(fonts);
        {
            auto source = std::make_shared<Document>("First");
            FormattedEditor rich(source);
            auto draw = [&] {
                renderer.begin_frame(800, 500, 1, Palette{}.background);
                rich.draw(renderer, {0, 0, 800, 500}, Palette{});
                renderer.end_frame();
            };
            rich.select_source(5, 5);
            for (int i = 0; i < 3; ++i)
                rich.key({.keysym = XKB_KEY_Return});
            draw();
            const auto caret = rich.editor.input_state().cursor_rect;
            rich.key({.text = "Second"});
            draw();
            const auto text = rich.editor.document->text();
            const auto second = text.find("Second");
            const auto typed = rich.editor.range_rects(second, second + 6).front();
            require(std::abs(typed.y - caret.y) < 1 && std::abs(typed.x - caret.x) < 1,
                    "Typing after multiple blank lines appears at the rendered caret");

            rich.pointer({.kind = ui::PointerEvent::Kind::press,
                          .x = caret.x + 1,
                          .y = caret.y - 3 * caret.height + 5,
                          .button = ui::PointerButton::left});
            rich.pointer({.kind = ui::PointerEvent::Kind::release});
            draw();
            const auto clicked = rich.editor.input_state().cursor_rect;
            rich.key({.text = "Middle"});
            draw();
            const auto middle = rich.editor.document->text().find("Middle");
            const auto inserted = rich.editor.range_rects(middle, middle + 6).front();
            require(std::abs(inserted.y - clicked.y) < 1 && std::abs(inserted.x - clicked.x) < 1,
                    "Typing on a clicked blank line stays at that line's rendered caret");
            const auto after = rich.editor.document->text().find("Second");
            require(std::abs(rich.editor.range_rects(after, after + 6).front().y - typed.y) < 1,
                    "Inserting in a blank gap retains the following paragraph's position");
        }
        {
            const std::string original = "Before\n\n![Test image](picture.png)\n\nAfter";
            auto source = std::make_shared<Document>(original);
            FormattedEditor rich(source);
            ui::Rect image_rect;
            rich.draw_image = [&](ui::Renderer& r, const MarkdownRun& run, ui::Rect rect) {
                require(run.target == "picture.png", "Live image uses parsed attachment target");
                image_rect = rect;
                r.fill_rect(rect, Palette{}.accent);
            };
            auto draw = [&] {
                renderer.begin_frame(800, 500, 1, Palette{}.background);
                rich.draw(renderer, {0, 0, 320, 500}, Palette{});
                renderer.end_frame();
            };
            draw();
            require(image_rect.width > 0 && image_rect.right() <= 320 && image_rect.height > 100,
                    "Live images reserve visible space within a narrow editor");
            const auto after = rich.editor.document->text().find("After");
            require(rich.editor.range_rects(after, after + 5).front().y >= image_rect.bottom(),
                    "Text following an image cannot overlap it");
            rich.pointer({.kind = ui::PointerEvent::Kind::press,
                          .x = image_rect.x + 10,
                          .y = image_rect.y + 10,
                          .button = ui::PointerButton::left});
            rich.pointer({.kind = ui::PointerEvent::Kind::release});
            require(rich.selected() == "![Test image](picture.png)",
                    "Copying a selected image copies its Markdown, not its action labels");
            draw();
            const auto remove = rich.editor.document->text().find("Remove");
            const auto button = rich.editor.range_rects(remove, remove + 6).front();
            rich.pointer({.kind = ui::PointerEvent::Kind::press,
                          .x = button.x + 5,
                          .y = button.y + 5,
                          .button = ui::PointerButton::left});
            require(source->text() == "Before\n\n\n\nAfter",
                    "Image Remove control preserves surrounding note text");
            rich.key({.keysym = XKB_KEY_z, .modifiers = {.ctrl = true}});
            require(source->text() == original, "Image removal undoes exactly");
        }
        {
            auto source = std::make_shared<Document>(
                "- [ ] A long checklist item with **bold text** that wraps across several lines "
                "while its continuation stays aligned beside the checkbox.\n\n"
                "```task\nid: render-task\ntitle: Open this task\n```\n");
            FormattedEditor rich(source);
            std::string opened, toggled;
            rich.edit_task = [&](const std::string& id) { opened = id; };
            rich.toggle_task = [&](const std::string& id) { toggled = id; };
            ui::AccessibleFrame frame;
            renderer.begin_frame(800, 500, 1, Palette{}.background);
            rich.draw(renderer, {0, 0, 340, 500}, Palette{});
            renderer.end_frame();
            const auto view = rich.editor.document->text();
            const auto begin = view.find("A long"), end = view.find('\n');
            const auto lines = rich.editor.range_rects(begin, end);
            require(lines.size() > 2, "Formatted checklist wraps in a narrow pane");
            for (const auto& line : lines)
                require(std::abs(line.x - lines.front().x) < 1,
                        "Formatted checklist continuation aligns with its text");
            const auto task = view.find("Task:");
            const auto card = rich.editor.range_rects(task, task + 5).front();
            rich.pointer({.kind = ui::PointerEvent::Kind::press,
                          .x = card.x + 50,
                          .y = card.y + 5,
                          .button = ui::PointerButton::left});
            require(opened == "render-task", "Rendered task button opens by identity");
            opened.clear();
            const auto completion = rich.editor.range_rects(task - 4, task).front();
            rich.pointer({.kind = ui::PointerEvent::Kind::press,
                          .x = completion.x + 15,
                          .y = completion.y + 5,
                          .button = ui::PointerButton::left});
            require(toggled == "render-task" && opened.empty(),
                    "Task checkbox has a separate pointer hit target");
            const auto checkbox =
                std::find_if(frame.nodes.begin(), frame.nodes.end(), [](const auto& node) {
                    return node.name == "Completed: Open this task" && node.checkable &&
                           !node.checked && node.role == rummage::core::AccessibleRole::check_box;
                });
            require(checkbox != frame.nodes.end(), "Task completion exposes checkbox semantics");
            toggled.clear();
            checkbox->perform({.kind = rummage::core::AccessibleEdit::Kind::activate});
            require(toggled == "render-task", "Accessible task checkbox activates completion");
            const auto box = rich.editor.range_rects(0, 3).front();
            rich.pointer({.kind = ui::PointerEvent::Kind::press,
                          .x = box.x + 5,
                          .y = box.y + 5,
                          .button = ui::PointerButton::left});
            require(source->text().starts_with("- [x]"),
                    "Rendered checklist toggles its source marker");
        }
        {
            auto source = std::make_shared<Document>(
                "| Name | Status |\n| --- | --- |\n| Alice | Open |\n| Bob |  |\n");
            FormattedEditor table(source);
            renderer.begin_frame(800, 500, 1, Palette{}.background);
            table.draw(renderer, {0, 0, 800, 500}, Palette{});
            renderer.end_frame();
            const auto view = table.editor.document->text();
            const auto name = view.find("Name"), alice = view.find("Alice"),
                       status = view.find("Status"), open = view.find("Open");
            const auto name_rect = table.editor.range_rects(name, name + 4).front();
            const auto alice_rect = table.editor.range_rects(alice, alice + 5).front();
            const auto status_rect = table.editor.range_rects(status, status + 6).front();
            const auto open_rect = table.editor.range_rects(open, open + 4).front();
            require(std::abs(name_rect.x - alice_rect.x) < 1 &&
                        std::abs(status_rect.x - open_rect.x) < 1,
                    "Formatted table cells align across header and body rows");
            const auto padding = table.editor.range_rects(name + 4, name + 5).front();
            table.pointer({.kind = ui::PointerEvent::Kind::press,
                           .x = padding.x + padding.width * .6F,
                           .y = padding.y + 5,
                           .button = ui::PointerButton::left});
            table.pointer({.kind = ui::PointerEvent::Kind::release});
            table.insert("!");
            require(source->text().starts_with("| Name! | Status |"),
                    "Clicking table-cell padding places the caret at the content end");
        }
        {
            auto source = std::make_shared<Document>(
                "| Project | Owner | Due | State |\n| --- | --- | --- | --- |\n"
                "| Desktop polish | Me | Today | Done |\n| Next | You | Tomorrow | Open |\n");
            FormattedEditor table(source);
            float editor_width = 480;
            auto draw_table = [&] {
                renderer.begin_frame(800, 500, 1, Palette{}.background);
                table.draw(renderer, {0, 0, editor_width, 500}, Palette{});
                renderer.end_frame();
            };
            ui::AccessibleFrame frame;
            draw_table();
            auto view = table.editor.document->text();
            const auto project = view.find("Project"), state = view.find("State"),
                       desktop = view.find("Desktop polish"), done = view.find("Done");
            require(view.find("│") == std::string::npos,
                    "Grid decoration is drawn, not mixed into editable text as pipe glyphs");
            const auto a = table.editor.range_rects(project, project + 7).front();
            const auto b = table.editor.range_rects(state, state + 5).front();
            const auto c = table.editor.range_rects(desktop, desktop + 14).front();
            const auto d = table.editor.range_rects(done, done + 4).front();
            require(a.y == b.y && c.y == d.y && c.y > a.y + 35,
                    "Four-column tables retain real padded rows in a narrow editor");
            const auto header = std::find_if(frame.nodes.begin(), frame.nodes.end(),
                                             [](const auto& node) {
                                                 return node.name == "Header, column 1";
                                             });
            require(header != frame.nodes.end() && header->text == "Project" && header->editable,
                    "Table cells expose labelled editable accessibility entries");
            // Click the bottom padding of a body cell: it must still edit that
            // cell rather than the projection's blank spacer line beneath it.
            table.pointer({.kind = ui::PointerEvent::Kind::press,
                           .x = c.x + 5,
                           .y = c.y + 28,
                           .button = ui::PointerButton::left});
            table.pointer({.kind = ui::PointerEvent::Kind::release});
            require(table.source_cursor() >= source->text().find("Desktop polish") &&
                        table.source_cursor() <= source->text().find("Desktop polish") + 14,
                    "Whole cell padding is a meaningful text hit target");

            source->reset("");
            table.refresh();
            table.insert_table(1, 20);
            view = table.editor.document->text();
            auto last = view.find("Column 20");
            table.editor.select(last, last + 9);
            draw_table();
            auto visible_last = table.editor.range_rects(last, last + 9).front();
            require(visible_last.x >= 30 && visible_last.right() <= 450,
                    "Selecting the last of twenty columns scrolls it into view");
            editor_width = 320;
            draw_table();
            visible_last = table.editor.range_rects(last, last + 9).front();
            require(visible_last.x >= 30 && visible_last.right() <= 290,
                    "Narrowing the viewport keeps the unchanged selected far-right cell visible");
            editor_width = 480;
            const auto first = view.find("Column 1");
            table.editor.select(first, first + 8);
            draw_table();
            const auto first_before = table.editor.range_rects(first, first + 8).front();
            table.pointer({.kind = ui::PointerEvent::Kind::scroll,
                           .x = 100, .y = first_before.y + 5, .scroll_y = 150,
                           .modifiers = {.shift = true}});
            draw_table();
            const auto first_after = table.editor.range_rects(first, first + 8).front();
            require(first_after.x < first_before.x - 100,
                    "Shift-wheel moves wide tables horizontally without moving the caret");
            table.editor.select(last, last + 9);
            draw_table();
            table.insert(std::string(120, 'W'));
            draw_table();
            view = table.editor.document->text();
            const auto long_cell = view.find(std::string(120, 'W'));
            const auto long_rects = table.editor.range_rects(long_cell, long_cell + 120);
            require(long_rects.size() == 1,
                    "Long cell content scrolls horizontally instead of breaking grid rows");
            const auto caret = table.editor.range_rects(long_cell + 119, long_cell + 120).front();
            require(caret.right() <= 450 && caret.right() >= 30,
                    "Typing in a long cell reveals the text caret at the right edge");
            editor_width = 320;
            draw_table();
            const auto resized_caret =
                table.editor.range_rects(long_cell + 119, long_cell + 120).front();
            require(resized_caret.right() <= 290 && resized_caret.right() >= 30,
                    "Narrowing the viewport also reveals an unchanged caret inside a long cell");
        }
        auto d = std::make_shared<Document>("אבג");
        Editor e(d);
        auto draw = [&] {
            renderer.begin_frame(800, 500, 1, Palette{}.background);
            e.draw(renderer, {0, 0, 800, 500}, Palette{});
            renderer.end_frame();
        };
        draw();
        const auto extent =
            fonts.layout_uncached("אבג", e.font_size, 1, ui::Typeface::monospace).width;
        e.pointer({.kind = ui::PointerEvent::Kind::press,
                   .x = 58 + extent,
                   .y = 12,
                   .button = ui::PointerButton::left});
        require(e.cursor == 0, "RTL right edge maps to logical start");
        e.key({.keysym = XKB_KEY_Left});
        require(e.cursor == 2, "RTL visual left moves to next logical character");
        e.pointer({.kind = ui::PointerEvent::Kind::press,
                   .x = 58,
                   .y = 12,
                   .button = ui::PointerButton::left});
        require(e.cursor == 6, "RTL left edge maps to logical end");
        e.key({.keysym = XKB_KEY_Right});
        require(e.cursor == 4, "RTL visual right moves to previous logical character");
        e.select(0, 6);
        e.key({.keysym = XKB_KEY_Left});
        require(e.cursor == 6, "RTL selection collapses to visual left");
        e.key({.keysym = XKB_KEY_Left});
        require(e.cursor == 6, "RTL left edge does not bounce backwards");
        e.select(0, 6);
        e.key({.keysym = XKB_KEY_Right});
        require(e.cursor == 0, "RTL selection collapses to visual right");
        e.pointer({.kind = ui::PointerEvent::Kind::release});
        d->reset("int main() {}");
        e.select(0, 0);
        e.diagnostics = {{4, 8, "Function is missing documentation", "DOC001"},
                         {d->size(), d->size(), "Expected newline at end of file", "EOF001"}};
        draw();
        const auto prefix =
            fonts.layout_uncached("int", e.font_size, 1, ui::Typeface::monospace).width;
        e.pointer({.kind = ui::PointerEvent::Kind::press,
                   .x = 58 + prefix - 1,
                   .y = 12,
                   .button = ui::PointerButton::left,
                   .click_count = 2});
        require(e.selected() == "int",
                "Double click selects last glyph's word, not following space");
        e.pointer({.kind = ui::PointerEvent::Kind::release});
        const auto token_x =
            58 + fonts.layout_uncached("int ma", e.font_size, 1, ui::Typeface::monospace).width;
        const auto hovered = e.diagnostics_at(token_x, 12);
        require(hovered.size() == 1 && hovered.front().code == "DOC001",
                "Diagnostic hover uses exact shaped token range");
        require(e.diagnostics_at(58, 12).empty() && e.diagnostics_at(token_x, 50).empty(),
                "Diagnostic hover excludes neighbouring tokens and rows");
        const auto end_x =
            58 + fonts.layout_uncached(d->text(), e.font_size, 1, ui::Typeface::monospace).width;
        require(e.diagnostics_at(end_x, 12).size() == 1,
                "Zero-width end-of-file diagnostic has a hover target");
        e.pointer({.kind = ui::PointerEvent::Kind::motion, .x = token_x, .y = 12});
        draw();  // Exercise the wrapped tooltip renderer, including a severity and code.
        glFinish();
        rusage hover_before{}, hover_after{};
        getrusage(RUSAGE_SELF, &hover_before);
        e.diagnostics.front().message.assign(1024 * 1024, 'x');
        require(diagnostic_tooltip_text(e.diagnostics.front()).size() <= 4096,
                "Long diagnostic input is bounded before shaping");
        draw();
        glFinish();
        getrusage(RUSAGE_SELF, &hover_after);
        require(hover_after.ru_maxrss - hover_before.ru_maxrss < 64 * 1024,
                "Long diagnostic hover does not allocate hundreds of MiB");
        e.pointer({.kind = ui::PointerEvent::Kind::leave});
        e.diagnostics.clear();
        std::string scrolling;
        for (int i = 0; i < 200; ++i)
            scrolling += "A selectable line\n";
        d->reset(scrolling);
        e.select(0, 0);
        draw();
        e.pointer({.kind = ui::PointerEvent::Kind::press,
                   .x = 58,
                   .y = 12,
                   .button = ui::PointerButton::left});
        e.pointer({.kind = ui::PointerEvent::Kind::motion, .x = 120, .y = 540});
        const auto first_scroll = e.scroll;
        const auto first_cursor = e.cursor;
        require(e.needs_autoscroll(), "Pointer outside editor requests timed autoscroll");
        for (int i = 0; i < 12; ++i)
            e.autoscroll(.016F);
        require(e.scroll > first_scroll && e.cursor > first_cursor && e.anchor == 0,
                "Stationary outside pointer continues scrolling and extending selection");
        e.pointer({.kind = ui::PointerEvent::Kind::release, .button = ui::PointerButton::left});
        const auto released_scroll = e.scroll;
        require(!e.needs_autoscroll() && !e.autoscroll(.016F) && e.scroll == released_scroll,
                "Mouse release stops timed autoscroll");
        e.select(d->size(), d->size());
        draw();
        e.pointer({.kind = ui::PointerEvent::Kind::press,
                   .x = 120,
                   .y = 470,
                   .button = ui::PointerButton::left});
        e.pointer({.kind = ui::PointerEvent::Kind::motion, .x = 120, .y = -40});
        const auto bottom_scroll = e.scroll;
        for (int i = 0; i < 12; ++i)
            e.autoscroll(.016F);
        require(e.scroll < bottom_scroll, "Stationary pointer above editor scrolls upward");
        e.pointer({.kind = ui::PointerEvent::Kind::release, .button = ui::PointerButton::left});
        e.scroll = 0;
        d->reset(
            "# Editor verification\n\nJournal entries stay in ordinary Markdown.\n\nMixed text: "
            "abc אבג xyz — مرحبا\nCombining: á   Emoji: 👩‍💻\n\n```cpp\nint "
            "main() "
            "{\n "
            " "
            " "
            " "
            "return 0;\n}\n```\n\nPaste images and files as portable attachments.");
        e.select(76, 82);
        draw();
        if (argc == 2) {
            std::vector<unsigned char> pixels(800 * 500 * 4);
            glReadPixels(0, 0, 800, 500, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            std::ofstream out(argv[1], std::ios::binary);
            out << "P6\n800 500\n255\n";
            for (int y = 499; y >= 0; --y)
                for (int x = 0; x < 800; ++x)
                    out.write(reinterpret_cast<const char*>(pixels.data() + (y * 800 + x) * 4), 3);
            require(bool(out), "Screenshot write");
        }
        // Large ordinary document: reuse unchanged logical-line wrap measurements after editing.
        std::string large;
        while (large.size() < 1024 * 1024)
            large +=
                "A journal line with enough words to measure wrapping and editing "
                "responsiveness.\n";
        d->reset(large);
        e.select(0, 0);
        draw();
        std::vector<double> samples;
        for (int i = 0; i < 20; ++i) {
            const auto start = std::chrono::steady_clock::now();
            e.key({.text = "x"});
            draw();
            samples.push_back(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count());
        }
        std::ranges::sort(samples);
        rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
        std::cout
            << "Editor visual RTL checks passed; 1 MiB edit/draw CPU submission wall time: median="
            << samples[10] << " ms p95=" << samples[18]
            << " ms; peak RSS=" << usage.ru_maxrss / 1024.0 << " MiB\n";

    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
