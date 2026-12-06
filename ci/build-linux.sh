#!/usr/bin/env bash
# Entry point for disposable distro containers. Mount source at /src, output at /out.
set -euo pipefail

# shellcheck source=/dev/null
source /etc/os-release
rpm_dependencies=(
    'pkgconfig(wayland-client)' 'pkgconfig(wayland-egl)' 'pkgconfig(wayland-cursor)'
    'pkgconfig(wayland-protocols)' 'pkgconfig(egl)' 'pkgconfig(glesv2)'
    'pkgconfig(xkbcommon)' 'pkgconfig(freetype2)' 'pkgconfig(harfbuzz)'
    'pkgconfig(fontconfig)' 'pkgconfig(fribidi)' 'pkgconfig(libutf8proc)'
    'pkgconfig(md4c)' 'pkgconfig(md4c-html)' 'pkgconfig(nlohmann_json)'
    'pkgconfig(libpng)' 'pkgconfig(libjpeg)' 'pkgconfig(sdbus-c++)'
)
case "$ID" in
    ubuntu|debian)
        export DEBIAN_FRONTEND=noninteractive
        apt-get update
        apt-get install -y --no-install-recommends \
            build-essential cmake ninja-build pkg-config cargo rustc git ca-certificates \
            libwayland-dev wayland-protocols libegl1-mesa-dev libgles2-mesa-dev \
            libxkbcommon-dev libfreetype-dev libharfbuzz-dev libfontconfig1-dev \
            libfribidi-dev libutf8proc-dev libmd4c-dev libmd4c-html0-dev \
            nlohmann-json3-dev libpng-dev libjpeg-dev libsdbus-c++-dev \
            fonts-dejavu-core libgl1-mesa-dri dpkg-dev file tar util-linux
        package_format=DEB
        ;;
    fedora)
        dnf install -y gcc gcc-c++ cmake ninja-build pkgconf-pkg-config cargo rust git \
            ca-certificates rpm-build file tar gzip shadow-utils util-linux \
            dejavu-sans-fonts dejavu-sans-mono-fonts mesa-dri-drivers "${rpm_dependencies[@]}"
        package_format=RPM
        ;;
    opensuse-tumbleweed)
        zypper --non-interactive refresh
        zypper --non-interactive install --no-recommends \
            gcc-c++ cmake ninja pkgconf-pkg-config cargo rust git-core ca-certificates \
            rpm-build file tar gzip shadow util-linux dejavu-fonts Mesa-dri Mesa-libGLESv3-devel \
            "${rpm_dependencies[@]}"
        package_format=RPM
        ;;
    arch)
        pacman -Syu --noconfirm --needed base-devel cmake ninja pkgconf rust git \
            ca-certificates wayland wayland-protocols libglvnd libxkbcommon freetype2 \
            harfbuzz fontconfig fribidi libutf8proc md4c nlohmann-json libpng \
            libjpeg-turbo sdbus-cpp ttf-dejavu mesa
        package_format=ARCH
        ;;
    *) printf 'Unsupported build distribution: %s\n' "$ID" >&2; exit 1 ;;
esac

# Tests and makepkg run without root privileges, including filesystem permission tests.
if ! id -u notaker-builder >/dev/null 2>&1; then
    useradd --user-group --create-home --shell /bin/bash notaker-builder
fi
install -d -o notaker-builder -g notaker-builder /build
runuser -u notaker-builder -- bash /src/ci/package-linux.sh "$package_format" "$ID"

# Installing the native package also checks its generated dependency metadata.
case "$package_format" in
    DEB) apt-get install -y /build/artifacts/*.deb ;;
    RPM)
        if [[ "$ID" == fedora ]]; then
            dnf install -y /build/artifacts/*.rpm
        else
            zypper --non-interactive --no-gpg-checks install /build/artifacts/*.rpm
        fi
        ;;
    ARCH) pacman -U --noconfirm /build/artifacts/*.pkg.tar.zst ;;
esac
/usr/bin/notaker --version
test -s /usr/share/licenses/notaker/LICENSE
test -s /usr/share/licenses/notaker/Rummage-LICENSE
test -s /usr/share/applications/notaker.desktop
test -s /usr/share/applications/notaker-scratch.desktop
mkdir -p /out
shopt -s nullglob
packages=(/build/artifacts/*.deb /build/artifacts/*.rpm /build/artifacts/*.pkg.tar.zst)
((${#packages[@]} > 0))
cp "${packages[@]}" /out/
cd /out
sha256sum -- "${packages[@]##*/}" > SHA256SUMS
