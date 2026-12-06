#include <iostream>
#include <stdexcept>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "formatted_editor.hpp"

using namespace notaker;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

int main() {
    try {
        const std::string image = "![A photo](../attachments/picture.png)";
        auto source = std::make_shared<Document>("Before " + image + " after\n\nLast");
        FormattedEditor editor(source);
        auto replace = [&](std::string_view word, std::string replacement) {
            const auto at = editor.editor.document->text().find(word);
            require(at != std::string::npos, "Prose around image remains visible");
            editor.editor.select(at, at + word.size());
            editor.insert(replacement);
        };
        replace("Before", "Start");
        replace("after", "end");
        const auto original = "Start " + image + " end\n\nLast";
        require(source->text() == original, "Editing surrounding prose preserves the image token");
        std::string opened;
        editor.open_image = [&](const std::string& target) { opened = target; };
        editor.key({.keysym = XKB_KEY_Tab});
        editor.key({.keysym = XKB_KEY_Return});
        require(opened == "../attachments/picture.png", "Open image receives its original target");
        editor.key({.keysym = XKB_KEY_Tab});
        editor.key({.keysym = XKB_KEY_Return});
        require(source->text() == "Start  end\n\nLast", "Remove deletes only the image reference");
        editor.key({.keysym = XKB_KEY_z, .modifiers = {.ctrl = true}});
        require(source->text() == original, "Image removal shares source undo");
        bool selected_source = false;
        editor.edit_source = [&] {
            selected_source =
                editor.source_anchor() == 6 && editor.source_cursor() == 6 + image.size();
        };
        for (int i = 0; i < 3; ++i)
            editor.key({.keysym = XKB_KEY_Tab});
        editor.key({.keysym = XKB_KEY_Return});
        require(selected_source, "Source action selects the complete image token");

        const auto label = editor.editor.document->text().find("Open image");
        editor.editor.select(label + 1, label + 3);
        editor.insert("");
        require(source->text() == original, "Partial image selection cannot remove its source");

        editor.can_edit = [] { return false; };
        editor.key({.keysym = XKB_KEY_Tab});
        editor.key({.keysym = XKB_KEY_Tab});
        editor.key({.keysym = XKB_KEY_Return});
        require(source->text() == original, "Protected notes cannot remove images");
        std::cout << "Live image actions and surrounding text passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
