#!/usr/bin/env python3
"""LM1 (Belial 64 Lite): indice del espanol para la ROM (es.lix).
Uso: hacer_lix.py es.gmo es.lix
Mismo indice que language.cpp armaba en la RAM al elegir el idioma (hash FNV-1a de 32 bits de la clave hasta el
primer \\0, una entrada por forma plural), pero hecho aqui y guardado en la ROM: en la N64 solo quedan en la RAM
los cubos (513 x 2 bytes). Formato big endian:
  cabecera 8 x u32: "BLIX", version 1, tamano de es.gmo, FNV-1a de todo es.gmo, entradas, bits de cubo (9),
                    texto mas largo, 0
  cubos u16[513] (primera entrada de cada cubo = 9 bits altos del hash), relleno hasta 16
  entradas de 12 bytes: hash u32, posicion en es.gmo u32, largo u16, forma u8, 0
"""
import struct
import sys

BITS = 9


def fnv(b):
    h = 2166136261
    for c in b:
        h ^= c
        h = (h * 16777619) & 0xFFFFFFFF
    return h


def main():
    gmo = open(sys.argv[1], 'rb').read()
    magic, rev, n, so, do = struct.unpack('<IIIII', gmo[:20])
    assert magic == 0x950412DE, 'no es un .mo little endian'
    size = len(gmo)
    ent = []
    for i in range(1, n):
        kl, ko = struct.unpack('<II', gmo[so + 8 * i:so + 8 * i + 8])
        vl, vo = struct.unpack('<II', gmo[do + 8 * i:do + 8 * i + 8])
        if ko + kl > size or vo + vl > size:
            continue
        key = gmo[ko:ko + kl].split(b'\0')[0]
        h = fnv(key)
        pos = 0
        val = gmo[vo:vo + vl]
        for j, part in enumerate(val.split(b'\0')):
            assert len(part) < 65536
            ent.append((h, j, vo + pos, len(part)))
            pos += len(part) + 1
    ent.sort(key=lambda e: (e[0], e[1]))  # estable: como std::sort... con duplicados se queda el primero
    # quitar duplicados (mismo hash y forma): language.cpp usaba el primero que encontraba
    out = []
    for e in ent:
        if out and out[-1][0] == e[0] and out[-1][1] == e[1]:
            continue
        out.append(e)
    assert len(out) < 65536
    nb = (1 << BITS) + 1
    buckets = [0] * nb
    bi = 0
    for b in range(nb):
        while bi < len(out) and (out[bi][0] >> (32 - BITS)) < b:
            bi += 1
        buckets[b] = bi
    buckets[-1] = len(out)
    maxlen = max(e[3] for e in out)
    data = struct.pack('>4sIIIIIII', b'BLIX', 1, size, fnv(gmo), len(out), BITS, maxlen, 0)
    bk = struct.pack('>%dH' % nb, *buckets)
    bk += b'\0' * ((-len(bk)) % 16)
    data += bk
    for h, j, off, ln in out:
        data += struct.pack('>IIHBB', h, off, ln, j, 0)
    open(sys.argv[2], 'wb').write(data)
    per = [buckets[b + 1] - buckets[b] for b in range(nb - 1)]
    print('es.lix: %d entradas, %d bytes, texto mas largo %d, cubo max %d, medio %.1f'
          % (len(out), len(data), maxlen, max(per), len(out) / (nb - 1)))


main()
