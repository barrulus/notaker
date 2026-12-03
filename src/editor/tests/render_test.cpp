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
