#!/usr/bin/env bash
# A private SANE loader + scanimage for Intel Macs where Homebrew has
# no binary packages for some unrelated scanner backends.
set -euo pipefail
prefix=${1:?Pass an absolute installation prefix}
[[ $prefix == /* && ! -e $prefix ]] || { echo 'Choose a new absolute prefix' >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
curl -fLsS --retry 3 https://gitlab.com/-/project/429008/uploads/843c156420e211859e974f78f64c3ea3/sane-backends-1.4.0.tar.gz -o sane.tar.gz
echo 'f99205c903dfe2fb8990f0c531232c9a00ec9c2c66ac7cb0ce50b4af9f407a72  sane.tar.gz' | shasum -a 256 -c -
tar xzf sane.tar.gz
cd sane-backends-1.4.0
# USB is linked directly by the FSU101 module. No built-in USB backend is needed.
BACKENDS=test ./configure --prefix="$prefix" --disable-nls --disable-preload \
    --without-gphoto2 --without-avahi --without-snmp --without-usb --without-libcurl --without-poppler-glib
make -j4
make install
