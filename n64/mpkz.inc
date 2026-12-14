/* mpkz.inc - Belial 64 Lite, prueba AG: compresion de las notas del Memory Pak.
 *
 * Los archivos de la partida (hero, heroitems, hotkeys...) salen del motor CIFRADOS con el "codec" de Diablo
 * (bloques de 64 bytes mezclados con un "SHA1" de Diablo y una clave fija). Cifrados casi no se comprimen
 * (MEDIDO: heroitems 20296 -> 8272 con zlib). Descifrados son casi todo ceros (MEDIDO: 20288 -> 379 con zlib).
 *
 * Nota nueva "B64Z":  "B64Z" ver(1 = LZ sencillo, 2 = mpkrc desde la prueba AH) 0 0 0 | u32 largo_B64M | u32 largo_transformado | u32 largo_LZ |
 *                     u32 suma (FNV-1a del B64M) | LZ(...)
 * (enteros big endian; la nota ocupa paginas enteras de 256 bytes, lo de detras del LZ se ignora)
 * B64M transformado: igual que el B64M de siempre, pero tras el u32 tamano de cada archivo va 1 byte "modo":
 *   modo 0       -> los datos tal cual (tamano bytes)
 *   modo 1..4    -> datos descifrados con la clave 1..4 (tamano-8 bytes) + 1 byte (ultimo trozo de la firma).
 *                   Al cargar se vuelven a cifrar y salen EXACTAMENTE los bytes originales: al guardar se
 *                   comprueba (cifrar de nuevo y comparar) y si no salen iguales se guarda en modo 0.
 * Todo con bytes, sin depender del orden de bytes de la maquina (se prueba en el PC y va igual en la N64).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "mpkrc.inc" /* prueba AH: compresor LZ + codificador aritmetico */

/* ---------------- "SHA1" de Diablo (desplazamiento aritmetico) ---------------- */
static uint32_t mpkz_rol(uint32_t w, unsigned b)
{
    if (w & 0x80000000u)
        return (0xFFFFFFFFu << b) | (w >> (32 - b));
    return (w << b) | (w >> (32 - b));
}
static void mpkz_sha_block(uint32_t st[5], const uint32_t data[16])
{
    uint32_t w[80];
    memcpy(w, data, 64);
    for (int i = 16; i < 80; i++)
        w[i] = w[i - 16] ^ w[i - 14] ^ w[i - 8] ^ w[i - 3];
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3], e = st[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
        const uint32_t t = mpkz_rol(a, 5) + f + e + w[i] + k;
        e = d; d = c; c = mpkz_rol(b, 30); b = a; a = t;
    }
    st[0] += a; st[1] += b; st[2] += c; st[3] += d; st[4] += e;
}
static uint32_t mpkz_le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void mpkz_put_le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t mpkz_be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void mpkz_put_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* claves de pfile.cpp; la Lite usa la 1 (un jugador) */
static const char *const mpkz_pw[4] = { "xrgyrkj1", "szqnlsk1", "adslhfb1", "lshbkfg1" };

static void mpkz_init_key(const char *pw, uint32_t st[5])
{
    static const uint32_t K[16] = { 2908958655u, 4146550480u, 658981742u, 1113311088u, 3927878744u, 679301322u,
        1760465731u, 3305370375u, 2269115995u, 3928541685u, 580724401u, 2607446661u, 2233092279u, 2416822349u,
        4106933702u, 3046442503u };
    uint32_t p[16], k[16];
    size_t j = 0;
    const size_t pl = strlen(pw);
    for (int i = 0; i < 16; i++) {
        if (j >= pl)
            j = 0;
        uint8_t t[4] = { 0, 0, 0, 0 };
        for (int q = 0; q < 4 && j + q <= pl; q++)
            t[q] = (uint8_t)pw[j + q]; /* como LoadLE32 sobre la cadena (incluye el 0 final si toca) */
        p[i] = mpkz_le32(t);
        j += 4;
    }
    uint32_t dg[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
    mpkz_sha_block(dg, p);
    for (int i = 0; i < 16; i++)
        k[i] = K[i] ^ dg[(i + 3) % 5];
    st[0] = 0x67452301u; st[1] = 0xEFCDAB89u; st[2] = 0x98BADCFEu; st[3] = 0x10325476u; st[4] = 0xC3D2E1F0u;
    mpkz_sha_block(st, k);
}
/* descifra 'n' bytes (multiplo de 64) de src en dst; devuelve el estado final para comprobar la firma */
static void mpkz_decode(const uint8_t *src, uint8_t *dst, uint32_t n, const char *pw, uint32_t st[5])
{
    mpkz_init_key(pw, st);
    for (uint32_t o = 0; o < n; o += 64) {
        uint32_t w[16];
        if ((o & 8191) == 8128)
            MPKZ_PUMP();
        for (int i = 0; i < 16; i++)
            w[i] = mpkz_le32(src + o + 4 * i) ^ st[i % 5];
        mpkz_sha_block(st, w);
        for (int i = 0; i < 16; i++)
            mpkz_put_le32(dst + o + 4 * i, w[i]);
    }
}
/* cifra 'n' bytes (multiplo de 64) de plano en dst y escribe la firma de 8 bytes detras */
static void mpkz_encode(const uint8_t *plain, uint8_t *dst, uint32_t n, const char *pw, uint8_t last)
{
    uint32_t st[5];
    mpkz_init_key(pw, st);
    for (uint32_t o = 0; o < n; o += 64) {
        uint32_t w[16], dg[5];
        if ((o & 8191) == 8128)
            MPKZ_PUMP();
        for (int i = 0; i < 16; i++)
            w[i] = mpkz_le32(plain + o + 4 * i);
        memcpy(dg, st, sizeof dg);
        mpkz_sha_block(st, w);
        for (int i = 0; i < 16; i++)
            mpkz_put_le32(dst + o + 4 * i, w[i] ^ dg[i % 5]);
    }
    mpkz_put_le32(dst + n, st[0]);
    dst[n + 4] = 0;
    dst[n + 5] = last;
    dst[n + 6] = dst[n + 7] = 0;
}

/* ---------------- LZ sencillo (formato tipo LZ4, todo por bytes) ----------------
 * secuencia: token (4 bits literales | 4 bits largo-4), [mas literales: 255...], literales,
 *            distancia u16 (1..65535, little endian), [mas largo: 255...]. La ultima secuencia solo literales. */
#define MPKZ_MINM 4
#define MPKZ_HBITS 12
static uint32_t mpkz_hash(const uint8_t *p) { return (mpkz_le32(p) * 2654435761u) >> (32 - MPKZ_HBITS); }
static uint8_t *mpkz_putlen(uint8_t *o, uint32_t v)
{
    while (v >= 255) { *o++ = 255; v -= 255; }
    *o++ = (uint8_t)v;
    return o;
}
/* devuelve el largo comprimido; out debe tener n + n/255 + 16 bytes */
static uint32_t mpkz_lz_compress(const uint8_t *in, uint32_t n, uint8_t *out)
{
    int32_t *head = (int32_t *)MPKZ_TMP_ALLOC(sizeof(int32_t) << MPKZ_HBITS);
    if (!head)
        return 0;
    for (int i = 0; i < (1 << MPKZ_HBITS); i++)
        head[i] = -1;
    uint8_t *o = out;
    uint32_t anchor = 0, i = 0;
    while (n >= MPKZ_MINM && i + MPKZ_MINM <= n) {
        uint32_t best = 0, bdist = 0;
        /* candidato 1: el ultimo con el mismo hash; candidato 2: distancia 1 (carreras de ceros) */
        const uint32_t h = mpkz_hash(in + i);
        const int32_t c = head[h];
        head[h] = (int32_t)i;
        const int32_t cand[2] = { c, i > 0 ? (int32_t)i - 1 : -1 };
        for (int k = 0; k < 2; k++) {
            if (cand[k] < 0 || i - (uint32_t)cand[k] > 65535 || (uint32_t)cand[k] >= i)
                continue;
            uint32_t l = 0;
            while (i + l < n && in[cand[k] + l] == in[i + l])
                l++;
            if (l > best) { best = l; bdist = i - (uint32_t)cand[k]; }
        }
        if (best < MPKZ_MINM) {
            i++;
            continue;
        }
        const uint32_t lit = i - anchor, ml = best - MPKZ_MINM;
        uint8_t *tok = o++;
        *tok = (uint8_t)(((lit < 15 ? lit : 15) << 4) | (ml < 15 ? ml : 15));
        if (lit >= 15)
            o = mpkz_putlen(o, lit - 15);
        memcpy(o, in + anchor, lit);
        o += lit;
        *o++ = (uint8_t)bdist;
        *o++ = (uint8_t)(bdist >> 8);
        if (ml >= 15)
            o = mpkz_putlen(o, ml - 15);
        /* apuntar en el hash algunas posiciones de dentro de la coincidencia */
        const uint32_t end = i + best;
        for (uint32_t q = i + 1; q + MPKZ_MINM <= n && q < end; q += (best > 64 ? 16 : 1))
            head[mpkz_hash(in + q)] = (int32_t)q;
        i = anchor = end;
    }
    const uint32_t lit = n - anchor;
    uint8_t *tok = o++;
    *tok = (uint8_t)((lit < 15 ? lit : 15) << 4);
    if (lit >= 15)
        o = mpkz_putlen(o, lit - 15);
    memcpy(o, in + anchor, lit);
    o += lit;
    free(head);
    return (uint32_t)(o - out);
}
/* devuelve 1 si salen exactamente n bytes sin salirse de nada */
static int mpkz_lz_decompress(const uint8_t *in, uint32_t inlen, uint8_t *out, uint32_t n)
{
    const uint8_t *p = in, *pe = in + inlen;
    uint32_t o = 0;
    while (p < pe) {
        const uint8_t t = *p++;
        uint32_t lit = t >> 4;
        if (lit == 15) {
            uint8_t b;
            do {
                if (p >= pe) return 0;
                b = *p++;
                lit += b;
            } while (b == 255);
        }
        if (lit > (uint32_t)(pe - p) || lit > n - o)
            return 0;
        memcpy(out + o, p, lit);
        p += lit;
        o += lit;
        if (p == pe)
            break; /* ultima secuencia */
        if (pe - p < 2)
            return 0;
        const uint32_t dist = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
        p += 2;
        uint32_t ml = t & 15;
        if (ml == 15) {
            uint8_t b;
            do {
                if (p >= pe) return 0;
                b = *p++;
                ml += b;
            } while (b == 255);
        }
        ml += MPKZ_MINM;
        if (dist == 0 || dist > o || ml > n - o)
            return 0;
        for (uint32_t k = 0; k < ml; k++, o++)
            out[o] = out[o - dist]; /* byte a byte: vale para distancias cortas (carreras) */
    }
    return o == n;
}

/* ---------------- nota B64Z <-> paquete B64M ---------------- */
#define MPKZ_HDR 24
static uint32_t mpkz_sum(const uint8_t *p, uint32_t n)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}
/* paquete B64M (v1) -> nota B64Z. Devuelve NULL si algo falla (entonces se guarda el B64M tal cual). */
static uint8_t *mpkz_note_encode(const uint8_t *pk, uint32_t plen, uint32_t *outlen, int *ncodec)
{
    *ncodec = 0;
    if (plen < 8 || memcmp(pk, "B64M", 4) != 0 || pk[4] != 1)
        return NULL;
    /* 1) B64M transformado (como mucho plen + 2 bytes por archivo) */
    const uint32_t count = pk[5];
    uint8_t *tr = (uint8_t *)MPKZ_TMP_ALLOC(plen + 2 * count + 8);
    if (!tr)
        return NULL;
    memcpy(tr, pk, 8);
    uint32_t r = 8, w = 8;
    for (uint32_t k = 0; k < count; k++) {
        if (r >= plen) { free(tr); return NULL; }
        const uint8_t nl = pk[r];
        if (r + 1 + nl + 4 > plen) { free(tr); return NULL; }
        memcpy(tr + w, pk + r, 1 + nl + 4);
        const uint32_t sz = mpkz_be32(pk + r + 1 + nl);
        r += 1 + nl + 4;
        w += 1 + nl + 4;
        if (sz > plen - r) { free(tr); return NULL; }
        const uint8_t *d = pk + r;
        int mode = 0;
        if (sz > 8 && (sz - 8) % 64 == 0 && d[sz - 4] == 0 && d[sz - 2] == 0 && d[sz - 1] == 0) {
            uint8_t *pl = (uint8_t *)MPKZ_TMP_ALLOC(sz), *re = (uint8_t *)MPKZ_TMP_ALLOC(sz);
            if (pl && re) {
                for (int q = 0; q < 4 && !mode; q++) {
                    uint32_t st[5];
                    mpkz_decode(d, pl, sz - 8, mpkz_pw[q], st);
                    if (st[0] != mpkz_le32(d + sz - 8))
                        continue;
                    mpkz_encode(pl, re, sz - 8, mpkz_pw[q], d[sz - 3]);
                    if (memcmp(re, d, sz) == 0)
                        mode = q + 1;
                }
            }
            if (mode) {
                tr[w++] = (uint8_t)mode;
                memcpy(tr + w, pl, sz - 8);
                w += sz - 8;
                tr[w++] = d[sz - 3];
            }
            free(pl);
            free(re);
        }
        if (!mode) {
            tr[w++] = 0;
            memcpy(tr + w, d, sz);
            w += sz;
        } else {
            (*ncodec)++;
        }
        r += sz;
    }
    /* 2) comprimir: mpkrc (version 2); si no se puede, el LZ sencillo (version 1) */
    const uint32_t cap = MPKZ_HDR + w + w / 255 + 1024;
    uint8_t *out = (uint8_t *)MPKZ_TMP_ALLOC(cap);
    if (!out) { free(tr); return NULL; }
    uint8_t ver = 2;
    uint32_t cl = rc_compress(tr, w, out + MPKZ_HDR, cap - MPKZ_HDR);
    if (cl && !rc_decode(out + MPKZ_HDR, cl, tr, w, w, 1))
        cl = 0; /* comprobacion: tiene que salir lo mismo */
    if (!cl) {
        ver = 1;
        cl = mpkz_lz_compress(tr, w, out + MPKZ_HDR);
    }
    free(tr);
    if (!cl) { free(out); return NULL; }
    memcpy(out, "B64Z", 4);
    out[4] = ver;
    out[5] = out[6] = out[7] = 0;
    mpkz_put_be32(out + 8, plen);
    mpkz_put_be32(out + 12, w);
    mpkz_put_be32(out + 16, cl);
    mpkz_put_be32(out + 20, mpkz_sum(pk, plen));
    *outlen = MPKZ_HDR + cl;
    return out;
}
/* nota B64Z -> paquete B64M (v1). len puede ser mayor (paginas de 256 bytes): se usa el largo guardado. */
static uint8_t *mpkz_note_decode(const uint8_t *b, uint32_t len, uint32_t *plen_out)
{
    if (len < MPKZ_HDR || memcmp(b, "B64Z", 4) != 0 || (b[4] != 1 && b[4] != 2))
        return NULL;
    const uint32_t plen = mpkz_be32(b + 8), tlen = mpkz_be32(b + 12), clen = mpkz_be32(b + 16);
    if (plen < 8 || plen > (1u << 20) || tlen < 8 || tlen > (1u << 20) || clen > len - MPKZ_HDR)
        return NULL;
    uint8_t *tr = (uint8_t *)MPKZ_TMP_ALLOC(tlen);
    if (!tr)
        return NULL;
    if (b[4] == 2 ? !rc_decompress(b + MPKZ_HDR, clen, tr, tlen) : !mpkz_lz_decompress(b + MPKZ_HDR, clen, tr, tlen)) {
        free(tr);
        return NULL;
    }
    uint8_t *pk = (uint8_t *)MPKZ_TMP_ALLOC(plen);
    if (!pk) { free(tr); return NULL; }
    memcpy(pk, tr, 8);
    const uint32_t count = tr[5];
    uint32_t r = 8, w = 8;
    int bad = 0;
    for (uint32_t k = 0; k < count && !bad; k++) {
        if (r >= tlen) { bad = 1; break; }
        const uint8_t nl = tr[r];
        if (r + 1 + nl + 4 + 1 > tlen || w + 1 + nl + 4 > plen) { bad = 1; break; }
        memcpy(pk + w, tr + r, 1 + nl + 4);
        const uint32_t sz = mpkz_be32(tr + r + 1 + nl);
        r += 1 + nl + 4;
        w += 1 + nl + 4;
        const uint8_t mode = tr[r++];
        if (sz > plen - w) { bad = 1; break; }
        if (mode == 0) {
            if (sz > tlen - r) { bad = 1; break; }
            memcpy(pk + w, tr + r, sz);
            r += sz;
        } else if (mode <= 4 && sz > 8 && (sz - 8) % 64 == 0 && sz - 8 + 1 <= tlen - r) {
            mpkz_encode(tr + r, pk + w, sz - 8, mpkz_pw[mode - 1], tr[r + sz - 8]);
            r += sz - 8 + 1;
        } else {
            bad = 1;
            break;
        }
        w += sz;
    }
    free(tr);
    if (bad || w != plen || mpkz_sum(pk, plen) != mpkz_be32(b + 20)) {
        free(pk);
        return NULL;
    }
    *plen_out = plen;
    return pk;
}

/* ---------------- archivo "game" comprimido en la RAM (prueba AH) ----------------
 * El motor escribe "game" (~200-230 KB cifrado) de una vez desde su bufer; se descifra ALLI MISMO (el motor lo
 * tira justo despues), se comprime y se comprueba. En el disco de la RAM queda solo el "blob":
 *   "B6RC" | u32 tamano_original | u8 clave(1..4) | u8 ultimo_trozo | 0 0 | datos mpkrc del texto descifrado
 * Al leer, se descomprime DIRECTAMENTE en el bufer del motor y se vuelve a cifrar alli: sin otra copia de 230 KB. */
#define MPKZ_GHDR 12
static int mpkz_is_gblob(const uint8_t *b, uint32_t len) { return len >= MPKZ_GHDR && memcmp(b, "B6RC", 4) == 0; }
static uint32_t mpkz_gblob_raw(const uint8_t *b) { return mpkz_be32(b + 4); }
/* raw se DESTRUYE (queda descifrado). Devuelve el blob (malloc) o NULL; *err dice por que */
static uint8_t *mpkz_game_pack(uint8_t *raw, uint32_t rawsize, uint32_t *bloblen, const char **err)
{
    *err = "formato";
    if (rawsize <= 8 || (rawsize - 8) % 64 != 0 || raw[rawsize - 4] || raw[rawsize - 2] || raw[rawsize - 1])
        return NULL;
    const uint32_t n = rawsize - 8;
    int mode = 0;
    for (int q = 0; q < 4 && !mode; q++) {
        uint32_t st[5];
        mpkz_decode(raw, raw, n, mpkz_pw[q], st); /* en el sitio (bloque a bloque) */
        if (st[0] == mpkz_le32(raw + n))
            mode = q + 1;
        else
            mpkz_encode(raw, raw, n, mpkz_pw[q], raw[n + 5]); /* deshacer (cifrar con la misma clave devuelve lo mismo) */
    }
    *err = "clave";
    if (!mode)
        return NULL;
    uint32_t cap = n / 6 + 4096;
    for (int tries = 0; tries < 2; tries++, cap = n / 2 + 4096) {
        *err = "memoria";
        uint8_t *b = (uint8_t *)MPKZ_TMP_ALLOC(MPKZ_GHDR + cap);
        if (!b)
            return NULL;
        const uint32_t cl = rc_compress(raw, n, b + MPKZ_GHDR, cap);
        *err = "comprimir";
        if (!cl) {
            free(b);
            continue; /* no cabia: otra vez con mas sitio */
        }
        *err = "comprobar";
        if (!rc_decode(b + MPKZ_GHDR, cl, raw, n, n, 1)) {
            free(b);
            return NULL;
        }
        memcpy(b, "B6RC", 4);
        mpkz_put_be32(b + 4, rawsize);
        b[8] = (uint8_t)mode;
        b[9] = raw[n + 5];
        b[10] = b[11] = 0;
        /* lo que se queda vivo (el blob) se pide al final y con su tamano justo; el bufer de trabajo se suelta */
        *err = "memoria";
        uint8_t *sh = (uint8_t *)malloc(MPKZ_GHDR + cl);
        if (sh)
            memcpy(sh, b, MPKZ_GHDR + cl);
        free(b);
        if (!sh)
            return NULL;
        *bloblen = MPKZ_GHDR + cl;
        *err = "";
        return sh;
    }
    return NULL;
}
/* escribe en out los primeros 'want' bytes del archivo original (cifrado). want = tamano entero o menos
   (para "es valida la partida" el motor lee solo 64 bytes). Devuelve 1 si bien. */
static int mpkz_game_unpack(const uint8_t *b, uint32_t blen, uint8_t *out, uint32_t want)
{
    if (!mpkz_is_gblob(b, blen))
        return 0;
    const uint32_t rawsize = mpkz_gblob_raw(b), n = rawsize - 8;
    const int mode = b[8];
    if (rawsize <= 8 || (rawsize - 8) % 64 != 0 || mode < 1 || mode > 4 || want > rawsize)
        return 0;
    if (want == rawsize) {
        if (!rc_decode(b + MPKZ_GHDR, blen - MPKZ_GHDR, out, n, n, 0))
            return 0;
        mpkz_encode(out, out, n, mpkz_pw[mode - 1], b[9]); /* en el sitio; pone la firma en out + n */
        return 1;
    }
    uint32_t k = (want + 63) & ~63u;
    if (k > n)
        k = n;
    uint8_t *t = (uint8_t *)MPKZ_TMP_ALLOC(k + 8);
    if (!t)
        return 0;
    int ok = rc_decode(b + MPKZ_GHDR, blen - MPKZ_GHDR, t, n, k, 0);
    if (ok) {
        mpkz_encode(t, t, k, mpkz_pw[mode - 1], 0);
        if (want <= k)
            memcpy(out, t, want);
        else
            ok = 0;
    }
    free(t);
    return ok;
}
