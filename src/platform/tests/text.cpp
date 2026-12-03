#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <rummage/core/accessibility.hpp>
#include <rummage/platform/accessibility.hpp>
#include <rummage/ui/text.hpp>
#include <stdexcept>
#include <string>

void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

int main() {
    try {
        setenv("NO_AT_BRIDGE", "1", 1);
        rummage::core::EventLoop loop;
        rummage::platform::Accessibility accessibility{loop};
        std::vector<int> delivered;
        accessibility.dispatch_key({}, [&] {
            delivered.push_back(1);
            accessibility.dispatch_action([&] { delivered.push_back(3); });
            delivered.push_back(2);
        });
        require(delivered == std::vector<int>{1, 2, 3},
                "No-bus input dispatch is immediate and nested actions preserve FIFO order");
        using rummage::core::text_change;
        const auto accent = text_change("café!", "cafè!");
        require(accent.byte_offset == 3 && accent.removed == "é" && accent.inserted == "è",
                "AT-SPI replacement shares UTF-8 prefix bytes");
        const auto suffix = text_change("xĀz", "xÀz");
        require(suffix.byte_offset == 1 && suffix.removed == "Ā" && suffix.inserted == "À",
                "AT-SPI replacement shares UTF-8 continuation suffix");
        const std::vector<std::string> samples{"",   "abc", "café", "日本語", "á 👩‍💻",
                                               "אבג"};
        for (const auto& before : samples)
            for (const auto& after : samples) {
                const auto delta = text_change(before, after);
                auto rebuilt = before;
                rebuilt.replace(delta.byte_offset, delta.removed.size(), delta.inserted);
                require(rebuilt == after, "AT-SPI Unicode edit reconstructs exact document");
                const auto scalar = rummage::core::text_character_offset(before, delta.byte_offset);
                require(rummage::core::text_byte_offset(before, scalar) == delta.byte_offset,
                        "AT-SPI edit begins at Unicode scalar boundary");
            }
        // The Nix check sandbox supplies these families but may omit generic aliases.
        rummage::ui::FontSystem fonts{"DejaVu Sans", "DejaVu Sans Mono"};
        const auto latin = fonts.layout_uncached("abc", 16, 1);
        require(latin.glyphs.size() == 3 && latin.glyphs.front().cluster == 0 &&
                    latin.glyphs.back().cluster == 2,
                "Latin cluster order");
        const auto hebrew = fonts.layout_uncached("אבג", 16, 1);
        require(hebrew.glyphs.size() == 3 && hebrew.glyphs[0].cluster == 4 &&
                    hebrew.glyphs[1].cluster == 2 && hebrew.glyphs[2].cluster == 0,
                "RTL cluster order");
        require(std::ranges::all_of(hebrew.glyphs, [](const auto& g) { return g.rtl; }),
                "RTL direction metadata");
        const auto mixed = fonts.layout_uncached("abc אבג xyz", 16, 1);
        const auto rtl = std::ranges::find_if(mixed.glyphs, [](const auto& g) { return g.rtl; });
        require(rtl != mixed.glyphs.end() && rtl->cluster == 8, "Mixed bidi visual run ordering");
        require(mixed.glyphs.front().cluster == 0 && mixed.glyphs.back().cluster == 13,
                "Mixed bidi preserves outer LTR runs");
        const auto tabbed = fonts.layout_uncached("a\tb", 16, 1, rummage::ui::Typeface::monospace);
        const auto spaced = fonts.layout_uncached("a   b", 16, 1, rummage::ui::Typeface::monospace);
        require(std::abs(tabbed.width - spaced.width) < .1F, "Four-column source tab expansion");
        for (const auto& text : {"مرحبا بالعالم", "á 👩‍💻", "(אבג) 123", "日本語 abc"}) {
            const auto shaped = fonts.layout_uncached(text, 16, 1.25F);
            require(std::isfinite(shaped.width) && shaped.width > 0, "Unicode shape width");
            for (const auto& glyph : shaped.glyphs)
                require(glyph.cluster < std::string(text).size(),
                        "Unicode source byte cluster bounds");
        }
        std::cout << "Native font shaping checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
