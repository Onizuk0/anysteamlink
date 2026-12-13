#!/usr/bin/env bash
# Run in an MSYS2 UCRT64 shell after installing the dependencies listed in README.md.
set -euo pipefail
cd "$(dirname "$0")/../.."
: "${MINGW_PREFIX:?Run from MSYS2 UCRT64}"
[[ $MSYSTEM == UCRT64 ]] || exit 2
build=build-win64
mkdir -p "$build"
if [[ ! -d $build/mbedtls/.git ]]; then
    git clone --depth 1 --branch mbedtls-3.6.8 --recursive --shallow-submodules \
        https://github.com/Mbed-TLS/mbedtls.git "$build/mbedtls"
fi
cmake -S "$build/mbedtls" -B "$build/crypto" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF -DMBEDTLS_FATAL_WARNINGS=OFF \
    -DCMAKE_INSTALL_PREFIX="$(cygpath -am "$build/deps")"
cmake --build "$build/crypto" --target install
cmake -S . -B "$build/app" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
    -DCMAKE_PREFIX_PATH="$(cygpath -am "$build/deps")"
cmake --build "$build/app" --target anysteamlink
stage=$(mktemp -d "$build/portable.XXXXXX")
trap 'rm -rf "$stage"' EXIT
cp "$build/app/AnySteamLink.exe" "$stage/"
cp -r assets "$stage/"
cp "$build/mbedtls/LICENSE" "$stage/LICENSE-mbedtls"
curl -fL --retry 3 https://raw.githubusercontent.com/notofonts/noto-cjk/main/Sans/OTC/NotoSansCJK-Regular.ttc \
    -o "$stage/assets/NotoSansCJK-Regular.ttc"
curl -fL --retry 3 https://raw.githubusercontent.com/notofonts/noto-cjk/main/Sans/LICENSE -o "$stage/LICENSE-noto"
# Only collect dependencies from this toolchain. Windows supplies its own system DLLs.
ldd "$stage/AnySteamLink.exe" > "$build/dependencies.txt"
if grep -q 'not found' "$build/dependencies.txt"; then
    cat "$build/dependencies.txt" >&2
    exit 1
fi
while read -r dll; do
    cp "$dll" "$stage/"
    package=$(pacman -Qqo "$dll")
    license_dir="$MINGW_PREFIX/share/licenses/${package#mingw-w64-ucrt-x86_64-}"
    if [[ -d $license_dir ]]; then
        mkdir -p "$stage/licenses"
        cp -r "$license_dir" "$stage/licenses/"
    fi
done < <(awk -v prefix="$MINGW_PREFIX/bin/" 'index($3,prefix)==1 {print $3}' "$build/dependencies.txt" | sort -u)
[[ -f "$stage/SDL2.dll" && -f "$stage/SDL2_ttf.dll" ]]
# Check that the portable directory starts without MSYS2 DLLs on PATH.
(
    cd "$stage"
    export SDL_VIDEODRIVER=dummy
    export PATH=/usr/bin:/c/Windows/System32:/c/Windows
    if timeout -k 2 4 ./AnySteamLink.exe; then
        echo 'Unexpected startup exit' >&2
        exit 1
    else
        [[ $? == 124 ]]
    fi
)
mkdir -p "$build/dist"
archive="$(pwd)/$build/dist/AnySteamLink-Windows-x64.zip"
(cd "$stage" && zip -q -r "$archive.tmp.zip" .)
mv "$archive.tmp.zip" "$archive"
