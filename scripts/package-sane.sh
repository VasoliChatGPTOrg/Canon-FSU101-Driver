#!/usr/bin/env bash
set -euo pipefail
umask 022
cd "$(dirname "$0")/.."
out="$PWD/build/sane"
version="1.0.${FSU_BUILD_SEQUENCE:-${GITHUB_RUN_NUMBER:-0}}"
mkdir -p "$out/dist"
cp docs/SANE.md "$out/dist/"
case $(uname -s) in
    Linux)
        root=$(mktemp -d)
        trap 'rm -rf -- "$root"' EXIT
        arch=$(dpkg --print-architecture)
        multiarch=$(dpkg-architecture -qDEB_HOST_MULTIARCH)
        mkdir -p "$root"/{DEBIAN,etc/sane.d/dll.d,lib/udev/rules.d}
        chmod 755 "$root"
        install -Dm755 "$out/package/libsane-fsu101.so.1" "$root/usr/lib/$multiarch/sane/libsane-fsu101.so.1"
        echo fsu101 > "$root/etc/sane.d/dll.d/fsu101"
        echo 'SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="1083", ATTR{idProduct}=="162e", TAG+="uaccess"' > "$root/lib/udev/rules.d/70-fsu101.rules"
        cat > "$root/DEBIAN/control" <<META
Package: libsane-fsu101
Version: $version
Section: graphics
Priority: optional
Architecture: $arch
Maintainer: FSU101 project <noreply@github.com>
Depends: libsane1, libusb-1.0-0, libc6 (>= 2.31), libstdc++6 (>= 11), libgcc-s1
Recommends: sane-utils
Description: Independent Canon Flatbed Scanner Unit 101 SANE backend
 USB scanning with the FSU101 reflective optical profile.
META
        dpkg-deb --root-owner-group -Zxz --build "$root" "$out/dist/libsane-fsu101_${version}_${arch}.deb"
        ;;
    Darwin)
        cp scripts/minimal-sane.sh "$out/dist/"
        install -m 755 installer/fsu101-macos.command "$out/package/"
        tar -C "$out/package" -czf "$out/dist/FSU101-macOS-$(uname -m).tar.gz" fsu101-macos.command libsane-fsu101.1.so
        ;;
    *) exit 1 ;;
esac
