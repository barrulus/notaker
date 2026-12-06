#include <iostream>
#include <notaker/markdown.hpp>
#include <stdexcept>
#include <string>
#include <vector>

using namespace notaker;

void require(bool value, const std::string& message) {
    if (!value)
        throw std::runtime_error(message);
}

std::vector<MarkdownRun> images(const MarkdownDocument& parsed) {
    std::vector<MarkdownRun> result;
    for (const auto& block : parsed.blocks)
        for (const auto& run : block.runs)
            if (run.flags & image)
                result.push_back(run);
    return result;
}

int main() {
    try {
        for (const auto& token : std::vector<std::string>{
                 "![photo](photo.png)", "![](photo.png)", "![写真](photos/%E7%8C%AB.png)",
                 "![a \\] bracket](x.png)", "![a [nested] label](x.png)",
                 "![**bold** *label*](x.png)", "![`a]b`](x.png)", "![entity &amp; label](x.png)",
                 "![photo](folder/a(b).png)", "![photo](folder/a\\(b\\).png)",
                 "![photo](<folder/a b.png>)", "![photo](x.png \"a ) title\")",
                 "![photo](x.png 'title')", "![photo](x.png (title))",
                 "![photo](\r\n x.png\r\n \"title\"\r\n)"}) {
            for (const std::string newline : {"\n", "\r\n"}) {
                const auto source =
                    "Before **text** " + token + " after" + newline + newline + "Tail";
                const auto parsed = parse_markdown(source);
                const auto found = images(parsed);
                require(found.size() == 1, "Expected one image: " + token);
                const auto& run = found.front();
                require(run.source_begin.has_value(), "Missing image mapping: " + token);
                require(
                    source.substr(*run.source_begin, run.source_end - *run.source_begin) == token,
                    "Image mapping includes unrelated text: " + token);
                require(parsed.blocks.front().source_begin == 0 &&
                            parsed.blocks.front().source_end == source.find(" after") + 6,
                        "Mixed paragraph ranges include image and both prose sides");
            }
            const auto parsed = parse_markdown(token);
            const auto found = images(parsed);
            require(found.size() == 1 && found[0].source_begin == 0 &&
                        found[0].source_end == token.size() &&
                        parsed.blocks.front().source_begin == 0 &&
                        parsed.blocks.front().source_end == token.size(),
                    "Standalone image owns its exact source block: " + token);
        }

        const std::string duplicate = "`![same](x.png)` ![same](x.png) and ![same](x.png)";
        const auto duplicate_images = images(parse_markdown(duplicate));
        require(duplicate_images.size() == 2 && duplicate_images[0].source_begin == 17 &&
                    duplicate_images[1].source_begin == 36,
                "Repeated images use their own source location and ignore inline code");

        const std::string escaped = "\\![literal](x.png) ![actual](x.png)";
        const auto escaped_images = images(parse_markdown(escaped));
        require(escaped_images.size() == 1 &&
                    escaped_images[0].source_begin == escaped.find("![actual]"),
                "Escaped image syntax is not mistaken for a displayed image");

        for (const std::string token : {"![photo][asset]", "![asset][]", "![asset]"}) {
            const std::string definitions = "[asset]: image.png \"title\"\n\n";
            for (bool definition_first : {false, true}) {
                const auto source = definition_first
                                        ? definitions + "Before " + token + " after"
                                        : "Before " + token + " after\n\n" + definitions;
                const auto found = images(parse_markdown(source));
                require(found.size() == 1 && found[0].source_begin == source.find(token) &&
                            found[0].source_end == source.find(token) + token.size() &&
                            found[0].target == "image.png",
                        "Reference image maps its use, not its definition: " + token);
            }
        }

        const auto formatted = images(parse_markdown("![**bold** &amp; café](photo.png)"));
        require(formatted.size() == 1 && formatted[0].text == "bold & café" &&
                    formatted[0].target == "photo.png",
                "Source mapping preserves decoded alternative text and target");
        require(parse_markdown("![photo](photo.png)").inline_sources.empty(),
                "Image tokens are not formatting wrappers");

        for (const std::string suffix : {"[unknown]", "(invalid destination)", " [unknown]"}) {
            const auto source = "![asset]" + suffix + "\n\n[asset]: image.png\n";
            const auto found = images(parse_markdown(source));
            require(found.empty() ||
                        (found.size() == 1 && (!found[0].source_begin || found[0].source_end == 8)),
                    "Unresolved reference suffix must remain ordinary text: " + suffix);
        }

        const auto empty_reference = images(parse_markdown("![][asset]\n\n[asset]: image.png\n"));
        require(empty_reference.size() == 1 && !empty_reference[0].source_begin,
                "An image without any reliable source anchor stays unmapped");

        std::cout << "Image source ranges preserve image syntax and surrounding prose\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
