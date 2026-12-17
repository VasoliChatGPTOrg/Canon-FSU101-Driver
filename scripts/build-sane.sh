#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
out="$PWD/build/sane"
mkdir -p "$out"/{package,objects,fixture}
case $(uname -s) in
    Linux) lib=libsane-fsu101.so.1; link=(-shared -Wl,-z,defs "-Wl,-soname,$lib") ;;
    Darwin) lib=libsane-fsu101.1.so; link=(-bundle) ;;
    *) echo "Use Linux or macOS" >&2; exit 1 ;;
esac
pkg-config --exists libusb-1.0 sane-backends
read -ra includes <<<"$(pkg-config --cflags libusb-1.0 sane-backends)"
read -ra usb <<<"$(pkg-config --libs libusb-1.0)"
flags=(-O2 -fPIC -Wall -Wextra -Werror)
for f in src/native/{calibration,pixels}.c src/worker/image-processing.c; do
    "${CC:-cc}" -std=c11 "${flags[@]}" -c "$f" -o "$out/objects/$(basename "${f%.c}").o"
done
for f in src/native/reflective.cpp src/sane/backend.cpp; do
    "${CXX:-c++}" -std=c++20 "${flags[@]}" "${includes[@]}" -c "$f" -o "$out/objects/$(basename "${f%.cpp}").o"
done
common=(-std=c++20 "${flags[@]}" "${includes[@]}" "${link[@]}" "$out"/objects/{backend,reflective,calibration,pixels,image-processing}.o)
"${CXX:-c++}" "${common[@]}" src/sane/libusb.cpp "${usb[@]}" -o "$out/package/$lib"
"${CXX:-c++}" "${common[@]}" tests/sane-device.cpp -o "$out/fixture/$lib"
echo fsu101 > "$out/fixture/dll.conf"
