# Building and development

[Documentation](README.md) · [Project README](../README.md)

Run commands from the repository root. The graphical application requires Linux, a Wayland compositor and OpenGL ES 3.0.

## Build and run

```sh
nix develop
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
ctest --test-dir build --output-on-failure
./build/notaker
```

Run a specific library or open scratch:

```sh
./build/notaker --library ~/Notes
./build/notaker --library ~/Notes --scratch
```

The initial library is `~/Documents/NoTaker`. Settings remembers a different location for future launches; `--library` overrides that default for one launch. Launches for the same library share one process, while main and scratch windows remain independent. `notaker --help` lists command-line options. The application needs a Wayland compositor and OpenGL ES 3.0; core tests can build without a display using `-DNOTAKER_GUI=OFF`.

`nix build` builds the native application; `./result/bin/notaker` starts it. Markdown parsing, preview and syntax highlighting are built in. Code formatters and language servers are supplied by the system and invoked from `PATH` or explicit tool configuration; none are bundled, downloaded or installed by NoTaker. `.#minimal` is a compatibility alias for the same package. CMake installation also installs separate main and scratch desktop entries and an icon:

```sh
cmake --install build --prefix ~/.local
```

For a non-Nix build, install CMake, Ninja, pkg-config, a C++20 compiler, Rust/Cargo (for the built-in Syntect highlighter), Wayland development libraries/protocols/scanner, EGL/GLES, xkbcommon, FreeType, HarfBuzz, Fontconfig, FriBidi, utf8proc, MD4C (including its md4c-html development library), nlohmann-json, libpng, libjpeg and sdbus-c++ 2.x. Cargo downloads pinned highlighting dependencies on the first non-Nix build. For code formatting, install the relevant tools from the [formatter table](../src/tools/README.md). Language servers are optional external tools.

## Development

[PLAN.md](../PLAN.md) records the architecture, milestones and acceptance criteria. The modules isolate storage, documents and tools from the native platform. [THIRD_PARTY.md](../THIRD_PARTY.md) records Rummage provenance and dependencies; vendored source retains its original license.

The tests cover document operations, Unicode editing, storage/recovery/conflicts, Git history round trips and live checkouts, Markdown source mapping, subprocess limits and cancellation, and language-server framing/coordinates. Native render checks and isolated compositor tests live in `src/platform/tests` and `tests`. See [validation results and screenshots](validation.md) for reproducible desktop, upgrade, fault and performance checks. The default development shell adds no code formatters. `nix develop .#formatter-validation` provides them explicitly for integration tests. The optional `nix develop .#desktop-validation` shell adds those tools plus independent clipboard, compositor, input-method and accessibility clients for testing; they are not application dependencies.

```sh
cmake -S . -B build-asan -G Ninja -DNOTAKER_SANITIZERS=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build-asan -j 4
ctest --test-dir build-asan --output-on-failure
```

This is an initial implementation. Linux/Wayland is the implemented backend; Windows, macOS and X11 require additional platform work. Source mode, preview and formatted text editing share ordinary Markdown files. No cloud service or proprietary note database is required.
