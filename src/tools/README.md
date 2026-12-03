# Code tools

F5 checks Python with Ruff. F6 formats all labelled fenced blocks in the current Markdown page, or the entire standalone source file. Formatting is shown for review before applying one undoable edit. Unsupported, unlabelled, or invalid blocks keep their original bytes while successfully formatted blocks can still be applied. The Settings gear offers automatic formatting, off by default: after one second without editing, it formats the current page and applies one undoable edit. Main and scratch windows sharing an entry use the same formatting state; results are discarded if the entry changes while a formatter is running. Automatic and manual formatting use the same adapters. Diagnostics use source byte ranges and map through fenced-block indentation and nested list/quote prefixes.

| Source language | Formatter | Recognized file extensions |
| --- | --- | --- |
| JavaScript / JSX | Biome | `.js`, `.mjs`, `.cjs`, `.jsx` |
| TypeScript / TSX | Biome | `.ts`, `.mts`, `.cts`, `.tsx` |
| Rust | rustfmt, Rust 2024 edition | `.rs` |
| C / C++ | clang-format, LLVM style | `.c`, `.C`, `.cpp`, `.cc`, `.cxx`, `.h`, `.hpp`, `.hh`, `.hxx` |
| Zig | `zig fmt` | `.zig` |
| Nix | nixfmt | `.nix` |
| Bash | shfmt, Bash dialect and two-space indentation | `.sh`, `.bash` |
| Lua | StyLua with output verification | `.lua` |
| Python | Ruff | `.py`, `.pyi` |

Fence labels use the same registry, including aliases such as `js`, `ts`, `rs`, `sh`, `py`, and `c++`. JSX/TSX retain their parser dialect. Zsh and Lisp have no built-in adapter. Code formatters and language servers must be installed on the system. NoTaker resolves them from the caller's `PATH` or an explicit executable setting in `tools.json`; the application package adds no formatter binaries or runtime paths. Missing executables produce a visible tool error and leave their code blocks unchanged. Built-in Markdown parsing, preview, and syntax highlighting work without external tools. Markdown prose is not rewritten by a Markdown formatter.

`nix build` produces the native application without external formatters; `.#minimal` is a compatibility alias for the same package. The default `nix develop` shell also adds no code formatters. For explicit validation with all supported tools, use `nix develop .#formatter-validation`; `.#desktop-validation` includes these tools alongside the desktop test dependencies. These validation shells are separate from the application package. Biome, when installed, is a native executable and needs no JavaScript runtime.

Ctrl+F5 requests language-server diagnostics; Ctrl+F6 requests language-server formatting for the fenced block at the cursor or the entire standalone source file. Ctrl+F7 toggles continuous diagnostics after 750 ms of editing inactivity. Defaults are `clangd` for C/C++ and `ruff server` for Python. A view retains one server for its active document or fenced snippet, with negotiated full or incremental changes. Switching notes, disabling continuous diagnostics, closing a window, or changing server settings releases the old server on the worker thread. Failed or cancelled requests discard their process; the next request initializes a replacement. Completion and arbitrary workspace edits are not implemented.

Configure local executables, custom stdin/stdout formatters, and language servers in the library's `.notaker/tools.json`:

```json
{
  "clang_format": "clang-format",
  "ruff": "ruff",
  "biome": "biome",
  "rustfmt": "rustfmt",
  "zig": "zig",
  "nixfmt": "nixfmt",
  "shfmt": "shfmt",
  "stylua": "stylua",
  "timeout_ms": 10000,
  "formatters": {
    "python": ["ruff", "format", "--isolated", "--line-length", "100", "-"]
  },
  "servers": {
    "cpp": {
      "command": ["clangd", "--background-index=false"],
      "working_directory": "/home/user/project"
    },
    "python": {
      "command": ["ruff", "server"]
    }
  }
}
```

Commands are executable/argument arrays, not shell strings. The top-level executable settings retain the built-in adapter's arguments. `formatters` replaces the entire command for a canonical language: NoTaker sends source on stdin and expects only formatted UTF-8 source on stdout. Arguments are literal; there is no shell evaluation, filename substitution, or automatic source-file creation. Custom commands are user-selected programs and must honor this stdin/stdout contract. They can also handle an otherwise unsupported fence label; adding a command does not add standalone file extensions to the import registry. To choose a nondefault style, supply the desired arguments or explicit configuration path in a custom command. The built-in adapters ignore ambient project formatter configuration: Ruff uses isolated mode, clang-format supplies its style, Biome/rustfmt/StyLua use private temporary configuration files, and shfmt supplies explicit parser/printer options. Only the temporary configuration files are written by an adapter; source files remain untouched. Rustfmt emits stdout and does not traverse child modules.

`tools.json` is limited to 64 KiB. A command has 1–32 nonempty arguments, each at most 8192 bytes with no NUL; timeout must be an integer between 100 and 120000 milliseconds. The `formatters` object allows at most 64 languages, and duplicate aliases such as `js` and `javascript` are rejected. A top-level `working_directory` selects the formatter directory; relative paths resolve against the library. Server commands may include their own working directory. Configuration is read when an action starts; malformed configuration produces a visible error. Nonzero exits, timeout, cancellation, excessive output, or invalid UTF-8 output never yield an applicable formatting result. Tools run after an explicit action, while automatic formatting is enabled, or while continuous diagnostics is enabled.

Standalone files supply their real filename to language servers. Fenced snippets use a synthetic filename with the language's extension, in the selected working directory. No source file is created for LSP requests. C++ snippets may require a complete translation unit and project compilation commands to produce meaningful diagnostics. A formatter succeeding does not establish code correctness.

The LSP transport supports Content-Length framing, UTF-8/UTF-16/UTF-32 position negotiation, incremental or full changes, push and pull diagnostics, formatting edits, timeout, cancellation, and bounded output. URI and version checks reject unrelated diagnostics; the application also rejects results after document changes. Malformed/overlapping formatting edits are rejected. Persistent push diagnostics must include a matching document version after an edit; unversioned servers need correlated pull diagnostics to avoid stale ranges. Servers cannot apply workspace changes directly.

Tool editing supports CommonMark fenced blocks inside nested lists and block quotes, including ordered lists, tabs, blank lines, CRLF, and unfinished fences. MD4C determines the code payload; tools receive LF-normalized code without container markers. Byte ranges map Unicode diagnostics back into the original document. Formatting restores continuation prefixes and line endings, preserves every byte outside the selected content range, and preserves the entire original content for a no-op result. Empty unlabelled fences whose offsets cannot be certified from MD4C source tokens reject replacement with an explicit error; adding a language label makes their opener unambiguous. No-op results still preserve their original bytes. Indented (unfenced) Markdown code is previewed but is not a tool target.

Preview text and link/image attributes decode named and numeric entities through MD4C’s bundled companion library; embedded HTML remains inert. Code payloads retain literal entity text. Markdown headings expose a stable `MarkdownBlock::id`. IDs lowercase Unicode letters, preserve letters/numbers/combining marks plus hyphens/underscores, replace whitespace with hyphens, and remove punctuation. Empty IDs become `section`; duplicates receive `-1`, `-2`, and subsequent collision-free suffixes. `find_heading(document, fragment)` accepts an optional leading `#` and percent-encoded UTF-8 and returns the preview block index, or no result for a missing/malformed fragment.

`tests/tools_test.cpp` exercises parsing, heading anchors, a 440-case container extraction/replacement-safety matrix, nested Unicode diagnostics, highlighting, coordinates, process failure/cancellation/output limits, fake adapters and a fake LSP server. Set `NOTAKER_TEST_REAL_TOOLS=1` when running it to additionally test installed Ruff, clang-format and clangd.

`tests/formatter_test.cpp` checks the shared registry, bounded configuration parsing, literal custom arguments, adapter flags and isolated configuration cleanup, stdin/stdout handling, timeout/cancellation, missing executables, and invalid output. Run with `NOTAKER_TEST_REAL_FORMATTERS=1` to exercise every real formatter, including JavaScript/TypeScript JSX dialects, poisoned ambient configurations, idempotence, and unchanged source files. The package build runs deterministic fake-tool tests without external code formatters. Run the real adapter checks explicitly with `nix develop .#formatter-validation --command env NOTAKER_TEST_REAL_FORMATTERS=1 ctest --test-dir build --output-on-failure`. The packaged GUI test checks that Markdown preview works with an empty application `PATH`, missing formatters leave source unchanged, and system-provided formatters work when added to the caller's `PATH`.
