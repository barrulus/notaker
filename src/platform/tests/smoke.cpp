#include <GLES3/gl3.h>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "rummage/core/event_loop.hpp"
#include "rummage/ui/display.hpp"
#include "rummage/ui/egl_context.hpp"
#include "rummage/ui/offscreen.hpp"
#include "rummage/ui/renderer.hpp"
#include "rummage/ui/window.hpp"

using namespace rummage;

namespace {
void draw(ui::Renderer& renderer, const ui::Rect& bounds) {
    renderer.fill_rect(bounds, ui::Color::rgb(0x101820));
    renderer.draw_box({24, 24, bounds.width - 48, 76},
                      {.fill = ui::Color::rgb(0x203442), .radius = {12, 12, 12, 12}});
    renderer.draw_text("NoTaker native platform", 40, 42, 24, ui::Color::rgb(0xEAF2F8));
    renderer.draw_text("Journal   Work   Programming", 28, 120, 18, ui::Color::rgb(0x81D2B0));
    renderer.draw_text("Markdown, code, and scratch capture", 28, 160, 18,
                       ui::Color::rgb(0xD3DFEA));
    renderer.draw_text("Unicode: café — Ελληνικά — 日本語", 28, 200, 17, ui::Color::rgb(0xD3DFEA));
}

int snapshot(const std::string& path) {
    constexpr int width = 640, height = 280;
    ui::Offscreen context(width, height);
    ui::FontSystem fonts;
    ui::Renderer renderer(fonts);
    renderer.begin_frame(width, height, 1, ui::Color::rgb(0x101820));
    draw(renderer, {0, 0, width, height});
    renderer.end_frame();
    std::vector<unsigned char> pixels(width * height * 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    if (glGetError() != GL_NO_ERROR)
        throw std::runtime_error("GPU readback failed");
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    for (int y = height - 1; y >= 0; --y)
        for (int x = 0; x < width; ++x)
            out.write(reinterpret_cast<const char*>(pixels.data() + (y * width + x) * 4), 3);
    if (!out)
        throw std::runtime_error("Unable to write screenshot");
    // Non-background pixels establish that the draw and readback path both ran.
    std::size_t changed = 0;
    for (std::size_t i = 0; i < pixels.size(); i += 4)
        if (pixels[i] != 0x10 || pixels[i + 1] != 0x18 || pixels[i + 2] != 0x20)
            ++changed;
    if (changed < 1000)
        throw std::runtime_error("Frame contains no rendered content");
    std::cout << "Rendered screenshot: " << path << '\n';
    return 0;
}

int wayland() {
    core::EventLoop loop;
    ui::Display display;
    display.attach(loop);
    ui::EglContext egl(display);
    ui::FontSystem fonts;
    ui::Window main(
        display, egl, fonts,
        {.title = "NoTaker platform test", .app_id = "notaker", .width = 640, .height = 280});
    ui::Window scratch(display, egl, fonts,
                       {.title = "NoTaker scratch test",
                        .app_id = "notaker-scratch",
                        .width = 440,
                        .height = 280,
                        .min_width = 280,
                        .min_height = 180});
    int shown = 0;
    bool first_main = true, first_scratch = true;
    main.set_draw_handler(draw);
    scratch.set_draw_handler(draw);
    main.set_frame_shown_handler([&] {
        if (first_main) {
            first_main = false;
            ++shown;
        }
    });
    scratch.set_frame_shown_handler([&] {
        if (first_scratch) {
            first_scratch = false;
            ++shown;
        }
    });
    main.set_close_handler([&] { loop.quit(1); });
    scratch.set_close_handler([&] { loop.quit(1); });
    loop.add_timer(std::chrono::seconds(2), std::chrono::milliseconds(0),
                   [&] { loop.quit(shown == 2 ? 0 : 1); });
    return loop.run();
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "--wayland")
            return wayland();
        if (argc == 3 && std::string(argv[1]) == "--snapshot")
            return snapshot(argv[2]);
        std::cerr << "Usage: notaker-platform-smoke --wayland | --snapshot output.ppm\n";
        return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
