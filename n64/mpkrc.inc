/* mpkrc.inc - Belial 64 Lite: compresor LZ + codificador aritmetico (estilo LZMA, simplificado).
 * Para las notas del Memory Pak (sobre todo el archivo "game": ~200-230 KB descifrado, casi todo ceros y tablas).
 * - Descomprimir: tablas de probabilidades (~7 KB), copia desde la propia salida (sin ventana aparte).
 * - Comprimir: cadenas de hash sobre una ventana de 2^RC_WBITS bytes (memoria fija, ver rc_compress).
 * Secuencia: bit "coincidencia" (contexto: que fueron los dos ultimos pasos);
 *   literal = arbol de 8 bits con contexto de los 3 bits altos del byte anterior; tras una coincidencia se usa
 *             tambien el byte que habria dado la ultima distancia ("literal emparejado", como LZMA);
 *   coincidencia = bit "misma distancia que la ultima" + largo (2..273) + distancia (clase + bits).
 * Todo con bytes y enteros de 32/64 bits: igual en el PC y en la N64. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef MPKZ_TMP_ALLOC
#define MPKZ_TMP_ALLOC(n) malloc(n) /* en la N64: el bloque fijo (prueba AK: no trocear la memoria al guardar) */
#endif
#ifndef MPKZ_PUMP
#define MPKZ_PUMP() ((void)0) /* en la N64: rellenar el sonido (prueba AJ: la musica se cortaba al guardar) */
#endif
#define RC_PB 11
#define RC_ONE (1u << RC_PB)
#define RC_MOVE 5
#define RC_TOP (1u << 24)
#define RC_LC 3
#define RC_MINM 2
#define RC_MAXM 273

typedef uint16_t rcp_t;
typedef struct {
    rcp_t ismatch[4];
    rcp_t isrep[4];
    rcp_t lit[1 << RC_LC][0x300];
    rcp_t lenc[2], lenc2[2];
    rcp_t lenlo[2][8], lenmid[2][8], lenhi[2][256];
    rcp_t slot[4][64];
    rcp_t spec[128];
    rcp_t align[16];
} rc_model_t;

static void rc_model_init(rc_model_t *m)
{
    rcp_t *p = (rcp_t *)m;
    for (size_t i = 0; i < sizeof(*m) / sizeof(rcp_t); i++)
        p[i] = RC_ONE / 2;
}

/* ---------------- codificador de rango ---------------- */
typedef struct {
    uint64_t low;
    uint32_t range;
    uint8_t cache;
    uint32_t cachesz;
    uint8_t *out, *end;
    int overflow;
} rc_enc_t;
static void rce_shift(rc_enc_t *e)
{
    if ((uint32_t)e->low < 0xFF000000u || (e->low >> 32) != 0) {
        const uint8_t carry = (uint8_t)(e->low >> 32);
        uint8_t c = e->cache;
        do {
            if (e->out < e->end)
                *e->out++ = (uint8_t)(c + carry);
            else
                e->overflow = 1;
            c = 0xFF;
        } while (--e->cachesz != 0);
        e->cache = (uint8_t)(e->low >> 24);
    }
    e->cachesz++;
    e->low = (e->low & 0x00FFFFFFu) << 8;
}
static void rce_bit(rc_enc_t *e, rcp_t *p, int bit)
{
    const uint32_t b = (e->range >> RC_PB) * *p;
    if (!bit) {
        e->range = b;
        *p += (RC_ONE - *p) >> RC_MOVE;
    } else {
        e->low += b;
        e->range -= b;
        *p -= *p >> RC_MOVE;
    }
    while (e->range < RC_TOP) {
        e->range <<= 8;
        rce_shift(e);
    }
}
static void rce_direct(rc_enc_t *e, uint32_t v, int nbits)
{
    while (nbits--) {
        e->range >>= 1;
        if ((v >> nbits) & 1)
            e->low += e->range;
        while (e->range < RC_TOP) {
            e->range <<= 8;
            rce_shift(e);
        }
    }
}
static void rce_tree(rc_enc_t *e, rcp_t *p, int nbits, uint32_t v)
{
    uint32_t m = 1;
    while (nbits--) {
        const int b = (int)((v >> nbits) & 1);
        rce_bit(e, &p[m], b);
        m = (m << 1) | (uint32_t)b;
    }
}
static void rce_rtree(rc_enc_t *e, rcp_t *p, int nbits, uint32_t v)
{
    uint32_t m = 1;
    for (int i = 0; i < nbits; i++) {
        const int b = (int)(v & 1);
        v >>= 1;
        rce_bit(e, &p[m], b);
        m = (m << 1) | (uint32_t)b;
    }
}

/* ---------------- decodificador de rango ---------------- */
typedef struct {
    uint32_t range, code;
    const uint8_t *in, *end;
    int bad;
} rc_dec_t;
static uint8_t rcd_byte(rc_dec_t *d)
{
    if (d->in < d->end)
        return *d->in++;
    d->bad = 1;
    return 0;
}
static int rcd_bit(rc_dec_t *d, rcp_t *p)
{
    const uint32_t b = (d->range >> RC_PB) * *p;
    int bit;
    if (d->code < b) {
        d->range = b;
        *p += (RC_ONE - *p) >> RC_MOVE;
        bit = 0;
    } else {
        d->code -= b;
        d->range -= b;
        *p -= *p >> RC_MOVE;
        bit = 1;
    }
    while (d->range < RC_TOP) {
        d->range <<= 8;
        d->code = (d->code << 8) | rcd_byte(d);
    }
    return bit;
}
static uint32_t rcd_direct(rc_dec_t *d, int nbits)
{
    uint32_t v = 0;
    while (nbits--) {
        d->range >>= 1;
        uint32_t t = 0;
        if (d->code >= d->range) {
            d->code -= d->range;
            t = 1;
        }
        v = (v << 1) | t;
        while (d->range < RC_TOP) {
            d->range <<= 8;
            d->code = (d->code << 8) | rcd_byte(d);
        }
    }
    return v;
}
static uint32_t rcd_tree(rc_dec_t *d, rcp_t *p, int nbits)
{
    uint32_t m = 1;
    for (int i = 0; i < nbits; i++)
        m = (m << 1) | (uint32_t)rcd_bit(d, &p[m]);
    return m - (1u << nbits);
}
static uint32_t rcd_rtree(rc_dec_t *d, rcp_t *p, int nbits)
{
    uint32_t m = 1, v = 0;
    for (int i = 0; i < nbits; i++) {
        const int b = rcd_bit(d, &p[m]);
        m = (m << 1) | (uint32_t)b;
        v |= (uint32_t)b << i;
    }
    return v;
}

/* ---------------- piezas del formato ---------------- */
static int rc_slot_of(uint32_t dist) /* dist = distancia real - 1 */
{
    if (dist < 4)
        return (int)dist;
    int n = 31;
    while (!(dist >> n))
        n--;
    return (n << 1) | (int)((dist >> (n - 1)) & 1);
}
static void rce_len(rc_enc_t *e, rc_model_t *m, int r, uint32_t len)
{
    len -= RC_MINM;
    if (len < 8) {
        rce_bit(e, &m->lenc[r], 0);
        rce_tree(e, m->lenlo[r], 3, len);
    } else if (len < 16) {
        rce_bit(e, &m->lenc[r], 1);
        rce_bit(e, &m->lenc2[r], 0);
        rce_tree(e, m->lenmid[r], 3, len - 8);
    } else {
        rce_bit(e, &m->lenc[r], 1);
        rce_bit(e, &m->lenc2[r], 1);
        rce_tree(e, m->lenhi[r], 8, len - 16);
    }
}
static uint32_t rcd_len(rc_dec_t *d, rc_model_t *m, int r)
{
    if (!rcd_bit(d, &m->lenc[r]))
        return RC_MINM + rcd_tree(d, m->lenlo[r], 3);
    if (!rcd_bit(d, &m->lenc2[r]))
        return RC_MINM + 8 + rcd_tree(d, m->lenmid[r], 3);
    return RC_MINM + 16 + rcd_tree(d, m->lenhi[r], 8);
}
static void rce_dist(rc_enc_t *e, rc_model_t *m, uint32_t len, uint32_t dist)
{
    const int lc = len - RC_MINM < 3 ? (int)(len - RC_MINM) : 3;
    const int s = rc_slot_of(dist);
    rce_tree(e, m->slot[lc], 6, (uint32_t)s);
    if (s >= 4) {
        const int nb = (s >> 1) - 1;
        const uint32_t base = (2u | (uint32_t)(s & 1)) << nb;
        const uint32_t rem = dist - base;
        if (s < 14) {
            rce_rtree(e, m->spec + (base - (uint32_t)s), nb, rem);
        } else {
            rce_direct(e, rem >> 4, nb - 4);
            rce_rtree(e, m->align, 4, rem & 15);
        }
    }
}
static uint32_t rcd_dist(rc_dec_t *d, rc_model_t *m, uint32_t len)
{
    const int lc = len - RC_MINM < 3 ? (int)(len - RC_MINM) : 3;
    const int s = (int)rcd_tree(d, m->slot[lc], 6);
    if (s < 4)
        return (uint32_t)s;
    const int nb = (s >> 1) - 1;
    const uint32_t base = (2u | (uint32_t)(s & 1)) << nb;
    if (s < 14)
        return base + rcd_rtree(d, m->spec + (base - (uint32_t)s), nb);
    const uint32_t hi = rcd_direct(d, nb - 4) << 4;
    return base + hi + rcd_rtree(d, m->align, 4);
}
/* literal; matched = usar tambien el byte mb (el de la ultima distancia) mientras sus bits coincidan */
static void rce_lit(rc_enc_t *e, rcp_t *probs, uint8_t c, int matched, uint8_t mb)
{
    uint32_t sym = 1;
    int same = matched;
    for (int i = 7; i >= 0; i--) {
        const int bit = (c >> i) & 1;
        if (same) {
            const int mbit = (mb >> i) & 1;
            rce_bit(e, &probs[0x100 + (mbit << 8) + sym], bit);
            same = bit == mbit;
        } else {
            rce_bit(e, &probs[sym], bit);
        }
        sym = (sym << 1) | (uint32_t)bit;
    }
}
static uint8_t rcd_lit(rc_dec_t *d, rcp_t *probs, int matched, uint8_t mb)
{
    uint32_t sym = 1;
    int same = matched;
    for (int i = 7; i >= 0; i--) {
        int bit;
        if (same) {
            const int mbit = (mb >> i) & 1;
            bit = rcd_bit(d, &probs[0x100 + (mbit << 8) + sym]);
            same = bit == mbit;
        } else {
            bit = rcd_bit(d, &probs[sym]);
        }
        sym = (sym << 1) | (uint32_t)bit;
    }
    return (uint8_t)sym;
}

/* ---------------- descomprimir ----------------
 * rc_decode: modo 0 = escribe en out los primeros 'stop' bytes (stop <= n) y para;
 *            modo 1 = no escribe: comprueba que lo descomprimido es igual a out (n bytes) -> verificar sin memoria.
 * Devuelve 1 si todo bien. */
static int rc_decode(const uint8_t *in, uint32_t inlen, uint8_t *out, uint32_t n, uint32_t stop, int verify)
{
    rc_model_t *m = (rc_model_t *)MPKZ_TMP_ALLOC(sizeof(rc_model_t));
    if (!m)
        return 0;
    rc_model_init(m);
    rc_dec_t d = { 0xFFFFFFFFu, 0, in, in + inlen, 0 };
    for (int i = 0; i < 5; i++)
        d.code = (d.code << 8) | rcd_byte(&d);
    if (stop > n)
        stop = n;
    uint32_t o = 0, rep0 = 0, pump = 16384;
    int st = 0, diff = 0;
    while (o < stop && !d.bad && !diff) {
        if (o >= pump) {
            MPKZ_PUMP();
            pump = o + 16384;
        }
        if (!rcd_bit(&d, &m->ismatch[st])) {
            rcp_t *pr = m->lit[o ? out[o - 1] >> (8 - RC_LC) : 0];
            const int matched = st >= 2 && rep0 < o;
            const uint8_t c = rcd_lit(&d, pr, matched, matched ? out[o - rep0 - 1] : 0);
            if (verify)
                diff = out[o] != c;
            else
                out[o] = c;
            o++;
            st = st >= 2 ? 1 : 0;
            continue;
        }
        uint32_t len;
        if (rcd_bit(&d, &m->isrep[st])) {
            len = rcd_len(&d, m, 1);
        } else {
            len = rcd_len(&d, m, 0);
            rep0 = rcd_dist(&d, m, len);
        }
        if (rep0 >= o || len > n - o) {
            d.bad = 1;
            break;
        }
        if (len > stop - o)
            len = stop - o;
        const uint8_t *s = out + o - rep0 - 1;
        if (verify) {
            for (uint32_t k = 0; k < len && !diff; k++)
                diff = out[o + k] != s[k];
        } else {
            for (uint32_t k = 0; k < len; k++)
                out[o + k] = s[k];
        }
        o += len;
        st = st < 2 ? 2 : 3;
    }
    free(m);
    return !d.bad && !diff && o == stop;
}
static int rc_decompress(const uint8_t *in, uint32_t inlen, uint8_t *out, uint32_t n)
{
    return rc_decode(in, inlen, out, n, n, 0);
}

/* ---------------- comprimir ---------------- */
#ifndef RC_WBITS
#define RC_WBITS 14   /* ventana de 16 KiB: prev = 32 KiB de uint16 (MEDIDO: mas ventana casi no gana) */
#endif
#ifndef RC_HBITS
#define RC_HBITS 12   /* 4096 cabezas de 4 bytes = 16 KiB */
#endif
#ifndef RC_DEPTH
#define RC_DEPTH 16
#endif
#define RC_WIN (1u << RC_WBITS)
static uint32_t rc_h3(const uint8_t *p) { return (((uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]) * 2654435761u) >> (32 - RC_HBITS); }

typedef struct {
    int32_t *head;
    uint16_t *prev;
} rc_mf_t;
static void rc_mf_insert(rc_mf_t *mf, const uint8_t *in, uint32_t n, uint32_t i)
{
    if (i + 3 > n)
        return;
    const uint32_t h = rc_h3(in + i);
    const int32_t c = mf->head[h];
    uint32_t delta = c < 0 ? 0 : i - (uint32_t)c;
    mf->prev[i & (RC_WIN - 1)] = (uint16_t)(delta < RC_WIN ? delta : 0);
    mf->head[h] = (int32_t)i;
}
static uint32_t rc_mf_find(rc_mf_t *mf, const uint8_t *in, uint32_t n, uint32_t i, uint32_t *bdist)
{
    uint32_t best = 0;
    if (i + 3 > n)
        return 0;
    const uint32_t maxl = n - i < RC_MAXM ? n - i : RC_MAXM;
    int32_t c = mf->head[rc_h3(in + i)];
    for (int k = 0; k < RC_DEPTH && c >= 0; k++) {
        const uint32_t dd = i - (uint32_t)c;
        if (dd == 0 || dd >= RC_WIN)
            break;
        if (in[c + best] == in[i + best]) {
            uint32_t l = 0;
            while (l < maxl && in[c + l] == in[i + l])
                l++;
            if (l > best) {
                best = l;
                *bdist = dd - 1;
                if (l == maxl)
                    break;
            }
        }
        const uint16_t pd = mf->prev[(uint32_t)c & (RC_WIN - 1)];
        if (!pd)
            break;
        c -= pd;
    }
    return best;
}
static uint32_t rc_match_len(const uint8_t *in, uint32_t n, uint32_t i, uint32_t dist)
{
    if (dist >= i)
        return 0;
    const uint32_t maxl = n - i < RC_MAXM ? n - i : RC_MAXM;
    uint32_t l = 0;
    while (l < maxl && in[i - dist - 1 + l] == in[i + l])
        l++;
    return l;
}
/* devuelve el largo comprimido (0 = no cabe en outcap o sin memoria) */
static uint32_t rc_compress(const uint8_t *in, uint32_t n, uint8_t *out, uint32_t outcap)
{
    rc_model_t *m = (rc_model_t *)MPKZ_TMP_ALLOC(sizeof(rc_model_t));
    rc_mf_t mf;
    mf.head = (int32_t *)MPKZ_TMP_ALLOC(sizeof(int32_t) << RC_HBITS);
    mf.prev = (uint16_t *)MPKZ_TMP_ALLOC(sizeof(uint16_t) * RC_WIN);
    if (!m || !mf.head || !mf.prev) {
        free(m);
        free(mf.head);
        free(mf.prev);
        return 0;
    }
    rc_model_init(m);
    for (uint32_t i = 0; i < (1u << RC_HBITS); i++)
        mf.head[i] = -1;
    rc_enc_t e = { 0, 0xFFFFFFFFu, 0, 1, out, out + outcap, 0 };
    uint32_t i = 0, rep0 = 0, pump = 4096;
    int st = 0;
    while (i < n) {
        if (i >= pump) {
            MPKZ_PUMP();
            pump = i + 4096;
        }
        uint32_t dist = 0, len = rc_mf_find(&mf, in, n, i, &dist);
        const uint32_t rl = rc_match_len(in, n, i, rep0);
        int userep = 0;
        if (rl >= RC_MINM && rl + 1 >= len) {
            len = rl;
            userep = 1;
        }
        if (!userep && (len < 3 || (len == 3 && dist >= 4096)))
            len = 0;
        /* perezoso: si en la siguiente posicion hay algo claramente mas largo, literal ahora */
        if (len >= RC_MINM && len < 32 && i + 1 < n) {
            rc_mf_insert(&mf, in, n, i);
            uint32_t d2 = 0;
            const uint32_t l2 = rc_mf_find(&mf, in, n, i + 1, &d2);
            const uint32_t r2 = rc_match_len(in, n, i + 1, rep0);
            if (l2 > len + 1 || r2 > len + 1)
                len = 0;
            if (len == 0) {
                rcp_t *pr = m->lit[i ? in[i - 1] >> (8 - RC_LC) : 0];
                rce_bit(&e, &m->ismatch[st], 0);
                const int matched = st >= 2 && rep0 < i;
                rce_lit(&e, pr, in[i], matched, matched ? in[i - rep0 - 1] : 0);
                st = st >= 2 ? 1 : 0;
                i++;
                continue;
            }
        } else if (len < RC_MINM) {
            rc_mf_insert(&mf, in, n, i);
            rcp_t *pr = m->lit[i ? in[i - 1] >> (8 - RC_LC) : 0];
            rce_bit(&e, &m->ismatch[st], 0);
            const int matched = st >= 2 && rep0 < i;
            rce_lit(&e, pr, in[i], matched, matched ? in[i - rep0 - 1] : 0);
            st = st >= 2 ? 1 : 0;
            i++;
            continue;
        } else {
            rc_mf_insert(&mf, in, n, i);
        }
        rce_bit(&e, &m->ismatch[st], 1);
        if (userep) {
            rce_bit(&e, &m->isrep[st], 1);
            rce_len(&e, m, 1, len);
        } else {
            rce_bit(&e, &m->isrep[st], 0);
            rce_len(&e, m, 0, len);
            rce_dist(&e, m, len, dist);
            rep0 = dist;
        }
        for (uint32_t k = 1; k < len; k++)
            rc_mf_insert(&mf, in, n, i + k);
        i += len;
        st = st < 2 ? 2 : 3;
        if (e.overflow)
            break;
    }
    for (int k = 0; k < 5; k++)
        rce_shift(&e);
    free(m);
    free(mf.head);
    free(mf.prev);
    if (e.overflow)
        return 0;
    return (uint32_t)(e.out - out);
}
