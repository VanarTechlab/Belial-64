#!/bin/bash
# Crea las carpetas build-n64 (Lite) y build-clasica (Clasica) con CMake + Ninja.
# Ejecutar una vez, despues de compilar_sdl.sh.
set -e
N64="$(cd "$(dirname "$0")" && pwd)"
cd "$N64/.."
cmake -S . -B build-n64 -G Ninja -DCMAKE_TOOLCHAIN_FILE="$N64/n64.toolchain.cmake" -DCMAKE_BUILD_TYPE=MinSizeRel \
  -DSDL_INCLUDE_DIR="$N64/sdl/include" -DSDL_LIBRARY="$N64/libsdl_n64.a" "$@"
cmake -S . -B build-clasica -G Ninja -DCMAKE_TOOLCHAIN_FILE="$N64/n64.toolchain.cmake" -DCMAKE_BUILD_TYPE=MinSizeRel \
  -DCMAKE_C_FLAGS_MINSIZEREL="-Os -DNDEBUG -DN64_LITE=0" -DCMAKE_CXX_FLAGS_MINSIZEREL="-Os -DNDEBUG -DN64_LITE=0" \
  -DSDL_INCLUDE_DIR="$N64/sdl/include" -DSDL_LIBRARY="$N64/libsdl_n64_clasica.a" "$@"
