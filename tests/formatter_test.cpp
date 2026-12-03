#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <notaker/tools.hpp>
#include <stdexcept>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;
using nlohmann::json;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void write(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary);
    out << bytes;
    require(bool(out), "write fixture");
}

struct Temporary {
    fs::path path;

    Temporary() {
        std::string name = (fs::temp_directory_path() / "notaker-format-test-XXXXXX").string();
        auto* created = mkdtemp(name.data());
        require(created != nullptr, "temporary directory");
        path = created;
    }

    ~Temporary() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

int fake(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    std::string input{std::istreambuf_iterator<char>(std::cin), {}};
    json log{{"argv", args},
             {"input", input},
             {"cwd", fs::current_path().string()},
             {"configs", json::object()}};
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string path;
        if (args[i] == "--config-path" && i + 1 < args.size())
            path = args[i + 1];
        if (args[i].starts_with("--config-path="))
            path = args[i].substr(14);
        if (!path.empty())
            log["configs"][path] = read(path);
    }
    if (const auto* capture = std::getenv("NOTAKER_FORMATTER_CAPTURE"))
        write(capture, log.dump());
    if (std::find(args.begin(), args.end(), "--fail") != args.end()) {
        std::cerr << "fixture syntax failure";
        return 2;
    }
    if (std::find(args.begin(), args.end(), "--invalid-utf8") != args.end()) {
        std::cout << '\xff';
        return 0;
    }
    if (std::find(args.begin(), args.end(), "--wait") != args.end())
        std::this_thread::sleep_for(std::chrono::seconds(5));
    std::cout << input;
    return 0;
}

void registry() {
    for (const auto& [label, canonical] :
         std::vector<std::pair<std::string, std::string>>{{"C++", "cpp"},
                                                          {"py", "python"},
                                                          {"PYTHON3", "python"},
                                                          {" JS ", "javascript"},
                                                          {"mjs", "javascript"},
                                                          {"TS", "typescript"},
                                                          {"rs", "rust"},
                                                          {"sh", "bash"},
                                                          {"jsx", "jsx"},
                                                          {"tsx", "tsx"},
                                                          {"hxx", "cpp"}}) {
        require(notaker::canonical_language(label) == canonical, "canonical language " + label);
        require(notaker::supported_formatter(label), "supported language " + label);
    }
    for (const auto& [path, language] :
         std::vector<std::pair<std::string, std::string>>{{"note.js", "javascript"},
                                                          {"a.mjs", "javascript"},
                                                          {"a.cjs", "javascript"},
                                                          {"note.ts", "typescript"},
                                                          {"a.mts", "typescript"},
                                                          {"a.cts", "typescript"},
                                                          {"a.jsx", "jsx"},
                                                          {"a.tsx", "tsx"},
                                                          {"a.rs", "rust"},
                                                          {"a.c", "c"},
                                                          {"a.C", "cpp"},
                                                          {"a.cpp", "cpp"},
                                                          {"a.hpp", "cpp"},
                                                          {"a.zig", "zig"},
                                                          {"a.nix", "nix"},
                                                          {"a.bash", "bash"},
                                                          {"a.sh", "bash"},
                                                          {"a.lua", "lua"},
                                                          {"a.py", "python"},
                                                          {"a.pyi", "python"},
                                                          {"a.md", ""},
                                                          {"a.zsh", ""},
                                                          {"a.lisp", ""}})
        require(notaker::language_for_path(path) == language, "path language " + path);
    require(notaker::language_extension("ts") == ".ts", "typescript extension");
    require(notaker::language_extension("c") == ".c", "C extension");
    require(!notaker::supported_formatter("zsh") && !notaker::supported_formatter("lisp"),
            "excluded languages");
    require(notaker::language_extension("unknown").empty(), "unknown extension");
}

void configuration(const fs::path& root) {
    const auto path = root / "tools.json";
    require(notaker::load_tool_options(path, root).working_directory == root,
            "missing config defaults");
    write(
        path,
        R"({"biome":"my-biome","zig":"my-zig","timeout_ms":1234,"working_directory":"project","formatters":{"JS":["custom","--stdin"],"python":["custom-py"]},"servers":{}})");
    const auto options = notaker::load_tool_options(path, root);
    require(
        options.biome == "my-biome" && options.zig == "my-zig" && options.timeout.count() == 1234,
        "configured executables and timeout");
    require(options.working_directory == root / "project", "relative working directory");
    require(options.formatters.at("javascript") == std::vector<std::string>{"custom", "--stdin"},
            "canonical custom formatter");
    for (const auto& invalid : std::vector<std::string>{
             "[]", "{", R"({"timeout_ms":99})", R"({"timeout_ms":100.5})",
             R"({"timeout_ms":120001})", R"({"ruff":""})", R"({"zig":"bad\u0000exe"})",
             R"({"formatters":[]})", R"({"formatters":{"js":[]}})",
             R"({"formatters":{"js":"shell string"}})", R"({"formatters":{"js":["x",""]}})",
             R"({"formatters":{"js":["x"],"javascript":["y"]}})",
             R"({"formatters":{"bad lang":["x"]}})", std::string(65537, ' ')}) {
        write(path, invalid);
        bool failed = false;
        try {
            (void)notaker::load_tool_options(path, root);
        } catch (const std::exception&) {
            failed = true;
        }
        require(failed, "invalid config accepted: " + invalid.substr(0, 80));
    }
    write(path, json{{"formatters", {{"js", std::vector<std::string>(33, "x")}}}}.dump());
    bool failed = false;
    try {
        (void)notaker::load_tool_options(path, root);
    } catch (const std::exception&) {
        failed = true;
    }
    require(failed, "excessive argv accepted");
}

void adapters(const fs::path& root) {
    const auto executable = root / "fake-formatter";
    fs::create_symlink(fs::canonical("/proc/self/exe"), executable);
    const auto capture = root / "capture.json";
    setenv("NOTAKER_FORMATTER_CAPTURE", capture.c_str(), 1);
    notaker::ToolOptions options;
    options.clang_format = options.ruff = options.biome = options.rustfmt = options.zig =
        options.nixfmt = options.shfmt = options.stylua = executable.string();
    options.working_directory = root;
    const std::string source = "// Unicode λ € 你好\n";
    for (const std::string language : {"c", "cpp", "python", "javascript", "jsx", "typescript",
                                       "tsx", "rust", "zig", "nix", "bash", "lua"}) {
        const auto result = notaker::format_code(language, source, options);
        require(result.success && result.formatted == source,
                language + " stdin round trip: " + result.message);
        const auto log = json::parse(read(capture));
        require(log.at("input") == source && log.at("cwd") == root.string(), "stdin/cwd mismatch");
        const auto args = log.at("argv").get<std::vector<std::string>>();
        auto has = [&](const std::string& value) {
            return std::find(args.begin(), args.end(), value) != args.end();
        };
        if (language == "c" || language == "cpp")
            require(has("--style=LLVM") &&
                        has("--assume-filename=snippet" + notaker::language_extension(language)),
                    "clang dialect/isolation");
        if (language == "python")
            require(has("--isolated") && has("-"), "Ruff isolation/stdin");
        if (language == "javascript" || language == "typescript" || language == "jsx" ||
            language == "tsx")
            require(has("format") &&
                        has("--stdin-file-path=snippet" + notaker::language_extension(language)),
                    "Biome dialect/stdin");
        if (language == "rust")
            require(has("stdout") && has("skip_children=true") && has("2024"),
                    "Rust stdout/no child traversal");
        if (language == "zig")
            require(args == std::vector<std::string>{"fmt", "--stdin"}, "Zig stdin");
        if (language == "nix")
            require(args.empty(), "Nix stdin");
        if (language == "bash")
            require(args == std::vector<std::string>{"-ln", "bash", "-i", "2"},
                    "Bash isolation/dialect");
        if (language == "lua")
            require(has("--verify") && has("--no-editorconfig") && has("-"),
                    "Lua verification/stdin");
        for (const auto& [path, contents] : log.at("configs").items()) {
            require(!fs::exists(path), "temporary formatter config leaked");
            if (language == "javascript" || language == "typescript" || language == "jsx" ||
                language == "tsx")
                require(json::parse(contents.get<std::string>()).at("root") == true,
                        "Biome isolated root");
            else
                require(contents == "", "formatter configuration is not isolated");
        }
    }
    const std::string literal = "$(touch " + (root / "should-not-exist").string() + "); > result";
    options.formatters["javascript"] = {executable.string(), literal};
    require(notaker::format_code("js", source, options).success, "custom alias formatter");
    require(json::parse(read(capture)).at("argv")[0] == literal &&
                !fs::exists(root / "should-not-exist"),
            "custom command invoked a shell");
    options.formatters["javascript"] = {executable.string(), "--fail"};
    auto result = notaker::format_code("js", source, options);
    require(!result.success && result.formatted.empty() &&
                result.message.find("fixture syntax failure") != std::string::npos,
            "failed formatter exposed edits");
    options.formatters["javascript"] = {executable.string(), "--invalid-utf8"};
    require(!notaker::format_code("js", source, options).success,
            "invalid formatter UTF-8 accepted");
    options.formatters["javascript"] = {executable.string(), "--wait"};
    options.timeout = std::chrono::milliseconds(100);
    result = notaker::format_code("js", source, options);
    require(!result.success && result.message.find("timed out") != std::string::npos,
            "formatter timeout");
    std::stop_source stop;
    stop.request_stop();
    require(!notaker::format_code("js", source, options, stop.get_token()).success,
            "formatter cancellation");
    options.formatters["customlang"] = {executable.string()};
    require(notaker::format_code("CustomLang", source, options).success, "custom-only language");
    options.formatters["javascript"] = {};
    require(!notaker::format_code("js", source, options).success, "empty direct command accepted");
    options.formatters.clear();
    options.biome = (root / "missing-biome").string();
    result = notaker::format_code("js", source, options);
    require(!result.success && result.message.find("missing-biome") != std::string::npos,
            "missing formatter is not visible");
    require(!notaker::format_code("zsh", source, options).success,
            "unexpected built-in Zsh formatter");
    require(!notaker::format_code("cpp", std::string(1, '\xff'), options).success,
            "invalid source UTF-8 accepted");
    unsetenv("NOTAKER_FORMATTER_CAPTURE");
}

void real_tools(const fs::path& root) {
    const auto* mode = std::getenv("NOTAKER_TEST_REAL_FORMATTERS");
    if (!mode)
        return;
    notaker::ToolOptions options;
    options.working_directory = root;
    for (const auto* name :
         {"biome.json", "rustfmt.toml", "stylua.toml", "ruff.toml", ".clang-format"})
        write(root / name, "invalid formatter configuration := !!!\n");
    write(root / ".editorconfig", "root = true\n[*]\nindent_style = space\nindent_size = 13\n");
    write(root / "child.rs", "fn child( ){let x=1;}\n");
    const auto child = read(root / "child.rs");
    const std::vector<std::pair<std::string, std::string>> fixtures{
        {"c", "int main(void){return 0;}\n"},
        {"cpp", "int main(){int n=1;return n;}\n"},
        {"python", "items={ 'λ': [1,2,3]}\n"},
        {"javascript", "const items={label:'λ',values:[1,2,3]};\n"},
        {"typescript", "const items: number[]=[1,2,3];\n"},
        {"jsx", "const element=<div className='x'>λ</div>;\n"},
        {"tsx", "const element: JSX.Element=<div className='x'>λ</div>;\n"},
        {"rust", "mod child;\nfn main(){let items=[1,2,3];println!(\"{:?}\",items);}\n"},
        {"zig", "pub fn main() void {const x=1;_ = x;}\n"},
        {"nix", "{pkgs,...}:{name=\"λ\";items=[1 2 3];}\n"},
        {"bash", "if true;then echo 'λ';fi\n"},
        {"lua", "local items={1,2,3}\nprint(items)\n"}};
    std::size_t passed = 0;
    for (const auto& [language, source] : fixtures) {
        const auto path = root / ("snippet" + notaker::language_extension(language));
        write(path, source);
        const auto result = notaker::format_code(language, source, options);
        require(result.success, language + " real formatter: " + result.message);
        require(result.formatted != source && !result.formatted.empty(),
                language + " did not format fixture");
        const auto again = notaker::format_code(language, result.formatted, options);
        require(again.success && again.formatted == result.formatted,
                language + " formatter is not idempotent");
        require(read(path) == source && read(root / "child.rs") == child,
                language + " formatter changed a source file");
        if (language != "c" && language != "cpp") {
            const auto invalid = notaker::format_code(language, "function { [ ( ???", options);
            require(!invalid.success && invalid.formatted.empty(),
                    language + " malformed syntax yielded edits");
        }
        std::cout << "PASS real formatter: " << language << '\n';
        ++passed;
    }
    require(passed > 0, "no real formatter fixtures ran");
}
}  // namespace

int main(int argc, char** argv) {
    if (fs::path(argv[0]).filename() == "fake-formatter")
        return fake(argc, argv);
    try {
        Temporary temporary;
        registry();
        configuration(temporary.path);
        adapters(temporary.path);
        real_tools(temporary.path);
        std::cout << "Formatter tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
