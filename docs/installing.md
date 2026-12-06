# Installation

[Documentation](README.md) · [Project README](../README.md)

NoTaker provides prebuilt development packages for **x86_64 Linux**. You need a Wayland desktop and OpenGL ES 3.0. Choose the package for your distribution and version; packages for different distributions are not interchangeable, even when they use the same file extension.

## Download a package

Open the **[Latest development build](https://github.com/barrulus/notaker/releases/tag/development)** page, or download your package directly below. No GitHub account is needed.

| System | Direct download |
| --- | --- |
| Fedora 45 | [RPM](https://github.com/barrulus/notaker/releases/download/development/notaker-fedora-45-x86_64.rpm) |
| Ubuntu 26.04 LTS | [DEB](https://github.com/barrulus/notaker/releases/download/development/notaker-ubuntu-26.04-x86_64.deb) |
| Arch Linux | [Package](https://github.com/barrulus/notaker/releases/download/development/notaker-arch-x86_64.pkg.tar.zst) |
| Debian 13 | [DEB](https://github.com/barrulus/notaker/releases/download/development/notaker-debian-13-x86_64.deb) |
| openSUSE Tumbleweed | [RPM](https://github.com/barrulus/notaker/releases/download/development/notaker-opensuse-tumbleweed-x86_64.rpm) |
| NixOS / Nix | [Store closure](https://github.com/barrulus/notaker/releases/download/development/notaker-nixos-x86_64.tar) |

Native packages are ready to install as downloaded; there is no Actions ZIP to extract. The Nix download is a tar archive containing the store closure and its launch metadata.

The page always keeps the latest successfully published `main` build, without the 14-day expiry of Actions artifacts. These are rolling development snapshots: links stay the same, but their contents change after successful builds. The release page identifies the source commit and CI run; save [source.json](https://github.com/barrulus/notaker/releases/download/development/source.json) with your download if you need to record the exact build. Native package versions can remain the same between builds. These downloads are not an automatic-update repository.

## Verify your download

Download [SHA256SUMS](https://github.com/barrulus/notaker/releases/download/development/SHA256SUMS) into the same folder as your package, then run:

```sh
sha256sum --check --ignore-missing SHA256SUMS
```

The manifest covers all downloads; `--ignore-missing` checks the files you downloaded. Confirm your package is listed as `OK`. If a rolling update happens between downloads and the checksum fails, download both the package and manifest again from the release page.

## Install a native package

Open a terminal in the folder containing your downloaded package.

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

## Install the Nix bundle

The Nix bundle contains a store export with runtime dependencies, not a standalone executable. Verify the downloaded archive as above. With Nix and `zstd` installed, extract it and import the closure:

```sh
mkdir -p notaker-nix
tar -xf notaker-nixos-x86_64.tar -C notaker-nix
cd notaker-nix
zstd -dc notaker-x86_64-linux.nar.zst | nix-store --import
"$(cat store-path.txt)/bin/notaker"
```

The import adds store paths but does not install NoTaker into your user profile. To keep it available as `notaker` and protect it from garbage collection:

```sh
nix --extra-experimental-features nix-command profile add "$(cat store-path.txt)"
```

For source builds and optional binary-cache configuration, see [Building and development](building.md) and [Cachix setup](building.md#enable-cachix).
