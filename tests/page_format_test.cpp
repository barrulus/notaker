#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <notaker/markdown.hpp>
#include <notaker/page_format.hpp>
#include <stdexcept>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace notaker;
using namespace std::chrono_literals;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

std::string input() { return {std::istreambuf_iterator<char>(std::cin), {}}; }

std::string replace_all(std::string text, std::string_view from, std::string_view to) {
    std::size_t at = 0;
    while ((at = text.find(from, at)) != text.npos) {
        text.replace(at, from.size(), to);
        at += to.size();
    }
    return text;
}

int fake_formatter() {
    auto source = input();
    if (source.find("CANCEL") != source.npos) {
        std::ofstream("cancel-ready") << "ready";
        std::this_thread::sleep_for(30s);
    }
    if (source.find("FAIL") != source.npos) {
        std::cerr << "invalid syntax in this block";
        return 2;
    }
    if (source.find("EMPTY") != source.npos)
        return 0;
    if (source.find("BADUTF") != source.npos) {
        std::cout.put('\xff');
        return 0;
    }
    if (source.find("NUL") != source.npos) {
        std::cout.write("x\0y", 3);
        return 0;
    }
    if (source.find("FENCE") != source.npos) {
        std::cout << "```\n";
        return 0;
    }
    source = replace_all(std::move(source), "\r\n", "\n");
    std::cout << replace_all(std::move(source), "=1", " = 1");
    return 0;
}

std::size_t line_number(std::string_view source, std::size_t at) {
    return 1 + std::count(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(at), '\n');
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "--format")
        return fake_formatter();
    const auto root =
        fs::temp_directory_path() / ("notaker-page-format-" + std::to_string(::getpid()));
    try {
        fs::create_directories(root);
        ToolOptions options;
        options.working_directory = root;
        const auto self = fs::canonical(argv[0]).string();
        options.formatters["cpp"] = {self, "--format"};
        options.formatters["python"] = {self, "--format"};
        options.formatters["task"] = {self, "--format"};
        const std::string task_source =
            "# Tasks\r\n~~~task\r\nid: unchanged\r\ntitle: Keep value=1\r\n"
            "done: false\r\ncustom: preserve=1\r\n~~~\r\n\r\n"
            "```cpp\nint x=1;\n```\n";
        const auto task_result = format_page(task_source, "markdown", true, options);
        require(task_result.formatted == replace_all(task_source, "int x=1;", "int x = 1;") &&
                    task_result.formatted_blocks == 1 && task_result.changed_blocks == 1 &&
                    task_result.skipped_blocks == 0 && task_result.issues.empty(),
                "reserved task fences remain byte-exact even with a configured task formatter, "
                "while ordinary code still formats without spurious task warnings");
        const std::string source =
            "# Keep **prose** [link](https://example.com)\r\n\r\n"
            "```cpp\r\nint x=1;\r\n```\r\n\r\n"
            "> - ```python\r\n>   café=1\r\n>   ```\r\n\r\n"
            "```cpp\nint x=1;\n```\n\n"
            "```brainfuck\nx=1\n```\n\n"
            "```\nx=1\n```\n\n"
            "```python\nFAIL\n```\n\n"
            "```python\nvalue=1\n```\n\nTrailing prose.\n";
        const auto result = format_page(source, "markdown", true, options);
        auto expected = replace_all(source, "int x=1;", "int x = 1;");
        expected = replace_all(std::move(expected), "café=1", "café = 1");
        expected = replace_all(std::move(expected), "value=1", "value = 1");
        require(result.formatted == expected && result.formatted_blocks == 4 &&
                    result.changed_blocks == 4 && result.skipped_blocks == 3 &&
                    result.replacements.size() == 4 && result.issues.size() == 3,
                "mixed page independently formats all supported blocks, preserving failed and "
                "unknown blocks");
        require(result.issues.back().line == line_number(source, source.find("```python\nFAIL")) &&
                    result.issues.back().language == "python",
                "per-block failures carry language and source opening line");
        std::size_t old_at = 0, new_at = 0;
        for (const auto& replacement : result.replacements) {
            const auto outside = replacement.begin - old_at;
            require(source.substr(old_at, outside) == result.formatted.substr(new_at, outside),
                    "every byte outside edited fence content remains exact");
            new_at += outside + replacement.text.size();
            old_at = replacement.end;
        }
        require(source.substr(old_at) == result.formatted.substr(new_at),
                "trailing source stays exact");
        require(format_page(result.formatted, "markdown", true, options).changed_blocks == 0,
                "second page format does not introduce repeated whitespace changes");
        for (const auto token : {"café", "value", "Trailing", "brainfuck"}) {
            const auto before = source.find(token), after = result.formatted.find(token);
            require(mapped_offset(source, result.replacements, before) == after,
                    "caret stays attached to its logical token across earlier block edits");
        }
        const auto unicode_end = source.find("café") + std::string("café").size();
        require(mapped_offset(source, result.replacements, unicode_end) ==
                    result.formatted.find("café") + std::string("café").size(),
                "Unicode selection endpoint survives whitespace formatting");
        const std::string hazardous =
            "```python\nEMPTY\n```\n```cpp\nBADUTF\n```\n```python\nNUL\n```\n"
            "```cpp\nFENCE\n```\n```python\nx=1\n```\n";
        const auto guarded = format_page(hazardous, "markdown", true, options);
        require(guarded.skipped_blocks == 4 && guarded.changed_blocks == 1 &&
                    guarded.formatted == replace_all(hazardous, "x=1", "x = 1"),
                "empty, invalid, NUL, and fence-closing output cannot remove code or block other "
                "valid formatting");
        require(
            format_page("````cpp\nFENCE\n````\n", "markdown", true, options).changed_blocks == 1,
            "a shorter literal delimiter is safe inside a longer fence");
        const auto empty = format_page("```python\n```\n", "markdown", true, options);
        require(empty.formatted_blocks == 1 && empty.changed_blocks == 0,
                "successful empty code output is allowed for an empty labelled fence");
        const auto unfinished = format_page("Before\n\n~~~python\nx=1", "markdown", true, options);
        require(unfinished.formatted == "Before\n\n~~~python\nx = 1\n",
                "unfinished labelled fence remains unfinished and preserves preceding prose");
        require(format_page("```python`invalid\nx=1\n", "markdown", true, options).formatted ==
                    "```python`invalid\nx=1\n",
                "malformed delimiter remains ordinary source");
        const auto standalone = format_page("café=1\r\n", "python", false, options);
        require(standalone.formatted == "café = 1\r\n" && standalone.changed_blocks == 1,
                "standalone source retains CRLF style");
        const auto invalid = format_page(std::string("\xff"), "python", false, options);
        require(invalid.changed_blocks == 0 && invalid.skipped_blocks == 1,
                "invalid source text is never submitted for replacement");
        std::stop_source cancelled;
        cancelled.request_stop();
        require(format_page(source, "markdown", true, options, cancelled.get_token()).cancelled,
                "pre-cancelled formatting returns immediately");
        std::stop_source during;
        std::jthread cancel_when_started([&] {
            const auto deadline = std::chrono::steady_clock::now() + 5s;
            while (!fs::exists(root / "cancel-ready") &&
                   std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(1ms);
            during.request_stop();
        });
        const std::string partially_processed = "```cpp\nx=1;\n```\n```python\nCANCEL\n```\n";
        const auto stopped =
            format_page(partially_processed, "markdown", true, options, during.get_token());
        require(stopped.cancelled && stopped.formatted == partially_processed &&
                    stopped.replacements.empty() && stopped.changed_blocks == 0 &&
                    fs::exists(root / "cancel-ready"),
                "mid-page cancellation discards earlier successful replacements");
        cancel_when_started.join();
        const std::string quote_before = "value='café'\n", quote_after = "value = \"café\"\n";
        const std::vector<TextReplacement> quote_edits{{0, quote_before.size(), quote_after}};
        require(mapped_offset(quote_before, quote_edits, quote_before.find("café")) ==
                    quote_after.find("café"),
                "bounded alignment anchors Unicode tokens across changed quote characters");
        const std::string huge(2 * 1024 * 1024, 'a');
        const std::vector<TextReplacement> unrelated{
            {0, huge.size(), std::string(huge.size(), 'b')}};
        require(mapped_offset(huge, unrelated, huge.size() / 2) == huge.size() / 2,
                "unrelated large text uses bounded alignment fallback");
        require(mapped_offset("éx", {{0, 3, "日 x"}}, 1) == 0,
                "mapping an old scalar-interior offset normalizes to a UTF-8 boundary");
        fs::remove_all(root);
        std::cout << "mixed-page formatting and caret mapping tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << " (fixtures " << root << ")\n";
        return 1;
    }
}
