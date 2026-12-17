#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
dir=$(mktemp -d)
trap 'rm -rf -- "$dir"' EXIT
cc -std=c11 -O2 -Wall -Wextra -Werror -c src/native/calibration.c -o "$dir/cal.o"
cc -std=c11 -O2 -Wall -Wextra -Werror -c src/native/pixels.c -o "$dir/pixels.o"
g++ -std=c++20 -O2 -Wall -Wextra -Werror tests/native-acquisition.cpp src/native/reflective.cpp "$dir/cal.o" "$dir/pixels.o" -o "$dir/test"
"$dir/test"
