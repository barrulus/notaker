#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <notaker/markdown.hpp>
#include <notaker/tools.hpp>
#include <stdexcept>
#include <thread>
#include <unistd.h>

namespace {
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void markdown_tests() {
    const auto shopping = notaker::parse_markdown(
        "Things we need to get:\n\n- [ ] Stocking fillers\n"
        "- [ ] Face masks for Emma\n- [x] Gift cards for the boys\n");
    require(shopping.blocks.size() == 4 &&
                shopping.blocks[0].text == "Things we need to get:",
            "tight checklist items must not merge into the preceding paragraph");
    for (std::size_t i = 1; i < shopping.blocks.size(); ++i)
        require(shopping.blocks[i].kind == notaker::BlockKind::list_item &&
                    shopping.blocks[i].task_checked == (i == 3),
                "checklist items retain their own checked state");
    require(shopping.blocks[1].text == "Stocking fillers" &&
                shopping.blocks[2].text == "Face masks for Emma" &&
                shopping.blocks[3].text == "Gift cards for the boys",
            "checkbox markers are separate from item text");
    for (const auto& source : {"- [ ] **One**\n- [X] [Two](#two)\n",
                               "- [ ] **One**\n\n- [X] [Two](#two)\n",
                               "- [ ] **One**\r\n- [X] [Two](#two)\r\n"}) {
        const auto list = notaker::parse_markdown(source);
        require(list.blocks.size() == 2 && list.blocks[0].task_checked == false &&
                    list.blocks[1].task_checked == true &&
                    list.blocks[0].runs.front().flags == notaker::strong &&
                    list.blocks[1].runs.front().target == "#two",
                "tight, loose and CRLF checklists preserve inline styles and links");
    }
    const auto nested = notaker::parse_markdown(
        "- [ ] Parent\n  - [x] Child\n- [ ] Sibling\n\nAfter.\n");
    require(nested.blocks.size() == 4 && nested.blocks[0].level == 1 &&
                nested.blocks[1].level == 2 && nested.blocks[2].level == 1 &&
                nested.blocks[1].task_checked == true &&
                nested.blocks[2].task_checked == false &&
                nested.blocks[3].kind == notaker::BlockKind::paragraph &&
                !nested.blocks[3].task_checked.has_value(),
            "nested checklists retain indentation and do not leak state after the list");
    const auto ordinary = notaker::parse_markdown(
        "Before.\n\n- One\n- Two\n\n0. Zero\n1. One\n\nAfter.\n");
    require(ordinary.blocks.size() == 6 && ordinary.blocks[1].text == "• One" &&
                ordinary.blocks[2].text == "• Two" && ordinary.blocks[3].text == "0. Zero" &&
                ordinary.blocks[4].text == "1. One" && ordinary.blocks[5].text == "After.",
            "tight bullet and numbered lists have separate items including zero-based lists");
    const auto paragraphs = notaker::parse_markdown(
        "- First paragraph.\n\n  Second paragraph.\n\n- Next item.\n");
    require(paragraphs.blocks.size() == 3 &&
                paragraphs.blocks[1].kind == notaker::BlockKind::paragraph &&
                paragraphs.blocks[1].text == "Second paragraph." &&
                paragraphs.blocks[2].text == "• Next item.",
            "loose list continuation paragraphs do not duplicate list markers");
    const auto quoted_item = notaker::parse_markdown("- Parent\n  > Quoted child\n- Sibling\n");
    require(quoted_item.blocks.size() == 3 && quoted_item.blocks[0].text == "• Parent" &&
                quoted_item.blocks[1].kind == notaker::BlockKind::quote &&
                quoted_item.blocks[1].text == "Quoted child" &&
                quoted_item.blocks[2].text == "• Sibling",
            "a quote inside a tight list starts a separate block");
    auto doc = notaker::parse_markdown(
        "# Title\n\nHello **bold** [site](https://example.test) "
        "![alt](../attachments/pic.png)\n\n- [x] Done\n\n```python\nx=1\n```\n");
    require(doc.blocks.front().kind == notaker::BlockKind::heading, "heading kind");
    bool link = false, image = false, bold = false;
    for (const auto& b : doc.blocks)
        for (const auto& r : b.runs) {
            link |= r.target == "https://example.test" && (r.flags & notaker::link);
            image |= r.target == "../attachments/pic.png" && (r.flags & notaker::image);
            bold |= r.text == "bold" && (r.flags & notaker::strong);
        }
    require(link && image && bold, "preserve link/image targets and inline styling");
    auto empty_image = notaker::parse_markdown("![](picture.png)");
    require(!empty_image.blocks.front().runs.empty() &&
                empty_image.blocks.front().runs.front().target == "picture.png",
            "empty image alt preserves resource");
    require(doc.fences.size() == 1 && doc.fences[0].language == "python", "fenced code language");
    std::string source = "préface\n  ~~~~python\n  café=1\n  print(café)\n  ~~~~~\n";
    auto fence = notaker::code_fence_at(source, source.find("print"));
    require(fence && fence->closed, "tilde fence supports longer closer");
    auto code = notaker::fence_text(source, *fence);
    require(code == "café=1\nprint(café)\n", "strip fence indentation");
    require(
        notaker::fence_source_offset(source, *fence, code.find("print")) == source.find("print"),
        "map stripped source offset");
    require(notaker::fence_replacement(*fence, "a = 1\nb = 2") == "  a = 1\n  b = 2\n",
            "restore indentation and final newline");
    require(notaker::code_fences("```py\nx = 1\n").front().closed == false, "unclosed code fence");
    const std::string incomplete = "```py\nx = 1";
    require(notaker::code_fence_at(incomplete, incomplete.size()).has_value(),
            "caret at EOF remains inside unfinished fenced block");
    require(notaker::code_fences("    ```py\n    x = 1\n    ```\n").empty(),
            "indented code is not fenced tool input");
    require(notaker::code_fences("> ```py\n> x = 1\n> ```\n").size() == 1,
            "nested quote code is editable");
    std::string unfinished;
    for (int i = 0; i < 8000; ++i)
        unfinished += "```python\nx = 1\n";
    require(notaker::code_fences(unfinished).size() == 1,
            "many literal fences inside one unclosed block");
    const auto literal_fence = notaker::code_fences("~~~text\n```cpp\nint x;\n```\n~~~\n");
    require(literal_fence.size() == 1 && literal_fence.front().language == "text",
            "fence-like code text cannot become a nested tool range");
    const auto after_list =
        notaker::code_fences("- ```python\n  x=1\n  ```\n\n```cpp\nint x;\n```\n");
    require(after_list.size() == 2 && after_list[0].language == "python" &&
                after_list[1].language == "cpp",
            "top-level fence after nested list fence");
    require(notaker::fenced_code("x\n```\ny", "python").starts_with("````python\n"),
            "paste safely escapes embedded fences");
}

void nested_fence_tests() {
    const std::vector<std::pair<std::string, std::string>> cases{
        {"- ```python\n\té='😀'\n  ```\n", "  é='😀'\n"},
        {"> ```python\n> é='😀'\n> print(é)\n> ```\n", "é='😀'\nprint(é)\n"},
        {"- ```python\n  é='😀'\n  print(é)\n  ```\n", "é='😀'\nprint(é)\n"},
        {"> - ```python\n>   é='😀'\n>\n>   print(é)\n>   ```\n", "é='😀'\n\nprint(é)\n"},
        {"1. Item\n   > ```python\n   > é='😀'\n   > print(é)\n   > ```\n", "é='😀'\nprint(é)\n"},
        {"- > - ```python\n  >   é='😀'\n  >   print(é)\n  >   ```\n", "é='😀'\nprint(é)\n"},
        {"- Item\n\n    ~~~~python\n    é='😀'\n    print(é)\n    ~~~~~\n", "é='😀'\nprint(é)\n"},
        {"> ```python\r\n> é='😀'\r\n> print(é)\r\n> ```\r\n", "é='😀'\nprint(é)\n"},
        {"- ```python\n  \té='😀'\n  ```\n", "  é='😀'\n"},
        {"> ```python\n> é='😀'", "é='😀'\n"},
        {"> ```python\n> é='😀'\n\nafter\n", "é='😀'\n"},
    };
    for (const auto& [source, expected] : cases) {
        const auto fences = notaker::code_fences(source);
        require(fences.size() == 1, "nested fixture has exactly one tool block");
        const auto& fence = fences.front();
        const auto code = notaker::fence_text(source, fence);
        require(code == expected,
                "nested extraction follows CommonMark containers and indentation");
        require(notaker::fence_source_offset(source, fence, code.find("é")) == source.find("é"),
                "nested Unicode byte maps to source");
        require(notaker::fence_source_offset(source, fence, code.find("😀")) == source.find("😀"),
                "nested astral byte maps to source");
        require(notaker::fence_replacement(fence, code) == fence.original_content,
                "unchanged formatter preserves original prefixes, tabs, CRLF and EOF");
        const std::string formatted = "é = '😀'\nprint(é)\nprint('more')\n";
        auto changed = source;
        const auto replacement = notaker::fence_replacement(fence, formatted);
        changed.replace(fence.content_begin, fence.content_end - fence.content_begin, replacement);
        require(changed.substr(0, fence.content_begin) == source.substr(0, fence.content_begin) &&
                    changed.substr(fence.content_begin + replacement.size()) ==
                        source.substr(fence.content_end),
                "formatting preserves every byte outside targeted code content");
        const auto updated = notaker::code_fences(changed);
        require(updated.size() == 1 && notaker::fence_text(changed, updated.front()) == formatted,
                "formatted new lines retain nested list/quote context");
    }
    const auto empty = notaker::code_fences("- - ```\n- ```\n  ```\n");
    require(empty.size() == 2 && !empty.front().closed && empty.back().closed,
            "empty nested fence ending at sibling list does not consume sibling opener");
    const auto dedented_empty = notaker::code_fences("- - ```\n  ```\n  ```\n");
    require(dedented_empty.size() == 2 && dedented_empty[0].closed && !dedented_empty[1].closed &&
                dedented_empty[1].open_begin == 14,
            "MD4C consumes dedented closing fence before opening the next outer-list fence");
    const auto empty_top = notaker::code_fences("```\n```\n\n> ```\n>\n> ```\n");
    require(empty_top.size() == 2 && empty_top[0].text.empty() && empty_top[1].text == "\n",
            "info-less empty and blank quote fences have exact ranges");
    const std::string boundary = "- ```python\n  x=1\n\nafter\n\n```cpp\nint y;\n```\n";
    const auto separate = notaker::code_fences(boundary);
    require(!notaker::code_fence_at(boundary, boundary.find("after")),
            "caret at container boundary belongs to following prose, not unfinished fence");
    require(separate.size() == 2 && !separate[0].closed && separate[1].closed,
            "unclosed list fence stops at container boundary before top-level fence");
}

void fence_container_matrix_tests() {
    const std::vector<std::pair<std::string, std::string>> containers{
        {"", ""},         {"> ", "> "},           {"- ", "  "},
        {"- - ", "    "}, {"> - ", ">   "},       {"- > ", "  > "},
        {"1. ", "   "},   {"1. 10. ", "       "}, {"> - > ", ">   > "},
        {"-\t", "\t"}};
    const auto verify = [](const std::string& source) {
        const auto document = notaker::parse_markdown(source);
        std::vector<std::string> payloads;
        for (const auto& block : document.blocks)
            if (block.kind == notaker::BlockKind::code)
                payloads.push_back(block.text);
        require(document.fences.size() == payloads.size(),
                "container matrix maps every fenced parser block");
        for (std::size_t i = 0; i < payloads.size(); ++i) {
            const auto& fence = document.fences[i];
            require(fence.text == payloads[i],
                    "container matrix payload agrees with preview parser");
            if (!fence.source_verified) {
                bool rejected = false;
                try {
                    (void)notaker::fence_replacement(fence, "y\nz\n");
                } catch (const std::runtime_error&) {
                    rejected = true;
                }
                require(
                    rejected &&
                        notaker::fence_replacement(fence, fence.text) == fence.original_content,
                    "ambiguous empty unlabelled fences refuse mutation but preserve no-op bytes");
                continue;
            }
            auto edited = source;
            edited.replace(fence.content_begin, fence.content_end - fence.content_begin,
                           notaker::fence_replacement(fence, "y\nz\n"));
            const auto updated = notaker::parse_markdown(edited);
            std::vector<std::string> after;
            for (const auto& block : updated.blocks)
                if (block.kind == notaker::BlockKind::code)
                    after.push_back(block.text);
            require(after.size() == payloads.size() && after[i] == "y\nz\n",
                    "container matrix replacement changes only intended parser block");
        }
    };
    for (const auto& [opening, prefix] : containers) {
        for (const auto content : {"", "\n", "x\n", "  x\n", "\tx\n", "\n  x\n\n"}) {
            for (const auto marker : {"```", "~~~python"}) {
                for (bool closed : {true, false}) {
                    auto source = opening + marker + "\n";
                    for (std::string_view remaining = content; !remaining.empty();) {
                        const auto newline = remaining.find('\n');
                        source += prefix + std::string(remaining.substr(0, newline)) + "\n";
                        remaining.remove_prefix(newline + 1);
                    }
                    if (closed)
                        source += prefix + (marker[0] == '`' ? "```" : "~~~") + "\n";
                    verify(source);
                }
            }
        }
        for (const auto& [next_opening, next_prefix] : containers)
            for (const auto content : {"", "x\n"})
                verify(opening + "```\n" + (*content ? prefix + content : "") + next_opening +
                       "```\n" + next_prefix + "```\n");
    }
}

void fence_source_safety_tests() {
    for (const std::string source :
         {"  >   ```python\n\t```\n```\n", "  >   ```python\n  >   x\n  >   ```\n",
          "- >   ```python\n  >   x\n  >   ```\n"}) {
        auto fences = notaker::code_fences(source);
        require(!fences.empty() && fences.front().source_verified,
                "labelled quoted opener has a verified source location");
        auto edited = source;
        edited.replace(fences.front().content_begin,
                       fences.front().content_end - fences.front().content_begin,
                       notaker::fence_replacement(fences.front(), "y\nz\n"));
        const auto changed = notaker::code_fences(edited);
        require(changed.size() == fences.size() && changed.front().text == "y\nz\n",
                "quoted padding is not repeated as formatter-added code indentation");
    }
    const std::string ambiguous = ">   x\n    ```\n\t```\n- > ```\n";
    const auto fences = notaker::code_fences(ambiguous);
    require(fences.size() == 1 && !fences.front().source_verified,
            "synthetic inline-code callbacks cannot certify empty fence source offsets");
    bool rejected = false;
    try {
        (void)notaker::fence_replacement(fences.front(), "must not replace prose\n");
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    require(rejected, "ambiguous empty fence replacement is explicitly refused");
    const auto encoded = notaker::code_fences("```py&#116;hon\nprint(1)\n```\n");
    require(encoded.size() == 1 && encoded.front().language == "python",
            "tool language decodes info-string entities consistently with preview");
}

void heading_tests() {
    const auto entities = notaker::parse_markdown(
        "# Caf&eacute; &amp; &#x6771;&#20140; &CounterClockwiseContourIntegral;\n\n"
        "[link](#caf&eacute;-%E6%9D%B1%E4%BA%AC) ![&lt;alt&gt;](a&amp;b.png)\n\n"
        "`&amp;`\n\n```text\n&amp;\n```\n");
    require(entities.blocks[0].text == "Café & 東京 ∳" && entities.blocks[0].id == "café-東京",
            "all named and numeric entities decode before heading ID generation");
    require(entities.blocks[1].runs[0].target == "#café-%E6%9D%B1%E4%BA%AC" &&
                notaker::find_heading(entities, entities.blocks[1].runs[0].target) == 0,
            "entity-containing anchor destinations resolve to rendered heading");
    const auto image =
        std::find_if(entities.blocks[1].runs.begin(), entities.blocks[1].runs.end(),
                     [](const auto& run) { return run.flags & notaker::RunFlag::image; });
    require(
        image != entities.blocks[1].runs.end() && image->text == "<alt>" &&
            image->target == "a&b.png",
        "image alternate text and resource attributes decode entities without executing markup");
    require(entities.blocks[2].text == "&amp;" && entities.blocks[3].text == "&amp;\n",
            "code payloads keep literal entity source");

    const auto doc = notaker::parse_markdown(
        "# Hello **World**!\n\n## Hello World\n\n## Hello World-1\n\nCafé 東京\n===\n\n> # Quoted "
        "`code`\n\n# !!!\n");
    require(doc.blocks[0].id == "hello-world" && doc.blocks[1].id == "hello-world-1" &&
                doc.blocks[2].id == "hello-world-1-1",
            "heading IDs avoid duplicate and explicit suffix collisions");
    require(notaker::find_heading(doc, "#caf%C3%A9-%E6%9D%B1%E4%BA%AC") == 3,
            "percent-encoded Unicode fragment finds setext heading");
    require(notaker::find_heading(doc, "quoted-code") == 4,
            "nested heading anchors use rendered inline text");
    require(notaker::find_heading(doc, "section") == 5,
            "punctuation-only heading has usable fallback");
    require(!notaker::find_heading(doc, "missing") && !notaker::find_heading(doc, "#") &&
                !notaker::find_heading(doc, "%GG"),
            "invalid/missing anchors fail explicitly");
    require(notaker::heading_anchor("  ÉTÉ\t東京 — Code!  ") == "été-東京-code",
            "Unicode headings lowercase and normalize whitespace without losing letters");
}

void highlight_tests() {
    const std::string cpp = "int main() { // return 42\n return \"hello\"; /* text */ }";
    auto spans = notaker::highlight_code(cpp, "cpp");
    bool keyword = false, string = false, comment = false, type = false;
    for (const auto& span : spans) {
        keyword |= span.kind == notaker::SyntaxKind::keyword;
        string |= span.kind == notaker::SyntaxKind::string;
        comment |= span.kind == notaker::SyntaxKind::comment;
        type |= span.kind == notaker::SyntaxKind::type;
    }
    require(keyword && string && comment && type, "C++ token styles");
    const auto python =
        notaker::highlight_code("def f():\n  \"\"\"doc\ntext\"\"\"\n  return 42 # hi", "python");
    require(std::any_of(python.begin(), python.end(),
                        [](auto span) { return span.kind == notaker::SyntaxKind::number; }),
            "Python numeric token");
    auto markdown = notaker::highlight_document("# Title\n\n```cpp\nreturn 42;\n```\n");
    for (std::size_t i = 1; i < markdown.size(); ++i)
        require(markdown[i].begin >= markdown[i - 1].end, "sorted non-overlapping source styles");
    auto kind_at = [](std::string_view code, std::string_view lang, std::size_t offset) {
        const auto tokens = notaker::highlight_code(code, lang);
        std::size_t end = 0;
        for (const auto& token : tokens) {
            require(token.begin >= end && token.end <= code.size() && token.begin < token.end,
                    "highlighter returns sorted valid byte spans");
            end = token.end;
        }
        for (const auto& token : tokens)
            if (token.begin <= offset && offset < token.end)
                return token.kind;
        return notaker::SyntaxKind::plain;
    };
    using Kind = notaker::SyntaxKind;
    const std::string lua = "--[[ multi\nline comment ]]\nlocal value = 42\n";
    require(kind_at(lua, "lua", lua.find("line comment")) == Kind::comment,
            "Lua multiline comments use their language grammar");
    const std::string js = "const greeting = `hello café`;\n";
    require(kind_at(js, "js", js.find("café")) == Kind::string,
            "JavaScript template strings and UTF-8 byte ranges");
    require(kind_at("SELECT value FROM items", "sql", 0) == Kind::keyword,
            "SQL keyword highlighting");
    require(kind_at("interface User { name: string }", "typescript", 0) == Kind::keyword,
            "TypeScript grammar is bundled");
    require(kind_at("# comment\n{ value = 42; }", "nix", 2) == Kind::comment,
            "Nix grammar is bundled");
    require(kind_at("package main\n", "go", 0) == Kind::keyword,
            "Go highlighting works without a formatter adapter");
    require(notaker::highlight_code("return 42; // text", "unknown-language").empty(),
            "unknown languages remain plain text");
    require(notaker::highlight_code(std::string("bad\xff", 4), "cpp").empty(),
            "invalid UTF-8 never crosses the highlighting ABI");
    const std::string nested = "> ```lua\n> --[[ café\n> comment ]]\n> ```\n";
    const auto nested_spans = notaker::highlight_document(nested);
    require(std::any_of(nested_spans.begin(), nested_spans.end(),
                        [&](const auto& span) {
                            return span.kind == Kind::comment &&
                                   span.begin <= nested.find("comment") &&
                                   span.end > nested.find("comment");
                        }),
            "grammar spans map back through nested Markdown prefixes");
}

void coordinate_tests() {
    std::string s = "café😀x\nnext";
    require(notaker::source_offset(s, 0, 5) == 9, "unicode scalar to byte mapping");
    require(notaker::source_offset(s, 0, 5, notaker::PositionEncoding::utf16) == 5,
            "UTF16 surrogate middle clamps");
    require(notaker::source_offset(s, 0, 6, notaker::PositionEncoding::utf16) == 9,
            "UTF16 astral character mapping");
    require(notaker::source_offset(s, 1, 2) == 13, "line offset");
    require(notaker::source_offset(s, 99, 99) == s.size(), "out-of-range line");
    require(notaker::source_offset(s, 0, 4, notaker::PositionEncoding::utf8) == 3,
            "UTF8 column boundary");
}

void process_tests(const std::string& self) {
    notaker::ProcessRequest req;
    req.argv = {self, "--echo"};
    req.input = std::string(200000, 'x') + "\n$(echo not-a-shell)";
    auto result = notaker::run_process(req);
    require(result.ok() && result.output == req.input, "large stdin/stdout transfer without shell");
    req.argv = {self, "--stderr"};
    req.input.clear();
    result = notaker::run_process(req);
    require(result.exit_code == 3 && result.error_output == "problem", "stderr and exit code");
    req.argv = {"/notaker-tool-that-does-not-exist"};
    require(!notaker::run_process(req).error.empty(), "missing tool reports spawn failure");
    req.argv = {self, "--sleep"};
    req.timeout = std::chrono::milliseconds(50);
    require(notaker::run_process(req).timed_out, "timeout kills and reaps process");
    req.timeout = std::chrono::seconds(2);
    std::stop_source cancel;
    std::jthread thread([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        cancel.request_stop();
    });
    require(notaker::run_process(req, cancel.get_token()).cancelled,
            "cancellation kills and reaps process");
    req.argv = {self, "--flood"};
    req.output_limit = 1024;
    result = notaker::run_process(req);
    require(
        result.output_limit_exceeded && result.output.size() + result.error_output.size() <= 1024,
        "bounded tool output");
    req.argv = {self, "--early-exit"};
    req.input = std::string(200000, 'x');
    req.output_limit = 1024 * 1024;
    require(notaker::run_process(req).exit_code == 0,
            "closed stdin does not deliver fatal SIGPIPE");
}

void adapter_tests(const std::string& self) {
    notaker::ToolOptions options;
    options.ruff = self;
    options.clang_format = self;
    auto checked = notaker::check_code("python", "café😀x", options);
    require(checked.success && checked.diagnostics.size() == 1, "parse checker diagnostics");
    require(checked.diagnostics[0].begin == 9 && checked.diagnostics[0].end == 10,
            "checker scalar column mapping");
    const std::string nested = "> - ```python\n>   café😀x\n>   ```\n";
    const auto fence = notaker::code_fences(nested).front();
    const auto nested_check =
        notaker::check_code("python", notaker::fence_text(nested, fence), options);
    require(nested_check.success &&
                notaker::fence_source_offset(
                    nested, fence, nested_check.diagnostics.front().begin) == nested.find('x'),
            "fake tool Unicode diagnostic maps through nested container prefixes");
    const std::string nested_cpp = "before\n\n> - ```cpp\n>   int x=1;\n>   ```\nafter\n";
    const auto cpp_fence = notaker::code_fences(nested_cpp).front();
    const auto nested_format =
        notaker::format_code("cpp", notaker::fence_text(nested_cpp, cpp_fence), options);
    const auto nested_replacement = notaker::fence_replacement(cpp_fence, nested_format.formatted);
    require(nested_format.success && nested_replacement == ">   int x = 1;\n",
            "fake formatter output restores quote/list continuation prefix");
    auto formatted = notaker::format_code("cpp", "int x=1;", options);
    require(formatted.success && formatted.formatted == "int x = 1;\n", "formatter result");
    require(!notaker::format_code("cpp", "invalid-utf8", options).success,
            "invalid UTF8 formatter output rejected");
    require(!notaker::check_code("cpp", "int x;", options).success,
            "unsupported checking is not false success");
}

void real_tools_tests() {
    auto checked = notaker::check_code("python", "print(missing_name)\n");
    require(checked.success && checked.diagnostics.size() == 1, "real Ruff checker");
    const std::string unicode_source = "é = '😀'; print(missing)\n";
    const auto unicode_check = notaker::check_code("python", unicode_source);
    require(unicode_check.success && unicode_check.diagnostics.size() == 1 &&
                unicode_check.diagnostics.front().begin == unicode_source.find("missing"),
            "real Ruff Unicode column mapping");
    const std::string nested_python =
        "> 1. ```python\r\n>    é = '😀'; print(missing)\r\n>    ```\r\n";
    const auto python_fence = notaker::code_fences(nested_python).front();
    const auto nested_check =
        notaker::check_code("python", notaker::fence_text(nested_python, python_fence));
    require(nested_check.success && nested_check.diagnostics.size() == 1 &&
                notaker::fence_source_offset(nested_python, python_fence,
                                             nested_check.diagnostics.front().begin) ==
                    nested_python.find("missing"),
            "real Ruff diagnostic maps Unicode nested ordered-list quote with CRLF");
    const std::string nested_cpp =
        "lead\n\n- > ```cpp\n  > int main(){return 0;}\n  > ```\n\ntail\n";
    const auto cpp_fence = notaker::code_fences(nested_cpp).front();
    const auto nested_format =
        notaker::format_code("cpp", notaker::fence_text(nested_cpp, cpp_fence));
    auto edited = nested_cpp;
    const auto replacement = notaker::fence_replacement(cpp_fence, nested_format.formatted);
    edited.replace(cpp_fence.content_begin, cpp_fence.content_end - cpp_fence.content_begin,
                   replacement);
    const auto parsed = notaker::code_fences(edited);
    require(nested_format.success && parsed.size() == 1 &&
                parsed.front().text == nested_format.formatted &&
                edited.substr(0, cpp_fence.content_begin) ==
                    nested_cpp.substr(0, cpp_fence.content_begin) &&
                edited.substr(cpp_fence.content_begin + replacement.size()) ==
                    nested_cpp.substr(cpp_fence.content_end),
            "real clang-format preserves nested fence structure and every surrounding byte");
    auto formatted = notaker::format_code("cpp", "int main(){return 0;}");
    require(formatted.success && formatted.formatted.find("return 0;") != std::string::npos,
            "real clang-format");
    notaker::LspOptions options;
    options.argv = {"clangd", "--background-index=false", "--log=error"};
    options.working_directory = "/tmp";
    auto semantic = notaker::lsp_check("cpp", "int main() { return missing_name; }\n", options);
    if (!semantic.success)
        throw std::runtime_error("real clangd: " + semantic.message);
    require(!semantic.diagnostics.empty(), "real clangd diagnostic");
    notaker::LanguageServerSession live_cpp("cpp", options);
    require(live_cpp.check("int main() { return missing_name; }\n", 1).success,
            "real persistent clangd initialization");
    const auto repaired = live_cpp.check("int main() { return 0; }\n", 2);
    if (!repaired.success)
        throw std::runtime_error("real persistent clangd: " + repaired.message);
    require(repaired.diagnostics.empty(), "real clangd clears resolved diagnostics");
    options.argv = {"ruff", "server"};
    notaker::LanguageServerSession live_python("python", options);
    const auto python = live_python.check("print(missing_name)\n", 1);
    if (!python.success)
        throw std::runtime_error("real Ruff server: " + python.message);
    const auto python_fixed = live_python.check("print('ok')\n", 2);
    if (!python_fixed.success)
        throw std::runtime_error("real Ruff server update: " + python_fixed.message);
    require(python_fixed.diagnostics.empty(), "real Ruff server clears resolved diagnostics");
}

void lsp_tests(const std::string& self) {
    notaker::LspOptions options;
    options.argv = {self, "--lsp"};
    auto check = notaker::lsp_check("cpp", "café😀x", options);
    if (!check.success)
        throw std::runtime_error("LSP: " + check.message);
    require(check.diagnostics.size() == 1, "LSP diagnostics protocol handshake");
    require(check.diagnostics.front().begin == 9 && check.diagnostics.front().end == 10,
            "LSP UTF16 negotiated diagnostic coordinates");
    auto format = notaker::lsp_format("cpp", "café😀x", options);
    require(format.success && format.formatted == "café😀y", "LSP formatting edits");
    notaker::LanguageServerSession persistent("cpp", options);
    require(persistent.check("café😀x", 1).success, "persistent LSP first check");
    const auto updated = persistent.check("café😀y", 2);
    require(updated.success && updated.diagnostics.front().message == "Incremental update accepted",
            "persistent incremental UTF16 update");
    require(persistent.check("café😀y", 3).success, "unchanged content reuses diagnostics");
    const auto crash = persistent.check("café😀!crash", 4);
    require(!crash.success, "server crash reported");
    const auto restarted = persistent.check("café😀x", 5);
    require(restarted.success && restarted.diagnostics.front().code == "42",
            "server restarted after crash");
    persistent.close();
    require(persistent.format("café😀x", 6).success, "persistent format initializes server");
    require(persistent.check("café😀x", 6).success,
            "diagnostics retained while waiting for formatting response");
    persistent.close();
    options.argv = {self, "--lsp-full"};
    notaker::LanguageServerSession full("cpp", options);
    require(full.check("café😀x", 1).success, "full-sync server initialization");
    const auto full_update = full.check("café😀y", 2);
    require(
        full_update.success && full_update.diagnostics.front().message == "Full update accepted",
        "negotiated full document update");
    std::stop_source stopped;
    stopped.request_stop();
    require(!full.check("café😀z", 3, stopped.get_token()).success,
            "persistent request cancellation");
    require(full.check("café😀x", 4).success, "persistent restart after cancellation");
    full.close();
    options.argv = {self, "--lsp-invalid-edit"};
    require(!notaker::lsp_format("cpp", "text", options).success,
            "out-of-range formatting edits rejected");
    options.argv = {self, "--lsp-inserts"};
    const auto insertions = notaker::lsp_format("cpp", "café😀x", options);
    require(insertions.success && insertions.formatted == "café😀ABx",
            "same-position LSP insertion order");
    options.argv = {self, "--lsp-bad"};
    require(!notaker::lsp_check("cpp", "x", options).success, "malformed LSP frame rejected");
    options.argv = {self, "--sleep"};
    options.timeout = std::chrono::milliseconds(50);
    require(!notaker::lsp_check("cpp", "x", options).success, "LSP timeout");
}

int fake_lsp(bool full_sync = false, bool invalid_edit = false, bool insertions = false) {
    using Json = nlohmann::json;
    auto send = [](const Json& value) {
        const auto body = value.dump();
        // Fragment the header/body to exercise stream framing.
        std::cout << "Content-Length: " << body.size() << "\r\n\r\n"
                  << body.substr(0, 3) << std::flush;
        std::cout << body.substr(3) << std::flush;
    };
    std::string current_uri;
    for (;;) {
        std::string line;
        std::size_t length{};
        while (std::getline(std::cin, line) && line != "\r")
            if (line.starts_with("Content-Length: "))
                length = std::stoul(line.substr(16));
        if (!std::cin || length == 0)
            return 1;
        std::string body(length, '\0');
        std::cin.read(body.data(), static_cast<std::streamsize>(length));
        auto value = Json::parse(body);
        const auto method = value.value("method", "");
        if (method == "initialize")
            send({{"jsonrpc", "2.0"},
                  {"id", value["id"]},
                  {"result",
                   {{"capabilities",
                     {{"positionEncoding", "utf-16"},
                      {"documentFormattingProvider", true},
                      {"textDocumentSync", full_sync ? 1 : 2}}}}}});
        if (method == "textDocument/didOpen") {
            auto uri = value["params"]["textDocument"]["uri"];
            current_uri = uri.get<std::string>();
            // First send an unrelated URI and a stale document version.
            send(
                {{"jsonrpc", "2.0"},
                 {"method", "textDocument/publishDiagnostics"},
                 {"params",
                  {{"uri", "file:///unrelated"}, {"version", 1}, {"diagnostics", Json::array()}}}});
            send({{"jsonrpc", "2.0"},
                  {"method", "textDocument/publishDiagnostics"},
                  {"params", {{"uri", uri}, {"version", 0}, {"diagnostics", Json::array()}}}});
            send({{"jsonrpc", "2.0"},
                  {"method", "textDocument/publishDiagnostics"},
                  {"params",
                   {{"uri", uri},
                    {"version", 1},
                    {"diagnostics", Json::array({{{"range",
                                                   {{"start", {{"line", 0}, {"character", 6}}},
                                                    {"end", {{"line", 0}, {"character", 7}}}}},
                                                  {"message", "Unknown x"},
                                                  {"severity", 1},
                                                  {"code", 42}}})}}}});
        }
        if (method == "textDocument/didChange") {
            const auto& edit = value["params"]["contentChanges"][0];
            if (edit.value("text", "") == "!crash")
                return 7;
            const bool incremental = edit.contains("range") &&
                                     edit["range"]["start"]["character"] == 6 &&
                                     edit["range"]["end"]["character"] == 7;
            send({{"jsonrpc", "2.0"},
                  {"method", "textDocument/publishDiagnostics"},
                  {"params",
                   {{"uri", current_uri},
                    {"version", value["params"]["textDocument"]["version"]},
                    {"diagnostics",
                     Json::array({{{"range",
                                    {{"start", {{"line", 0}, {"character", 6}}},
                                     {"end", {{"line", 0}, {"character", 7}}}}},
                                   {"message", incremental ? "Incremental update accepted"
                                               : full_sync && !edit.contains("range")
                                                   ? "Full update accepted"
                                                   : "Unexpected full update"},
                                   {"code", 43}}})}}}});
        }
        if (method == "textDocument/formatting" && insertions) {
            auto insertion = [](const std::string& text) {
                return Json{{"range",
                             {{"start", {{"line", 0}, {"character", 6}}},
                              {"end", {{"line", 0}, {"character", 6}}}}},
                            {"newText", text}};
            };
            send({{"jsonrpc", "2.0"},
                  {"id", value["id"]},
                  {"result", Json::array({insertion("A"), insertion("B")})}});
            continue;
        }
        if (method == "textDocument/formatting" && invalid_edit) {
            send({{"jsonrpc", "2.0"},
                  {"id", value["id"]},
                  {"result", Json::array({{{"range",
                                            {{"start", {{"line", 999}, {"character", 0}}},
                                             {"end", {{"line", 999}, {"character", 1}}}}},
                                           {"newText", "corruption"}}})}});
            continue;
        }
        if (method == "textDocument/formatting")
            send({{"jsonrpc", "2.0"},
                  {"id", value["id"]},
                  {"result", Json::array({{{"range",
                                            {{"start", {{"line", 0}, {"character", 6}}},
                                             {"end", {{"line", 0}, {"character", 7}}}}},
                                           {"newText", "y"}}})}});
        if (method == "shutdown")
            send({{"jsonrpc", "2.0"}, {"id", value["id"]}, {"result", nullptr}});
        if (method == "exit")
            return 0;
    }
}
}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) {
        const std::string mode = argv[1];
        if (mode == "--lsp")
            return fake_lsp();
        if (mode == "--lsp-inserts")
            return fake_lsp(false, false, true);
        if (mode == "--lsp-full")
            return fake_lsp(true);
        if (mode == "--lsp-invalid-edit")
            return fake_lsp(false, true);
        if (mode == "--lsp-bad") {
            std::cout << "Content-Length: nope\r\n\r\n{}" << std::flush;
            std::this_thread::sleep_for(std::chrono::seconds(1));
            return 0;
        }
        if (mode == "--echo") {
            std::cout << std::cin.rdbuf();
            return 0;
        }
        if (mode == "--stderr") {
            std::cerr << "problem";
            return 3;
        }
        if (mode == "--sleep") {
            std::this_thread::sleep_for(std::chrono::seconds(10));
            return 0;
        }
        if (mode == "--flood") {
            for (;;)
                std::cout << std::string(8192, 'x') << std::flush;
        }
        if (mode == "--early-exit")
            return 0;
        if (mode == "check") {
            std::cout
                << R"([{"code":"F821","message":"Undefined name x","location":{"row":1,"column":6},"end_location":{"row":1,"column":7}}])";
            return 1;
        }
        if (mode == "format" || mode == "--style=LLVM") {
            std::string input{std::istreambuf_iterator<char>(std::cin), {}};
            if (input == "invalid-utf8") {
                std::cout << "\xc0\xaf";
                return 0;
            }
            std::cout << "int x = 1;\n";
            return 0;
        }
        return 2;
    }
    try {
        markdown_tests();
        nested_fence_tests();
        fence_container_matrix_tests();
        fence_source_safety_tests();
        heading_tests();
        highlight_tests();
        coordinate_tests();
        process_tests(std::filesystem::canonical(argv[0]).string());
        adapter_tests(std::filesystem::canonical(argv[0]).string());
        lsp_tests(std::filesystem::canonical(argv[0]).string());
        if (std::getenv("NOTAKER_TEST_REAL_TOOLS"))
            real_tools_tests();
        std::cout << "Markdown, coordinates, process runner and adapters passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
