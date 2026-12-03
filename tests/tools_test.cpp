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
    require(notaker::code_fences("> ```py\n> x = 1\n> ```\n").empty(),
            "nested quote code is not editable top-level block");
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
    require(after_list.size() == 1 && after_list[0].language == "cpp",
            "top-level fence after nested list fence");
    require(notaker::fenced_code("x\n```\ny", "python").starts_with("````python\n"),
            "paste safely escapes embedded fences");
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
