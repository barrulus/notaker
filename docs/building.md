# Building and development

[Documentation](README.md) · [Project README](../README.md)

Run commands from the repository root. The graphical application requires Linux, a Wayland compositor and OpenGL ES 3.0.

To use a prebuilt package, see [Installation](installing.md) for download links and install commands.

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

## Continuous integration

[Build packages](../.github/workflows/build.yml) runs on pushes to `main`, `v*` tags, pull requests and manual dispatch. Every job targets x86_64 and builds the graphical application. Linux package jobs run in their distribution's container, test as an unprivileged user with software rendering, create a native package, and install it before uploading it.

| Target | Build environment | Download |
| --- | --- | --- |
| NixOS | The locked Nix flake on an Ubuntu runner | Nix store closure (`.nar.zst`) and optional Cachix upload |
| Fedora 45 | `fedora:45` | `.rpm` |
| Ubuntu 26.04 LTS | `ubuntu:26.04` | `.deb` |
| Arch Linux | `archlinux:base-devel` | `.pkg.tar.zst` |
| Debian 13 | `debian:trixie-slim` | `.deb` |
| openSUSE Tumbleweed | `opensuse/tumbleweed:latest` | `.rpm` |

Successful pushes and manual runs on `main` publish the complete set to the **[Latest development build](https://github.com/barrulus/notaker/releases/tag/development)** prerelease. It provides stable, distribution-specific direct download links, checksums and the tested source commit. See [Installation](installing.md) for downloads and install commands. The publishing job waits for both Nix and every native package job to succeed; pull requests and version-tag builds do not update the development release. An older rerun cannot replace a newer published commit.

[Actions artifacts](https://github.com/barrulus/notaker/actions/workflows/build.yml) are also retained for 14 days for debugging, including pull-request builds. The development release assets remain available until replaced by a newer successful build. Packages use the version declared in `CMakeLists.txt` and are unsigned development snapshots, not distribution package repositories.

The release scripts can be checked without building the application:

```sh
python3 -m unittest discover -s ci/tests -v
shellcheck ci/publish-downloads.sh
```

Ubuntu 26.04 and Debian 13 provide the required sdbus-c++ 2.x development API in their repositories; see the [Ubuntu package](https://packages.ubuntu.com/source/resolute/sdbus-cpp) and [Debian package](https://packages.debian.org/trixie/libsdbus-c++-dev). Arch and Tumbleweed follow their rolling repositories. The Nix job builds and tests the flake package; it does not boot a NixOS VM.

### Enable Cachix

Create a Cachix cache, then add these under **Settings → Secrets and variables → Actions** in the GitHub repository:

| Setting | Kind | Value |
| --- | --- | --- |
| `CACHIX_CACHE` | Repository variable | Your public Cachix cache name |
| `CACHIX_AUTH_TOKEN` | Repository secret | A token with write access to that cache |

The workflow still builds and exports the Nix closure without Cachix configuration. With the settings present, trusted pushes and manual runs on `main` upload binaries. Pull requests use the public cache read-only and receive no Cachix write token. See the [Cachix setup guide](https://docs.cachix.org/continuous-integration-setup/) for creating the cache and token.

Users can enable that cache with `cachix use CACHE_NAME`, then run `nix build` normally. To use the exported closure without a cache, follow [Install the Nix bundle](installing.md#install-the-nix-bundle).

### Reproduce a Linux package build

From the repository root, with Docker running:

```sh
mkdir -p dist
docker run --rm \
  --volume "$PWD:/src:ro" \
  --volume "$PWD/dist:/out" \
  debian:trixie-slim bash /src/ci/build-linux.sh
```

Substitute another image from the table to test that distribution. The container installs build dependencies, builds and tests in `/build`, and writes only the final package and checksums to `dist/`. No package managers run on the host. The scripts are intended for disposable containers.

For an already configured native build, `cpack --config build/CPackConfig.cmake -G DEB` or `-G RPM` packages its install tree. Debian packaging needs `dpkg-dev`; RPM packaging needs `rpmbuild`. Arch uses the generated `build/arch/PKGBUILD` with the staged install tree, as shown in [the packaging script](../ci/package-linux.sh).

## Development

[PLAN.md](../PLAN.md) records the architecture, milestones and acceptance criteria. The modules isolate storage, documents and tools from the native platform. [THIRD_PARTY.md](../THIRD_PARTY.md) records Rummage provenance and dependencies; vendored source retains its original license.

The tests cover document operations, Unicode editing, storage/recovery/conflicts, Git history round trips and live checkouts, Markdown source mapping, subprocess limits and cancellation, and language-server framing/coordinates. Native render checks and isolated compositor tests live in `src/platform/tests` and `tests`. See [validation results and screenshots](validation.md) for reproducible desktop, upgrade, fault and performance checks. The default development shell adds no code formatters. `nix develop .#formatter-validation` provides them explicitly for integration tests. The optional `nix develop .#desktop-validation` shell adds those tools plus independent clipboard, compositor, input-method and accessibility clients for testing; they are not application dependencies.

```sh
cmake -S . -B build-asan -G Ninja -DNOTAKER_SANITIZERS=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build-asan -j 4
ctest --test-dir build-asan --output-on-failure
```

This is an initial implementation. Linux/Wayland is the implemented backend; Windows, macOS and X11 require additional platform work. Source mode, preview and formatted text editing share ordinary Markdown files. No cloud service or proprietary note database is required.
