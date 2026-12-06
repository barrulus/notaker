#!/usr/bin/env python3
"""Prepare stable release filenames from the six artifacts of a successful run."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import tarfile


TARGETS = (
    ('Fedora 45', 'fedora-45', '.rpm'),
    ('Ubuntu 26.04 LTS', 'ubuntu-26.04', '.deb'),
    ('Arch Linux', 'arch', '.pkg.tar.zst'),
    ('Debian 13', 'debian-13', '.deb'),
    ('openSUSE Tumbleweed', 'opensuse-tumbleweed', '.rpm'),
)


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def prepare(artifacts, output, commit, repository, run_id):
    if not re.fullmatch(r'[0-9a-f]{40}', commit):
        raise ValueError('Expected a full Git commit SHA')
    if not re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repository) or not run_id.isdigit():
        raise ValueError('Invalid repository or workflow run ID')
    if output.exists() and any(output.iterdir()):
        raise ValueError('Output directory must be empty')

    # Validate the complete set before creating anything publishable. Distros can
    # produce identical filenames, so keep their artifact directories separate.
    packages = {}
    for label, distro, extension in TARGETS:
        root = artifacts / f'notaker-{distro}-x86_64'
        candidates = list(root.glob(f'*{extension}'))
        if len(candidates) != 1 or not candidates[0].is_file() or not candidates[0].stat().st_size:
            raise ValueError(f'Expected exactly one nonempty package for {distro}')
        package = candidates[0]
        expected = f'{digest(package)}  {package.name}'
        if (root / 'SHA256SUMS').read_text().strip() != expected:
            raise ValueError(f'Package checksum mismatch for {distro}')
        packages[f'notaker-{distro}-x86_64{extension}'] = package

    nix_root = artifacts / 'notaker-nixos-x86_64'
    nix_files = [nix_root / 'notaker-x86_64-linux.nar.zst', nix_root / 'store-path.txt']
    if any(not path.is_file() or not path.stat().st_size for path in nix_files):
        raise ValueError('Missing Nix closure or store path')
    if not re.fullmatch(r'/nix/store/[0-9a-z]{32}-[^/\s]+', nix_files[1].read_text().strip()):
        raise ValueError('Invalid Nix store path')

    output.mkdir(parents=True, exist_ok=True)
    for name, source in packages.items():
        shutil.copyfile(source, output / name)
    # The NAR is already compressed; a plain tar keeps its launch metadata with it.
    nix_name = 'notaker-nixos-x86_64.tar'
    with tarfile.open(output / nix_name, 'w') as archive:
        for path in nix_files:
            archive.add(path, arcname=path.name)
    identity = {'commit': commit, 'repository': repository, 'run_id': run_id}
    (output / 'source.json').write_text(json.dumps(identity, indent=2) + '\n')
    (output / 'SHA256SUMS').write_text(''.join(
        f'{digest(path)}  {path.name}\n' for path in sorted(output.iterdir())))

    base = f'https://github.com/{repository}'
    download = f'{base}/releases/download/development'
    rows = [f'| {label} | [Download]({download}/notaker-{distro}-x86_64{extension}) |'
            for label, distro, extension in TARGETS]
    rows.append(f'| NixOS / Nix | [Store closure]({download}/{nix_name}) |')
    (output / 'release-notes.md').write_text(
        f'Built from [`{commit[:12]}`]({base}/commit/{commit}). '
        f'[Successful build and tests]({base}/actions/runs/{run_id}).\n\n'
        'Latest development packages for **x86_64 Linux / Wayland**. '
        'Updated after all package builds and tests pass on `main`.\n\n'
        '| System | Direct download |\n| --- | --- |\n' + '\n'.join(rows) + '\n\n'
        f'[Installation instructions]({base}/blob/main/docs/installing.md) · '
        f'[SHA256SUMS]({download}/SHA256SUMS) · [Build identity]({download}/source.json)\n\n'
        'Choose the package for your distribution and version. '
        'These unsigned development snapshots are individual packages, not an update repository. '
        'The `development` tag and downloads are replaced by newer successful builds.\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('artifacts', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--commit', required=True)
    parser.add_argument('--repository', required=True)
    parser.add_argument('--run-id', required=True)
    args = parser.parse_args()
    prepare(args.artifacts, args.output, args.commit, args.repository, args.run_id)
