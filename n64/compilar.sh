#!/bin/bash
# Compila la capa SDL y el motor (Lite y Clasica) y deja en n64/salida:
#   belial64.z64  ROM de la Clasica (el instalador la copia a la SD junto a la carpeta devilutionx)
#   codigo.bin    motor de la Lite (el instalador lo junta con los datos de TU DIABDAT.MPQ en belial64_lite.z64;
#                 va en datos\lite\codigo.bin del zip del instalador)
#   es.gmo, es.lix  traduccion al espanol y su indice (es.lix va dentro de las dos ROM)
set -e
N64_INST="${N64_INST:-/opt/libdragon}"; export N64_INST
N64="$(cd "$(dirname "$0")" && pwd)"
B="$N64_INST/bin"
OUT="$N64/salida"; mkdir -p "$OUT"
"$N64/compilar_sdl.sh"
python3 "$N64/traduccion/msgfmt.py" "$N64/traduccion/es_n64.po" "$OUT/es.gmo"
python3 "$N64/hacer_lix.py" "$OUT/es.gmo" "$OUT/es.lix"
for v in n64 clasica; do
  cd "$N64/../build-$v"
  rm -f devilutionx   # ninja no ve el cambio de la biblioteca SDL
  ninja
  cp devilutionx "$OUT/$v.elf"
  cp "$OUT/$v.elf" "$OUT/$v.elf.stripped"
  "$B/mips64-elf-strip" -s "$OUT/$v.elf.stripped"
  "$B/n64elfcompress" -o "$OUT/" -c 1 "$OUT/$v.elf.stripped"
done
cp "$OUT/n64.elf.stripped" "$OUT/codigo.bin"
"$B/n64sym" --all "$OUT/clasica.elf" "$OUT/clasica.elf.sym"
# la imagen de arranque (belial.spl) no esta en el repositorio: sin ella la ROM arranca igual, sin el logo
SPL=""; [ -f "$N64/belial.spl" ] && SPL="--align 16 $N64/belial.spl"
"$B/n64tool" --toc --title "BELIAL 64" --output "$OUT/belial64.z64" --align 256 "$OUT/clasica.elf.stripped" \
  --align 16 "$OUT/clasica.elf.sym" $SPL --align 16 "$OUT/es.lix"
md5sum "$OUT/belial64.z64" "$OUT/codigo.bin"
