#!/usr/bin/env bash
# Called as an unprivileged user by build-linux.sh after dependencies are installed.
set -euo pipefail
package_format=${1:?Expected DEB, RPM or ARCH}
distro=${2:?Expected distribution ID}
export CARGO_BUILD_JOBS=${CARGO_BUILD_JOBS:-2}
export LIBGL_ALWAYS_SOFTWARE=1
export EGL_PLATFORM=surfaceless

cmake -S /src -B /build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DBUILD_TESTING=ON -DNOTAKER_PLATFORM_SMOKE=ON
cmake --build /build --parallel 2
ctest --test-dir /build --output-on-failure --parallel 2
/build/notaker --version
mkdir -p /build/artifacts

case "$package_format" in
    DEB)
        cpack --config /build/CPackConfig.cmake -G DEB -B /build/artifacts
        dpkg-deb --info /build/artifacts/*.deb
        dpkg-deb --fsys-tarfile /build/artifacts/*.deb | tar -tf - > /build/package-files.txt
        ;;
    RPM)
        fonts='dejavu-sans-fonts, dejavu-sans-mono-fonts'
        if [[ "$distro" == opensuse-tumbleweed ]]; then fonts=dejavu-fonts; fi
        cpack --config /build/CPackConfig.cmake -G RPM -B /build/artifacts \
            -D "CPACK_RPM_PACKAGE_REQUIRES=$fonts"
        rpm -qip /build/artifacts/*.rpm
        rpm -qlp /build/artifacts/*.rpm > /build/package-files.txt
        ;;
    ARCH)
        DESTDIR=/build/stage cmake --install /build
        tar -C /build/stage -cf /build/arch/notaker-root.tar .
        cd /build/arch
        PKGDEST=/build/artifacts makepkg --force --noconfirm
        pacman -Qip /build/artifacts/*.pkg.tar.zst
        bsdtar -tf /build/artifacts/*.pkg.tar.zst > /build/package-files.txt
        ;;
    *) printf 'Unknown package format: %s\n' "$package_format" >&2; exit 1 ;;
esac

# Minimal distro images may omit documentation when installing packages. Verify
# licenses and notices in the archive itself, independently of those image policies.
sed -i 's|^\./||; s|^/||' /build/package-files.txt
for packaged_file in \
    usr/bin/notaker \
    usr/share/licenses/notaker/LICENSE \
    usr/share/licenses/notaker/Rummage-LICENSE \
    usr/share/doc/notaker/THIRD_PARTY.md \
    usr/share/doc/notaker/highlighting-licenses.txt \
    usr/share/applications/notaker.desktop \
    usr/share/applications/notaker-scratch.desktop \
    usr/share/icons/hicolor/scalable/apps/notaker.svg; do
    if ! grep -Fxq "$packaged_file" /build/package-files.txt; then
        printf 'Package is missing %s\n' "$packaged_file" >&2
        exit 1
    fi
done
