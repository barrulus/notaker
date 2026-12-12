# NoTaker

A native, local-first notebook and journal for Linux/Wayland. Keep notes, code snippets and tasks together in ordinary Markdown and source files, with autosave and revision history.

![NoTaker with icon controls, notebook navigation and a live Markdown editor](docs/screenshots/main-window.png)

*The main window following a Noctalia palette. Choose desktop colours, built-in light/dark themes, or your own colour set.*

## What you can do

- **Organise notes into notebooks, sections and subpages**, with a journal for everyday entries and search across your library.
- **Write Markdown or edit formatted text**, with checklists, links, images and file attachments.
- **Capture quick thoughts in Scratch**, a small window that saves to the notebook you choose.
- **Keep tasks inside your notes**, then manage their priorities, prerequisites and dates in Tasks and Calendar.
- **Work with code**, using built-in syntax highlighting and optional system formatters and language servers.
- **Revisit earlier revisions** and keep your library portable, including its attachments and history.
- **Follow Noctalia’s palette or customise themes, transparency and shortcuts** for both main and scratch windows.

No cloud service or proprietary note database is required. The application uses C++20 and a custom Rummage-derived interface, without Electron, Qt or GTK. Linux/Wayland is the implemented backend; Windows, macOS and X11 are not currently supported.

## Download and install

**[Latest development build](https://github.com/barrulus/notaker/releases/tag/development)** — download a package directly, with no GitHub sign-in required. Builds are updated after all packages pass CI on `main`.

| System | Direct download |
| --- | --- |
| Fedora 45 | [RPM](https://github.com/barrulus/notaker/releases/download/development/notaker-fedora-45-x86_64.rpm) |
| Ubuntu 26.04 LTS | [DEB](https://github.com/barrulus/notaker/releases/download/development/notaker-ubuntu-26.04-x86_64.deb) |
| Arch Linux | [Package](https://github.com/barrulus/notaker/releases/download/development/notaker-arch-x86_64.pkg.tar.zst) |
| Debian 13 | [DEB](https://github.com/barrulus/notaker/releases/download/development/notaker-debian-13-x86_64.deb) |
| openSUSE Tumbleweed | [RPM](https://github.com/barrulus/notaker/releases/download/development/notaker-opensuse-tumbleweed-x86_64.rpm) |
| NixOS / Nix | [Store closure](https://github.com/barrulus/notaker/releases/download/development/notaker-nixos-x86_64.tar) |

See the [installation guide](docs/installing.md) for checksums and install commands. Packages target x86_64 and the distribution versions listed above. NoTaker requires a Wayland compositor and OpenGL ES 3.0. After installation, launch **NoTaker** from your application menu or run `notaker`.

## Build and run

With Nix, from the repository root:

```sh
nix build
./result/bin/notaker
```

Or build locally in the development shell:

```sh
nix develop
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
./build/notaker
```

The graphical application requires a Wayland compositor and OpenGL ES 3.0. See [Building and development](docs/building.md) for non-Nix dependencies, desktop installation and tests.

## Getting started

The initial library is `~/Documents/NoTaker`. Select **Journal**, press **Ctrl+N** and start writing in **Live edit**. Notes autosave; **Ctrl+S** creates a revision checkpoint. Use the **Live edit / Read / Source** controls to switch modes; **Ctrl+P** switches to source and back.

Open a particular library, or its scratch window:

```sh
notaker --library ~/Notes
notaker --library ~/Notes --scratch
```

Use **Settings → Library** to change the default notes folder. Back up the entire library, including the hidden `.notaker` directory, to preserve metadata and history. Git users should read the [Git compatibility notes](docs/storage.md#git-repositories) before changing branches in a library.

## Documentation

| Guide | What it covers |
| --- | --- |
| [Installation](docs/installing.md) | Direct downloads, distribution install commands and Nix imports |
| [Getting started](docs/getting-started.md) | Libraries, notebooks, first notes and backups |
| [Writing and editing](docs/editing.md) | Markdown, attachments, code formatting and revision history |
| [Scratch captures](docs/scratch.md) | Quick notes and notebook destinations |
| [Tasks and calendar](docs/tasks.md) | Embedded tasks, prerequisites, priorities and dates |
| [Settings and themes](docs/settings.md) | Library location, appearance, history and code tools |
| [Keyboard shortcuts](docs/shortcuts.md) | Default bindings and custom shortcuts |

The [documentation index](docs/README.md) also links to storage and recovery, the portable library format, code tool configuration and compositor rules.

## Development

See [Building and development](docs/building.md#development) for test commands and development shells, [PLAN.md](PLAN.md) for architecture and milestones, and [validation results](docs/validation.md) for desktop and performance checks. [THIRD_PARTY.md](THIRD_PARTY.md) records dependency provenance and licences.

## License

NoTaker is licensed under the [MIT license](LICENSE). Third-party components retain their own licences; see [THIRD_PARTY.md](THIRD_PARTY.md) and the bundled highlighting notices.
