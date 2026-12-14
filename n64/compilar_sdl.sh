#!/bin/bash
# Compila la capa SDL 1.2 de la N64 (sdl_n64.c y sus .inc) y crea las dos bibliotecas:
#   libsdl_n64.a          Belial 64 Lite (ROM de 64 MB, sin SD; guarda en el cartucho o en el Controller Pak)
#   libsdl_n64_clasica.a  Belial 64 Clasica (EverDrive 64 con SD)
# REL=0 compila con el registro de diagnostico completo (n64_log.txt); por defecto REL=1 (sin registro).
# La Lite usa cabeceras internas de libdragon (descompresion de assets): LIBDRAGON_SRC = carpeta src de libdragon.
set -e
N64_INST="${N64_INST:-/opt/libdragon}"
LIBDRAGON_SRC="${LIBDRAGON_SRC:-$HOME/libdragon/src}"
REL="${REL:-1}"
cd "$(dirname "$0")"
CC="$N64_INST/bin/mips64-elf-gcc"
FLAGS="-march=vr4300 -mtune=vr4300 -mabi=o64 -O2 -g -falign-functions=32 -ffunction-sections -fdata-sections \
  -DN64 -DLIBDRAGON_PREVIEW=2 -DN64_RELEASE=$REL -include ktls.h \
  -I$N64_INST/mips64-elf/include/newlib_overrides -I$N64_INST/mips64-elf/include -Isdl/include -I$LIBDRAGON_SRC \
  -Wall -Werror -Wno-error=unused-function"
$CC $FLAGS -DN64_FORCE_MPK=1 -c sdl_n64.c -o sdl_n64.o
"$N64_INST/bin/mips64-elf-ar" rcs libsdl_n64.a sdl_n64.o
$CC $FLAGS -DN64_LITE=0 -c sdl_n64.c -o sdl_n64_clasica.o
"$N64_INST/bin/mips64-elf-ar" rcs libsdl_n64_clasica.a sdl_n64_clasica.o
echo "libsdl_n64.a y libsdl_n64_clasica.a OK"
