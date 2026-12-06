# Installation

[Documentation](README.md) · [Project README](../README.md)

NoTaker provides prebuilt development packages for **x86_64 Linux**. You need a Wayland desktop and OpenGL ES 3.0. Choose the package for your distribution and version; packages for different distributions are not interchangeable, even when they use the same file extension.

## Download a package

1. Sign into GitHub. [GitHub requires sign-in to download workflow artifacts](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/download-workflow-artifacts).
2. Open **[successful package builds on main](https://github.com/barrulus/notaker/actions/workflows/build.yml?query=branch%3Amain+is%3Asuccess)** and select the newest run.
3. On the run's **Summary** page, scroll down to **Artifacts** and click the artifact for your system in the table below.
4. Extract the downloaded ZIP into its own folder. Open a terminal in that folder and follow the installation instructions below.

| System | Artifact name | Contents |
| --- | --- | --- |
| Fedora 45 | `notaker-fedora-45-x86_64` | `.rpm` and `SHA256SUMS` |
| Ubuntu 26.04 LTS | `notaker-ubuntu-26.04-x86_64` | `.deb` and `SHA256SUMS` |
| Arch Linux | `notaker-arch-x86_64` | `.pkg.tar.zst` and `SHA256SUMS` |
| Debian 13 | `notaker-debian-13-x86_64` | `.deb` and `SHA256SUMS` |
| openSUSE Tumbleweed | `notaker-opensuse-tumbleweed-x86_64` | `.rpm` and `SHA256SUMS` |
| NixOS / Nix | `notaker-nixos-x86_64` | `notaker-x86_64-linux.nar.zst` and `store-path.txt` |

Artifacts expire after **14 days**. If a download has expired or been deleted, try a newer successful run. If no run has an available artifact, [build from source](building.md#build-and-run). CI does not publish these packages to GitHub Releases or a distribution package repository. Package versions come from `CMakeLists.txt`, so different runs can have the same version; use the run's date and commit to identify the build.

### Download with the GitHub CLI

If you use `gh`, authenticate with `gh auth login`, then list successful builds:

```sh
gh run list --repo barrulus/notaker --workflow build.yml --branch main --status success --limit 5
```

Choose a recent run ID from the list. Replace `RUN_ID` below and change the artifact name to match your system (this example is for Debian 13):

```sh
gh run download RUN_ID --repo barrulus/notaker --name notaker-debian-13-x86_64 --dir notaker-download
cd notaker-download
```

The CLI extracts the artifact automatically. Use a fresh download directory for each build.

## Install a native package

Run these commands in the extracted folder containing the package and `SHA256SUMS`. First check the downloaded package:

```sh
sha256sum --check SHA256SUMS
```

Then run **only the command for your distribution**. Your package manager will install the package and its runtime dependencies.

| System | Install command |
| --- | --- |
| Ubuntu 26.04 LTS / Debian 13 | `sudo apt install ./notaker*.deb` |
| Fedora 45 | `sudo dnf install ./notaker*.rpm` |
| Arch Linux | `sudo pacman -U ./notaker*.pkg.tar.zst` |
| openSUSE Tumbleweed | `sudo zypper install ./notaker*.rpm` |

The CI packages are unsigned. If your package manager asks about a missing signature, accept only if you trust the selected build. `SHA256SUMS` checks file integrity; it is not a package signature.

Launch **NoTaker** from your application menu or run:

```sh
notaker
```

The package also installs a **NoTaker Scratch** desktop entry. Continue with [Getting started](getting-started.md) to create your first note.

## Install the Nix artifact

The Nix artifact contains a store export with runtime dependencies, not a standalone executable. With Nix and `zstd` installed, run these commands in the extracted artifact folder:

```sh
zstd -dc notaker-x86_64-linux.nar.zst | nix-store --import
"$(cat store-path.txt)/bin/notaker"
```

The import adds store paths but does not install NoTaker into your user profile. To keep it available as `notaker` and protect it from garbage collection:

```sh
nix --extra-experimental-features nix-command profile add "$(cat store-path.txt)"
```

For source builds and optional binary-cache configuration, see [Building and development](building.md) and [Cachix setup](building.md#enable-cachix).
