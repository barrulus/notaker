# Code tools

F5 checks Python with Ruff; F6 formats Python with Ruff or C/C++ with clang-format. Commands operate on the fenced block at the cursor or the entire standalone source file. Formatting is shown for review before applying one undoable edit. Diagnostics use source byte ranges and map through fenced-block indentation and nested list/quote prefixes.

Ctrl+F5 requests language-server diagnostics; Ctrl+F6 requests language-server formatting. Ctrl+F7 toggles continuous diagnostics after 750 ms of editing inactivity. Defaults are `clangd` for C/C++ and `ruff server` for Python. A view retains one server for its active document or fenced snippet, with negotiated full or incremental changes. Switching notes, disabling continuous diagnostics, closing a window, or changing server settings releases the old server on the worker thread. Failed or cancelled requests discard their process; the next request initializes a replacement. Completion and arbitrary workspace edits are not implemented.

Install the tools separately, or use the development shell. Configure local executables and language servers in the library's `.notaker/tools.json`:

```json
{
  "clang_format": "clang-format",
  "ruff": "ruff",
  "timeout_ms": 10000,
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

Commands are executable/argument arrays, not shell strings. Adapter settings select an executable; their protocol arguments are supplied by NoTaker. Server commands may include arguments. Relative working directories resolve against the library. Configuration is read when an action starts; malformed configuration produces a visible error. Tools run after an explicit action or while continuous diagnostics is enabled.

Standalone files supply their real filename to language servers. Fenced snippets use a synthetic filename with the language's extension, in the selected working directory. No source file is created for LSP requests. C++ snippets may require a complete translation unit and project compilation commands to produce meaningful diagnostics. A formatter succeeding does not establish code correctness.

The LSP transport supports Content-Length framing, UTF-8/UTF-16/UTF-32 position negotiation, incremental or full changes, push and pull diagnostics, formatting edits, timeout, cancellation, and bounded output. URI and version checks reject unrelated diagnostics; the application also rejects results after document changes. Malformed/overlapping formatting edits are rejected. Persistent push diagnostics must include a matching document version after an edit; unversioned servers need correlated pull diagnostics to avoid stale ranges. Servers cannot apply workspace changes directly.

Tool editing supports CommonMark fenced blocks inside nested lists and block quotes, including ordered lists, tabs, blank lines, CRLF, and unfinished fences. MD4C determines the code payload; tools receive LF-normalized code without container markers. Byte ranges map Unicode diagnostics back into the original document. Formatting restores continuation prefixes and line endings, preserves every byte outside the selected content range, and preserves the entire original content for a no-op result. Empty unlabelled fences whose offsets cannot be certified from MD4C source tokens reject replacement with an explicit error; adding a language label makes their opener unambiguous. No-op results still preserve their original bytes. Indented (unfenced) Markdown code is previewed but is not a tool target.

Preview text and link/image attributes decode named and numeric entities through MD4C’s bundled companion library; embedded HTML remains inert. Code payloads retain literal entity text. Markdown headings expose a stable `MarkdownBlock::id`. IDs lowercase Unicode letters, preserve letters/numbers/combining marks plus hyphens/underscores, replace whitespace with hyphens, and remove punctuation. Empty IDs become `section`; duplicates receive `-1`, `-2`, and subsequent collision-free suffixes. `find_heading(document, fragment)` accepts an optional leading `#` and percent-encoded UTF-8 and returns the preview block index, or no result for a missing/malformed fragment.

`tests/tools_test.cpp` exercises parsing, heading anchors, a 440-case container extraction/replacement-safety matrix, nested Unicode diagnostics, highlighting, coordinates, process failure/cancellation/output limits, fake adapters and a fake LSP server. Set `NOTAKER_TEST_REAL_TOOLS=1` when running it to additionally test installed Ruff, clang-format and clangd.
