#include <algorithm>
#include <cmath>
#include <iostream>
#include <rummage/ui/text.hpp>
#include <stdexcept>
#include <string>

void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

int main() {
    try {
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
