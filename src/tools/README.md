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

Fence labels use the same registry, including aliases such as `js`, `ts`, `rs`, `sh`, `py`, and `c++`. JSX/TSX retain their parser dialect. Zsh and Lisp have no built-in adapter. Code formatters and language servers must be installed on the system. Formatting starts with no languages configured; use the first-run scan offer, Settings → Code → Scan for formatters, or add a command manually. NoTaker resolves them from the caller's `PATH` or an explicit executable setting in `tools.json`; the application package adds no formatter binaries or runtime paths. Missing executables produce a visible tool error and leave their code blocks unchanged. Built-in Markdown parsing, preview, and syntax highlighting work without external tools. Markdown prose is not rewritten by a Markdown formatter.

`nix build` produces the native application without external formatters; `.#minimal` is a compatibility alias for the same package. The default `nix develop` shell also adds no code formatters. For explicit validation with all supported tools, use `nix develop .#formatter-validation`; `.#desktop-validation` includes these tools alongside the desktop test dependencies. These validation shells are separate from the application package. Biome, when installed, is a native executable and needs no JavaScript runtime.

Ctrl+F5 requests language-server diagnostics; Ctrl+F6 requests language-server formatting for the fenced block at the cursor or the entire standalone source file. Ctrl+F7 toggles continuous diagnostics after 750 ms of editing inactivity. Defaults are `clangd` for C/C++ and `ruff server` for Python. A view retains one server for its active document or fenced snippet, with negotiated full or incremental changes. Switching notes, disabling continuous diagnostics, closing a window, or changing server settings releases the old server on the worker thread. Failed or cancelled requests discard their process; the next request initializes a replacement. Completion and arbitrary workspace edits are not implemented.

### Formatter settings

The first-run **Scan for formatters…** offer checks known formatter executables on the app's `PATH` and opens Settings to review the detected languages. **Not now** dismisses the offer; it does not return on subsequent launches of that library. Nothing is installed or executed by scanning.

Open **Settings → Code → Scan for formatters** to scan again later. The list starts empty and contains only scanned or manually added entries. Scans add available languages, preserve all existing choices (even commands that have since gone missing), and are safe to repeat. Executable path overrides in `tools.json` are respected. **Save settings** commits scan results; **Cancel** discards them.

Each row shows the command and whether its executable is available in NoTaker's environment. Click a language to edit its command, or **Add language…** to enter any fence label (for example `go`, `ruby`, `sql`, or `mydsl`). Enter a command such as `gofmt` or `prettier --parser typescript`; quote paths or arguments containing spaces. Commands read code from stdin and write formatted UTF-8 code to stdout. Tools that only operate on files need a wrapper implementing that interface. No shell is invoked, so pipes, redirects, variables and `~` are not expanded. An absolute executable path works regardless of `PATH`.

**Save settings** persists changes; **Cancel** discards them. Clear a command to remove the language's formatter. Accepting an unchanged detected command keeps its isolated adapter. Manually entered commands use the stdin/stdout interface. Availability means the executable exists and is executable; formatting still checks its exit status and output. A missing command can be saved and installed later. Changes preserve language-server configuration and other keys in `tools.json`; externally changed configuration is not overwritten.

Fenced blocks use their labels. Standalone source files use their extension (with aliases such as `.py` → `python`, `.rb` → `ruby`, and `.cs` → `csharp`). **New source file** accepts any extension, so `example.mydsl` can use a `mydsl` formatter; explicitly created files remain discoverable after restart. Adding a command does not automatically import previously unknown file types from disk.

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
  "adapters": {
    "cpp": "/run/current-system/sw/bin/clang-format"
  },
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

Commands are executable/argument arrays, not shell strings. The `adapters` object selects known isolated adapters by language and executable; scans populate this object. Top-level executable settings choose scan candidates and checker executables, but do not enable formatting by themselves. `formatters` replaces the entire command for a canonical language: NoTaker sends source on stdin and expects only formatted UTF-8 source on stdout. Arguments are literal; there is no shell evaluation, filename substitution, or automatic source-file creation. Custom commands are user-selected programs and must honor this stdin/stdout contract. They can also handle an otherwise unsupported fence label or an explicitly created source file with that extension. To choose a nondefault style, supply the desired arguments or explicit configuration path in a custom command. The built-in adapters ignore ambient project formatter configuration: Ruff uses isolated mode, clang-format supplies its style, Biome/rustfmt/StyLua use private temporary configuration files, and shfmt supplies explicit parser/printer options. Only the temporary configuration files are written by an adapter; source files remain untouched. Rustfmt emits stdout and does not traverse child modules.

`tools.json` is limited to 64 KiB. A command has 1–32 nonempty arguments, each at most 8192 bytes with no NUL; timeout must be an integer between 100 and 120000 milliseconds. The `formatters` object allows at most 64 languages, and duplicate aliases such as `js` and `javascript` are rejected. A top-level `working_directory` selects the formatter directory; relative paths resolve against the library. Server commands may include their own working directory. Configuration is read when an action starts; malformed configuration produces a visible error. Nonzero exits, timeout, cancellation, excessive output, or invalid UTF-8 output never yield an applicable formatting result. Tools run after an explicit action, while automatic formatting is enabled, or while continuous diagnostics is enabled.

Standalone files supply their real filename to language servers. Fenced snippets use a synthetic filename with the language's extension, in the selected working directory. No source file is created for LSP requests. C++ snippets may require a complete translation unit and project compilation commands to produce meaningful diagnostics. A formatter succeeding does not establish code correctness.

The LSP transport supports Content-Length framing, UTF-8/UTF-16/UTF-32 position negotiation, incremental or full changes, push and pull diagnostics, formatting edits, timeout, cancellation, and bounded output. URI and version checks reject unrelated diagnostics; the application also rejects results after document changes. Malformed/overlapping formatting edits are rejected. Persistent push diagnostics must include a matching document version after an edit; unversioned servers need correlated pull diagnostics to avoid stale ranges. Servers cannot apply workspace changes directly.

Tool editing supports CommonMark fenced blocks inside nested lists and block quotes, including ordered lists, tabs, blank lines, CRLF, and unfinished fences. MD4C determines the code payload; tools receive LF-normalized code without container markers. Byte ranges map Unicode diagnostics back into the original document. Formatting restores continuation prefixes and line endings, preserves every byte outside the selected content range, and preserves the entire original content for a no-op result. Empty unlabelled fences whose offsets cannot be certified from MD4C source tokens reject replacement with an explicit error; adding a language label makes their opener unambiguous. No-op results still preserve their original bytes. Indented (unfenced) Markdown code is previewed but is not a tool target.

Preview text and link/image attributes decode named and numeric entities through MD4C’s bundled companion library; embedded HTML remains inert. Code payloads retain literal entity text. Markdown headings expose a stable `MarkdownBlock::id`. IDs lowercase Unicode letters, preserve letters/numbers/combining marks plus hyphens/underscores, replace whitespace with hyphens, and remove punctuation. Empty IDs become `section`; duplicates receive `-1`, `-2`, and subsequent collision-free suffixes. `find_heading(document, fragment)` accepts an optional leading `#` and percent-encoded UTF-8 and returns the preview block index, or no result for a missing/malformed fragment.

`tests/tools_test.cpp` exercises parsing, heading anchors, a 440-case container extraction/replacement-safety matrix, nested Unicode diagnostics, highlighting, coordinates, process failure/cancellation/output limits, fake adapters and a fake LSP server. Set `NOTAKER_TEST_REAL_TOOLS=1` when running it to additionally test installed Ruff, clang-format and clangd.

`tests/formatter_test.cpp` checks the shared registry, bounded configuration parsing, literal custom arguments, adapter flags and isolated configuration cleanup, stdin/stdout handling, timeout/cancellation, missing executables, and invalid output. Run with `NOTAKER_TEST_REAL_FORMATTERS=1` to exercise every real formatter, including JavaScript/TypeScript JSX dialects, poisoned ambient configurations, idempotence, and unchanged source files. The package build runs deterministic fake-tool tests without external code formatters. Run the real adapter checks explicitly with `nix develop .#formatter-validation --command env NOTAKER_TEST_REAL_FORMATTERS=1 ctest --test-dir build --output-on-failure`. The packaged GUI test checks that Markdown preview works with an empty application `PATH`, missing formatters leave source unchanged, and system-provided formatters work when added to the caller's `PATH`.

### Syntax highlighting

Highlighting uses Syntect 5.3 with two-face's bat-curated syntax definitions, linked directly into the application through a small Rust/C ABI bridge. It does not invoke bat, a formatter or a language server, and needs no runtime download. Language scopes map to NoTaker's existing theme colours. Multiline parser state is retained within each code block/file; Markdown fence spans are mapped back through list and quote prefixes. Unknown languages remain plain text. Lines over 16 KiB are left uncoloured and reset parser state to avoid expensive minified lines. Results are cached by the editor's document version and language.

CMake builds the bridge with Cargo using the checked-in lockfile, or accepts a prebuilt archive via `NOTAKER_HIGHLIGHT_LIBRARY`. The Nix package builds its Rust dependencies separately and installs the third-party notices under `share/doc/notaker/highlighting-licenses.txt`. The app and default development shell still include no external formatters.

`tests/code_settings_smoke.py` exercises command entry, quoted paths, availability, save/cancel/reset, restart persistence, unrelated configuration preservation, external-change protection, custom-language formatting preview and undo. `tests/tools_test.cpp` covers the highlighting ABI, language grammars, unknown languages, UTF-8 offsets and nested Markdown; formatter tests cover command parsing and executable lookup.

`tests/formatter_discovery_smoke.py` covers first-run and manual scanning, unavailable tools, Cancel, scan persistence, rescan without overwriting custom commands, isolated adapter execution, modal Save dismissal, and Yes/No trash confirmation.
