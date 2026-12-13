#!/usr/bin/env bash
set -euo pipefail
if [[ ${MSYSTEM:-} != UCRT64 ]]; then
    echo 'Open the MSYS2 UCRT64 shell.' >&2
    exit 1
fi
pacman -S --needed git curl zip mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,python,SDL2,SDL2_ttf,ffmpeg,opus,libpng,zlib}
bash packaging/windows/build.sh
