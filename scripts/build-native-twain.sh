#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
sdk=build/twain/include
out=build/native-twain
mkdir -p "$sdk" "$out"
if [[ ! -f "$sdk/twain.h" ]]; then
    curl -fsSL https://raw.githubusercontent.com/twain/twain-dsm/a50f7326a191c786ee2d8cb8086aea24309c071f/TWAIN_DSM/src/twain.h -o "$sdk/twain.h.part"
    echo "dcae88f5212b8e625724f84dbc738386043dfeb4275db13edf659cd94704db6b  $sdk/twain.h.part" | sha256sum -c
    mv "$sdk/twain.h.part" "$sdk/twain.h"
fi
echo "dcae88f5212b8e625724f84dbc738386043dfeb4275db13edf659cd94704db6b  $sdk/twain.h" | sha256sum -c
flags=(-O2 -Wall -Wextra -Werror -DNOMINMAX -DWIN32 -D_WIN32_WINNT=0x0A00)
build_number=${FSU_BUILD_SEQUENCE:-${GITHUB_RUN_NUMBER:-0}}
[[ $build_number =~ ^(0|[1-9][0-9]{0,4})$ && $build_number -lt 65536 ]] || { echo 'Invalid MSI build number' >&2; exit 1; }
flags+=("-DFSU_BUILD_NUMBER=$build_number")
version_resource() {
    local target="$1" object="$2"
    shift 2
    "$target-w64-mingw32-windres" --preprocessor="$target-w64-mingw32-gcc-posix" \
        --preprocessor-arg=-E --preprocessor-arg=-xc-header --preprocessor-arg=-DRC_INVOKED \
        -DFSU_BUILD_NUMBER="$build_number" "$@" -i src/native/version.rc -o "$object"
}
version_resource x86_64 "$out/worker-version.o" -DFSU_WORKER
for file in src/native/calibration.c src/native/pixels.c src/worker/image-processing.c; do
    x86_64-w64-mingw32-gcc-posix -std=c11 "${flags[@]}" -c "$file" -o "$out/$(basename "${file%.c}").o"
done
for worker in fsu101-scan optical-test-worker; do
    test_flags=()
    if [[ $worker == optical-test-worker ]]; then test_flags+=(-DFSU_TEST_OPTICS); fi
    x86_64-w64-mingw32-g++-posix -std=c++20 "${flags[@]}" "${test_flags[@]}" -static -municode -Wl,--no-insert-timestamp \
        src/native/{scan-worker,reflective,usbscan}.cpp src/windows/{result-viewer,scan-style}.cpp "$out"/{worker-version,calibration,pixels,image-processing}.o -lsetupapi -lgdi32 -luser32 -o "$out/$worker.exe"
done
for arch in i686 x86_64; do
    version_resource "$arch" "$out/$arch-version.o"
    "$arch-w64-mingw32-gcc-posix" -std=c11 "${flags[@]}" -c src/worker/image-processing.c -o "$out/$arch-render.o"
    "$arch-w64-mingw32-g++-posix" -std=c++20 "${flags[@]}" -DFSU_NATIVE_TWAIN -I "$sdk" -shared -static \
        -Wl,--kill-at,--no-insert-timestamp src/windows/{source,backend,scan-panel,scan-style,text-orientation}.cpp "$out/$arch-version.o" "$out/$arch-render.o" -lruntimeobject -lcomdlg32 -lcomctl32 -lmsimg32 -lgdi32 -luser32 -o "$out/fsu101-$arch.ds"
    "$arch-w64-mingw32-g++-posix" -std=c++20 "${flags[@]}" -DFSU_NATIVE_TWAIN -I "$sdk" -static \
        tests/twain-smoke.cpp -luser32 -o "$out/smoke-$arch.exe"
    "$arch-w64-mingw32-g++-posix" -std=c++20 "${flags[@]}" -I "$sdk" -static tests/scan-panel.cpp -luser32 -lgdi32 -o "$out/panel-$arch.exe"
    "$arch-w64-mingw32-g++-posix" -std=c++20 "${flags[@]}" -I "$sdk" -static tests/native-dsm.cpp -luser32 -o "$out/dsm-$arch.exe"
done


x86_64-w64-mingw32-g++-posix -std=c++20 "${flags[@]}" -I "$sdk" -static -municode \
    tests/twain-button-compare.cpp -luser32 -o "$out/fsu101-button-compare.exe"
