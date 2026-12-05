#include <GLES3/gl3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <rummage/ui/offscreen.hpp>
#include <stdexcept>
#include <vector>

#include "editor/editor.hpp"

using namespace notaker;
namespace fs = std::filesystem;

namespace {
constexpr int width = 640, height = 400;
using Pixel = std::array<unsigned char, 4>;
std::vector<unsigned char> framebuffer(width * height * 4);

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

Pixel pixel(int x, int y) {
    Pixel result{};
    const auto at = (static_cast<std::size_t>(height - y - 1) * width + x) * 4;
    std::copy_n(framebuffer.data() + at, 4, result.data());
    return result;
}

void expect_background(int x, int y, ui::Color color, float opacity, const std::string& label) {
    const auto value = pixel(x, y);
    const float alpha = color.a * opacity;
    const std::array expected{color.r * alpha, color.g * alpha, color.b * alpha, alpha};
    for (std::size_t channel = 0; channel < expected.size(); ++channel)
        require(
            std::abs(static_cast<int>(value[channel]) - std::lround(expected[channel] * 255)) <= 2,
            label + " must retain premultiplied background alpha/color");
}

void screenshot(const fs::path& file) {
    const auto& bytes = framebuffer;
    std::ofstream out(file, std::ios::binary);
    out << "P6\n" << width << ' ' << height << "\n255\n";
    // Composite the real premultiplied framebuffer over a checkerboard, making
    // translucent backgrounds visible in an ordinary RGB screenshot.
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const auto at = (static_cast<std::size_t>(height - y - 1) * width + x) * 4;
            const auto checker = ((x / 24 + y / 24) % 2) ? 190 : 110;
            const auto inverse = 255 - bytes[at + 3];
            for (std::size_t channel = 0; channel < 3; ++channel) {
                const unsigned char composited = static_cast<unsigned char>(
                    std::min(255, bytes[at + channel] + (checker * inverse + 127) / 255));
                out.write(reinterpret_cast<const char*>(&composited), 1);
            }
        }
    require(bool(out), "Cannot write opacity screenshot");
}
}  // namespace

int main(int argc, char** argv) {
    try {
        ui::Offscreen context(width, height);
        ui::FontSystem fonts;
        ui::Renderer renderer(fonts);
        const Palette palette;
        Editor editor(std::make_shared<Document>(
            "# Transparent note\n\n```cpp\nint main() { return 0; }\n```\n\n"
            "The window background is translucent; text stays readable."));
        editor.focused = false;
        editor.font_size = 16;
        const ui::Rect editor_bounds{0, 80, width, height - 100};
        const fs::path output = argc > 1 ? fs::path(argv[1]) : fs::path{};
        if (!output.empty())
            fs::create_directories(output);

        // Gradients interpolate premultiplied colours and keep the same rounded
        // coverage/border as solid boxes, including on transparent windows.
        renderer.begin_frame(width, height, 1, ui::Color::rgba(0));
        renderer.draw_box({20, 20, 80, 80}, {.fill = ui::Color::rgb(0xff0000),
                                             .radius = ui::Corners::all(12),
                                             .border_width = 1,
                                             .border = ui::Color::rgb(0x00ff00),
                                             .fill_bottom = ui::Color::rgba(0x0000ff00)});
        renderer.draw_box({120, 20, 80, 80}, {.fill = ui::Color::rgb(0xff0000),
                                              .fill_bottom = ui::Color::rgb(0x0000ff)});
        renderer.draw_box({220, 20, 80, 80}, {.fill = ui::Color::rgb(0x123456)});
        renderer.end_frame();
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, framebuffer.data());
        const auto translucent = pixel(60, 60), opaque = pixel(160, 60);
        require(translucent[0] >= 124 && translucent[0] <= 130 && translucent[1] == 0 &&
                    translucent[2] == 0 && translucent[3] == translucent[0],
                "Transparent gradient interpolates premultiplied endpoints without colour fringe");
        require(opaque[0] >= 124 && opaque[0] <= 130 && opaque[2] >= 125 && opaque[2] <= 132 &&
                    opaque[3] == 255,
                "Opaque gradient interpolates both endpoint colours");
        require(pixel(20, 20)[3] == 0 && pixel(60, 20)[1] == 255,
                "Rounded gradient corners and solid border retain coverage");
        require(pixel(260, 25) == Pixel{0x12, 0x34, 0x56, 255} && pixel(260, 95) == pixel(260, 25),
                "Omitting gradient endpoint preserves solid rendering");

        for (const float opacity : {0.F, .4F, 1.F}) {
            renderer.begin_frame(width, height, 1, palette.background, opacity);
            renderer.fill_background({0, 0, width, height}, palette.background);
            renderer.fill_background({0, 0, width, height}, palette.background);
            renderer.fill_background({0, 0, width, 70}, palette.panel);
            renderer.push_clip({0, 0, 180, 70});
            renderer.fill_background({0, 0, width, height}, palette.raised);
            renderer.pop_clip();
            renderer.fill_rect({20, 20, 24, 24}, palette.accent);
            renderer.draw_text("Readable foreground", 208, 18, 24, palette.text);
            editor.draw(renderer, editor_bounds, palette);
            renderer.fill_background({0, height - 20, width, 20}, palette.panel);
            renderer.end_frame();
            glFinish();
            glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, framebuffer.data());

            expect_background(10, 10, palette.raised, opacity, "Clipped header");
            expect_background(195, 10, palette.panel, opacity, "Header outside clip");
            expect_background(10, 75, palette.background, opacity, "Body outside clip");
            expect_background(10, height - 10, palette.panel, opacity, "Footer");
            expect_background(width - 25, 95, palette.background, opacity, "Prose row");
            expect_background(width - 25, 169, palette.panel, opacity, "Fenced-code row");
            const auto foreground = pixel(30, 30);
            require(foreground[3] == 255, "Foreground controls must remain opaque");
            require(std::abs(static_cast<int>(foreground[0]) -
                             std::lround(palette.accent.r * 255)) <= 2,
                    "Foreground controls must keep their configured color");
            unsigned char maximum_alpha{};
            for (int y = 18; y < 50; ++y)
                for (int x = 208; x < 500; ++x)
                    maximum_alpha = std::max(maximum_alpha, pixel(x, y)[3]);
            require(maximum_alpha >= 250, "Text glyph interiors must remain opaque");
            if (!output.empty())
                screenshot(output / ("background-opacity-" +
                                     std::to_string(static_cast<int>(opacity * 100)) + ".ppm"));
        }
        std::cout << "Background opacity framebuffer checks passed: transparent/partial/opaque, "
                     "clipped replacement, editor code/prose, controls and text.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
