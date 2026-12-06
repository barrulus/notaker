# NoTaker

A native, local-first notebook and journal for Linux/Wayland. Keep notes, code snippets and tasks together in ordinary Markdown and source files, with autosave and revision history.

![NoTaker showing notebook tabs and a journal checklist in Markdown preview](docs/screenshots/main-window.png)

*The main window with a custom transparent theme. Colours and opacity are configurable; desktop blur comes from the compositor.*

## What you can do

- **Organise notes into notebooks, sections and subpages**, with a journal for everyday entries and search across your library.
- **Write Markdown or edit formatted text**, with checklists, links, images and file attachments.
- **Capture quick thoughts in Scratch**, a small window that saves to the notebook you choose.
- **Keep tasks inside your notes**, then manage their priorities, prerequisites and dates in Tasks and Calendar.
- **Work with code**, using built-in syntax highlighting and optional system formatters and language servers.
- **Revisit earlier revisions** and keep your library portable, including its attachments and history.
- **Adjust themes, transparency and shortcuts** for both main and scratch windows.

No cloud service or proprietary note database is required. The application uses C++20 and a custom Rummage-derived interface, without Electron, Qt or GTK. Linux/Wayland is the implemented backend; Windows, macOS and X11 are not currently supported.

## Download and install

**[Download packages from GitHub Actions](https://github.com/barrulus/notaker/actions/workflows/build.yml?query=branch%3Amain+is%3Asuccess)** — open the newest successful run and scroll to **Artifacts**. You must be signed into GitHub to download them. Extract the downloaded ZIP before installing.

Prebuilt x86_64 packages are available for Fedora 45, Ubuntu 26.04 LTS, Arch Linux, Debian 13 and openSUSE Tumbleweed, plus a Nix store export for NixOS. The [installation guide](docs/installing.md) lists the exact artifact to choose and the install command for each distribution, including Nix import instructions.

These are development builds retained for 14 days, not GitHub Releases. NoTaker requires a Wayland compositor and OpenGL ES 3.0. After installation, launch **NoTaker** from your application menu or run `notaker`.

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
| [Installation](docs/installing.md) | Package downloads, distribution install commands and Nix imports |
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
