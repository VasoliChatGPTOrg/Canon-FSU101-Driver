#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
if ! command -v sane-config >/dev/null; then
    echo 'Install Homebrew and run: brew install sane-backends libusb' >&2
    exit 1
fi
prefix="$(sane-config --prefix)"
[[ $prefix == /* && -d $prefix/lib/sane ]] || { echo "Invalid SANE prefix" >&2; exit 1; }
lib=libsane-fsu101.1.so
dir="$prefix/lib/sane"
config="$prefix/etc/sane.d/dll.d"
case ${1:-install} in
    install)
        lipo "$lib" -verify_arch "$(uname -m)"
        mkdir -p "$dir" "$config"
        install -m 755 "$lib" "$dir/$lib"
        printf 'fsu101\n' > "$config/fsu101"
        echo "Installed the FSU101 backend. Run scanimage -L to list devices."
        ;;
    remove)
        rm -f "$dir/$lib" "$config/fsu101"
        echo "Removed the FSU101 backend."
        ;;
    *) echo "Use install or remove." >&2; exit 1 ;;
esac
