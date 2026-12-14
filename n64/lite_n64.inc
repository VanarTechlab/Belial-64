/* ======================================================================================
   Belial 64 Lite (2026-12-08): todo el juego dentro de la ROM de 64 MB, sin SD.
   Se incluye desde sdl_n64.c solo si N64_LITE es 1.

   - Disco virtual "lite:/" sobre el DFS de la ROM. El motor abre los archivos con fopen/stat
     como siempre y aqui se descomprimen solos. Tres formatos dentro del DFS:
       * "DCA"  = archivo comprimido entero con mkasset (nivel 2).
       * "B64B" = archivo comprimido en bloques de 16 KiB (graficos de monstruos y heroes, que se
                  leen fotograma a fotograma porque no caben en la RAM).
       * cualquier otra cosa = sin comprimir.
   - Los archivos enteros se descomprimen directamente en la memoria del motor ("in situ"): no se
     duplica la RAM. El descompresor necesita unos pocos bytes mas alla del final (margen <= ~1 KiB,
     MEDIDO); se guardan antes y se restauran despues, con el reparto de memoria bloqueado.
   - La memoria del cartucho ES la ROM: cart_card_rd_cart queda prohibido (red de seguridad).
   ====================================================================================== */
#include <dragonfs.h>
#include <asset.h>
#include <wav64.h>
#include <system.h>
#include <dir.h>

extern int decompress_aplib_full_fast(const void *in, int cmp_size, void *out);
extern int decompress_shrinkler_full_fast(const uint8_t *in, int insize, uint8_t *out); /* prueba V: heroe a nivel 3 */
extern void __malloc_lock(struct _reent *);
extern void __malloc_unlock(struct _reent *);

/* Candado del cartucho (prueba E): las ordenes a la SD del EverDrive no pueden mezclarse con lecturas
   de la ROM. Lo cogen la SD (__wrap_cart_card_*), estas lecturas y el relleno del sonido. */
static kmutex_t pi_mtx;
static int pi_mtx_ok;

/* ---- lectura de la ROM (libdragon admite direcciones desalineadas) ---- */
static void rom_read(void *dst, uint32_t addr, uint32_t len)
{
    if (!len)
        return;
    if (pi_mtx_ok)
        kmutex_lock(&pi_mtx);
    data_cache_hit_writeback_invalidate(dst, len);
    dma_read(dst, addr, len);
    if (pi_mtx_ok)
        kmutex_unlock(&pi_mtx);
}

/* ---- cabecera de mkasset ("DCA" version '5') ---- */
typedef struct {
    uint32_t cmp, orig, margin, hdr; /* hdr = bytes de cabecera (par) */
    int algo;
} dca_t;

static int dca_parse(const uint8_t *b, dca_t *h)
{
    if (b[0] != 'D' || b[1] != 'C' || b[2] != 'A' || b[3] != '5')
        return 0;
    const uint8_t *p = b + 5;
    uint32_t v[3];
    for (int k = 0; k < 3; k++) {
        uint32_t r = 0;
        int s = 0;
        uint8_t c;
        do {
            c = *p++;
            r |= (uint32_t)(c & 0x7F) << s;
            s += 7;
        } while (c & 0x80);
        v[k] = r;
    }
    h->cmp = v[0];
    h->orig = v[1];
    h->margin = v[2];
    h->hdr = (uint32_t)(p - b);
    if (h->hdr & 1)
        h->hdr++;
    h->algo = (b[4] >> 4) & 3; /* ASSET_FLAG_ALGO: bits 4-5 de flags (MEDIDO: 0x25 -> nivel 2) */
    return 1;
}

/* tamano de bufer que necesita la descompresion in situ, y donde va lo comprimido */
static uint32_t dca_bufsize(const dca_t *h, uint32_t *cmp_off)
{
    uint32_t bufsize = h->orig + h->margin + 8;
    uint32_t off = bufsize - h->cmp;
    while (off & 3) {
        off++;
        bufsize++;
    }
    if (cmp_off)
        *cmp_off = off;
    return bufsize;
}

static unsigned lite_unpack_ms, lite_unpack_kib, lite_guard_n, lite_copy_n;

/* descomprime in situ: 'buf' tiene sitio para dca_bufsize() bytes */
static int dca_unpack(uint32_t rom_data, const dca_t *h, uint8_t *buf)
{
    uint32_t off;
    dca_bufsize(h, &off);
    uint32_t t0 = (uint32_t)get_ticks();
    rom_read(buf + off, rom_data, h->cmp);
    int n;
    if (h->algo == 2) {
        n = decompress_aplib_full_fast(buf + off, (int)h->cmp, buf);
    } else if (h->algo == 3) { /* prueba V: graficos del heroe (shrinkler, mas lento; solo al cargar) */
        n = decompress_shrinkler_full_fast(buf + off, (int)h->cmp, buf);
    } else {
        n64_log("lite: algoritmo %d no soportado", h->algo);
        return 0;
    }
    lite_unpack_ms += (unsigned)TICKS_TO_MS((uint32_t)get_ticks() - t0);
    n64_prof_add(46, (unsigned)TICKS_TO_US((uint32_t)get_ticks() - t0)); /* FPS7: descomprimir, por segundo */
    lite_unpack_kib += h->orig / 1024;
    if (n != (int)h->orig) {
        n64_log("lite: descompresion MAL (%d de %u)", n, (unsigned)h->orig);
        return 0;
    }
    return 1;
}

/* descomprime en un bufer del motor de exactamente h->orig bytes (o mas): lo que se escriba
   detras se guarda antes y se restaura despues */
static int dca_unpack_guard(uint32_t rom_data, const dca_t *h, uint8_t *dst, uint32_t dst_cap)
{
    uint32_t need = dca_bufsize(h, NULL);
    if (dst_cap >= need)
        return dca_unpack(rom_data, h, dst);
    uint32_t extra = need - dst_cap;
    if (((uintptr_t)dst & 3) != 0 || extra > 2048) {
        /* raro: bufer desalineado o margen grande -> por memoria aparte */
        uint8_t *tmp = (uint8_t *)memalign(16, need);
        if (!tmp) {
            n64_log("lite: sin memoria para descomprimir %u KiB", (unsigned)(need / 1024));
            return 0;
        }
        int ok = dca_unpack(rom_data, h, tmp);
        if (ok)
            memcpy(dst, tmp, dst_cap < h->orig ? dst_cap : h->orig);
        free(tmp);
        lite_copy_n++;
        return ok;
    }
    static uint8_t saved[2048];
    /* orden fijo de candados: primero el del cartucho, luego el de la memoria (evita bloqueo mutuo) */
    if (pi_mtx_ok)
        kmutex_lock(&pi_mtx);
    __malloc_lock(_REENT);
    memcpy(saved, dst + dst_cap, extra);
    int ok = dca_unpack(rom_data, h, dst);
    memcpy(dst + dst_cap, saved, extra);
    __malloc_unlock(_REENT);
    if (pi_mtx_ok)
        kmutex_unlock(&pi_mtx);
    lite_guard_n++;
    return ok;
}

/* ---- cache de bloques descomprimidos (formatos B64B y B64V) ---- */
/* FPS12: antes 8 (+4) casillas fijas de 18 KiB. Ahora la misma memoria es un anillo por bytes: con los
   bloques por direccion (B64V, de 0,1 a 16 KiB, media ~11 KiB) caben mas bloques en la misma memoria.
   Un bloque nuevo se escribe detras del ultimo y borra los que pise (el mas antiguo primero). */
#define LB_SLOTS 8
#define LB_EXTRA 4 /* FPS7: hasta 4 x 18 KiB mas, pedidos al empezar a jugar cada piso si sobra memoria */
static int lb_n = LB_SLOTS; /* en unidades de 18 KiB (para los registros) */
#define LB_SLOT_CAP (16384 + 2048)
static uint8_t *lb_mem, *lb_mem2;
static int lb_n2; /* unidades en lb_mem2 */
static uint32_t lb_cap1, lb_cap2, lb_w, lb_seq;
#define LB_ENT 64
typedef struct {
    uint32_t rom, idx, at, need, len, seq;
} lb_ent_t;
static lb_ent_t lb_e[LB_ENT];
static int lb_ne;
static unsigned lb_hits, lb_misses;

static inline uint8_t *lb_ptr(uint32_t at)
{
    return at < lb_cap1 ? lb_mem + at : lb_mem2 + (at - lb_cap1);
}

static void lb_drop(int i)
{
    lb_e[i] = lb_e[--lb_ne];
}

static int lb_init(void)
{
    if (lb_mem)
        return 1;
    lb_mem = (uint8_t *)memalign(16, LB_SLOTS * LB_SLOT_CAP);
    lb_n = LB_SLOTS;
    if (!lb_mem) {
        lb_n = 4;
        lb_mem = (uint8_t *)memalign(16, 4 * LB_SLOT_CAP);
    }
    lb_cap1 = lb_mem ? (uint32_t)lb_n * LB_SLOT_CAP : 0;
    lb_cap2 = 0;
    lb_w = 0;
    lb_ne = 0;
    n64_log("lite: cache de bloques %u KiB en anillo", (unsigned)(lb_cap1 / 1024));
    if (!lb_mem)
        n64_log("lite: sin memoria para la cache de bloques");
    return lb_mem != NULL;
}

static int heap_free_kib(void);
static int n64_largest_kib(void);
/* FPS7: memoria de mas (la que en la FPS6 iba al segundo anillo de monstruos: casi no ayudo) */
static int lb_mem2_tail; /* FPS13: lb_mem2 es la cola del bloque fijo (no se suelta con free) */
static void lite_lb_tail_give(uint8_t *p, uint32_t n)
{
    if (!lb_mem || lb_mem2)
        return;
    lb_mem2 = p;
    lb_mem2_tail = 1;
    lb_n2 = (int)(n / LB_SLOT_CAP);
    lb_n += lb_n2;
    lb_cap2 = n;
}
static void lite_lb_tail_drop(void)
{
    if (!lb_mem2_tail)
        return;
    for (int i = lb_ne - 1; i >= 0; i--)
        if (lb_e[i].at >= lb_cap1)
            lb_drop(i);
    if (lb_w >= lb_cap1)
        lb_w = 0;
    lb_n -= lb_n2;
    lb_n2 = 0;
    lb_cap2 = 0;
    lb_mem2 = NULL;
    lb_mem2_tail = 0;
    lb_tail_on = 0;
}
static void lite_lb_extra_try(void)
{
    if (!lb_mem || lb_mem2)
        return;
    lb_tail_want = 1;
    if (lb_tail_try()) { /* FPS13: primero la cola del bloque fijo (no gasta memoria del heap) */
        n64_log("lite: bloques de mas en la cola del bloque fijo: %u KiB (libre %d KiB)", (unsigned)(lb_cap2 / 1024), heap_free_kib());
        return;
    }
    const int fk = heap_free_kib();
    for (int k = LB_EXTRA; k >= 2 && !lb_mem2; k--) {
        const int want = k * LB_SLOT_CAP;
        if (fk * 1024 > want + 320 * 1024 && n64_largest_kib() * 1024 >= want + 1024) {
            lb_mem2 = (uint8_t *)memalign(16, want);
            if (lb_mem2) {
                lb_n2 = k;
                lb_n += k;
                lb_cap2 = (uint32_t)want;
            }
        }
    }
    n64_log("lite: bloques de mas %d x 18 KiB (libre antes %d KiB, despues %d KiB)", lb_n2, fk, heap_free_kib());
}
static void lite_lb_extra_release(void)
{
    lb_tail_want = 0;
    if (lb_mem2_tail) {
        lite_lb_tail_drop(); /* el anillo del CEL no se toca: la cola queda sin usar hasta que se vuelva a montar */
        return;
    }
    if (!lb_mem2)
        return;
    for (int i = lb_ne - 1; i >= 0; i--)
        if (lb_e[i].at >= lb_cap1)
            lb_drop(i);
    if (lb_w >= lb_cap1)
        lb_w = 0;
    lb_n -= lb_n2;
    lb_n2 = 0;
    lb_cap2 = 0;
    free(lb_mem2);
    lb_mem2 = NULL;
}

/* archivo B64B: "B64B" raw_size block_size nblocks offs[nblocks+1] (big endian, offsets desde el
   principio del archivo; cada bloque es un DCA completo)
   FPS12, archivo B64V: "B64V" raw_size 0 nblocks offs[nblocks+1] starts[nblocks+1] (bloques de tamano
   variable: el bloque i tiene los bytes [starts[i], starts[i+1]) del archivo; cortados en direcciones y
   fotogramas, ningun fotograma queda partido entre dos bloques) */
typedef struct {
    uint32_t rom, raw, bsize, nblocks;
    uint32_t *offs;
    uint32_t *starts; /* NULL en B64B (dentro del mismo malloc que offs) */
} lb_file_t;

/* reserva 'need' bytes en el anillo (borrando lo que pise) y devuelve la posicion */
static uint32_t lb_alloc(uint32_t need)
{
    const uint32_t end = lb_w < lb_cap1 ? lb_cap1 : lb_cap1 + lb_cap2;
    if (lb_w + need > end)
        lb_w = (lb_w < lb_cap1 && lb_cap2 >= need) ? lb_cap1 : 0;
    const uint32_t at = lb_w;
    for (int i = lb_ne - 1; i >= 0; i--)
        if (lb_e[i].at < at + need && at < lb_e[i].at + lb_e[i].need)
            lb_drop(i);
    if (lb_ne >= LB_ENT) { /* demasiados bloques pequenos: fuera el mas antiguo */
        int v = 0;
        for (int i = 1; i < lb_ne; i++)
            if (lb_e[i].seq < lb_e[v].seq)
                v = i;
        lb_drop(v);
    }
    lb_w = at + need;
    return at;
}

static const uint8_t *lb_get(lb_file_t *f, uint32_t idx, uint32_t *len_out)
{
    for (int i = 0; i < lb_ne; i++) {
        if (lb_e[i].rom == f->rom && lb_e[i].idx == idx) {
            lb_hits++;
            *len_out = lb_e[i].len;
            return lb_ptr(lb_e[i].at);
        }
    }
    if (!lb_init())
        return NULL;
    static uint8_t hb[32] __attribute__((aligned(16)));
    const uint32_t at = f->rom + f->offs[idx];
    rom_read(hb, at, 32);
    dca_t h;
    if (!dca_parse(hb, &h) || dca_bufsize(&h, NULL) > LB_SLOT_CAP) {
        n64_log("lite: bloque %u mal (rom %08lx)", (unsigned)idx, (unsigned long)at);
        return NULL;
    }
    const uint32_t need = (dca_bufsize(&h, NULL) + 15) & ~15u;
    const uint32_t pos = lb_alloc(need);
    uint8_t *slot = lb_ptr(pos);
    if (!dca_unpack(at + h.hdr, &h, slot))
        return NULL;
    lb_ent_t *e = &lb_e[lb_ne++];
    e->rom = f->rom;
    e->idx = idx;
    e->at = pos;
    e->need = need;
    e->len = h.orig;
    e->seq = ++lb_seq;
    lb_misses++;
    *len_out = h.orig;
    return slot;
}

static int lb_read(lb_file_t *f, uint32_t pos, uint8_t *dst, uint32_t len)
{
    while (len) {
        if (pos >= f->raw)
            return 0;
        uint32_t idx, in;
        if (f->starts) {
            uint32_t lo = 0, hi = f->nblocks; /* ultimo i con starts[i] <= pos */
            while (hi - lo > 1) {
                const uint32_t m = (lo + hi) >> 1;
                if (f->starts[m] <= pos)
                    lo = m;
                else
                    hi = m;
            }
            idx = lo;
            in = pos - f->starts[lo];
        } else {
            idx = pos / f->bsize;
            in = pos % f->bsize;
        }
        uint32_t blen = 0;
        const uint8_t *b = lb_get(f, idx, &blen);
        if (!b || in >= blen)
            return 0;
        uint32_t n = blen - in;
        if (n > len)
            n = len;
        memcpy(dst, b + in, n);
        dst += n;
        pos += n;
        len -= n;
    }
    return 1;
}

static int lb_open(uint32_t rom, lb_file_t *f)
{
    static uint8_t hb[16] __attribute__((aligned(16)));
    rom_read(hb, rom, 16);
    const int var = memcmp(hb, "B64V", 4) == 0;
    if (!var && memcmp(hb, "B64B", 4) != 0)
        return 0;
    f->rom = rom;
    f->raw = *(uint32_t *)(hb + 4);
    f->bsize = *(uint32_t *)(hb + 8);
    f->nblocks = *(uint32_t *)(hb + 12);
    const uint32_t nt = var ? 2 : 1;
    f->offs = (uint32_t *)malloc(nt * (f->nblocks + 1) * 4);
    f->starts = NULL;
    if (!f->offs)
        return 0;
    rom_read(f->offs, rom + 16, nt * (f->nblocks + 1) * 4);
    if (var)
        f->starts = f->offs + f->nblocks + 1;
    else if (!f->bsize) {
        free(f->offs);
        f->offs = NULL;
        return 0;
    }
    return 1;
}

/* ---- el disco virtual "lite:/" ---- */
enum { LF_RAW, LF_DCA, LF_BLK };
typedef struct {
    int kind;
    uint32_t rom, size, pos;
    dca_t h;
    lb_file_t b;
    uint8_t *cache; /* DCA leido a trozos: se descomprime entero aqui */
} lite_file_t;

/* "lite:/Diabdat\\Levels/x.CEL" -> "diabdat/levels/x.cel" (el DFS distingue mayusculas) */
static void lite_norm(const char *in, char *out, int cap)
{
    while (*in == '/' || *in == '\\')
        in++;
    int n = 0;
    for (; *in && n < cap - 1; in++) {
        char c = *in;
        if (c == '\\')
            c = '/';
        if (c >= 'A' && c <= 'Z')
            c += 32;
        if (c == '/' && n > 0 && out[n - 1] == '/')
            continue;
        out[n++] = c;
    }
    out[n] = 0;
}

static int lite_lookup(const char *name, uint32_t *rom, uint32_t *rsize)
{
    char p[256];
    lite_norm(name, p, sizeof p);
    uint32_t a = (uint32_t)dfs_rom_addr(p);
    if (!a)
        return 0;
    *rom = a;
    *rsize = (uint32_t)dfs_rom_size(p);
    return 1;
}

static int lite_is_dir(const char *name)
{
    char p[256], buf[256];
    lite_norm(name, p, sizeof p);
    size_t n = strlen(p);
    if (n && p[n - 1] == '/')
        p[n - 1] = 0;
    if (!p[0])
        return 1;
    char q[264];
    snprintf(q, sizeof q, "rom:/%s", p);
    dir_t d;
    (void)buf;
    return dir_findfirst(q, &d) >= 0;
}

static void *lite_open(char *name, int flags)
{
    if ((flags & 3) != O_RDONLY) {
        errno = EROFS;
        return NULL;
    }
    uint32_t rom, rsize;
    if (!lite_lookup(name, &rom, &rsize)) {
        errno = ENOENT;
        return NULL;
    }
    lite_file_t *f = (lite_file_t *)calloc(1, sizeof *f);
    if (!f) {
        errno = ENOMEM;
        return NULL;
    }
    f->rom = rom;
    static uint8_t hb[32] __attribute__((aligned(16)));
    memset(hb, 0, sizeof hb);
    rom_read(hb, rom, rsize < 32 ? rsize : 32);
    /* prueba A: con "rsize >= 16" ASSETS_VERSION (12 bytes comprimido) se leia sin descomprimir */
    if (rsize >= 8 && dca_parse(hb, &f->h)) {
        f->kind = LF_DCA;
        f->size = f->h.orig;
    } else if (rsize >= 16 && (memcmp(hb, "B64B", 4) == 0 || memcmp(hb, "B64V", 4) == 0) && lb_open(rom, &f->b)) {
        f->kind = LF_BLK;
        f->size = f->b.raw;
    } else {
        f->kind = LF_RAW;
        f->size = rsize;
    }
    return f;
}

static int lite_fstat(void *file, struct stat *st)
{
    lite_file_t *f = (lite_file_t *)file;
    memset(st, 0, sizeof *st);
    st->st_mode = S_IFREG | 0444;
    st->st_size = f->size;
    return 0;
}

static int lite_stat(char *name, struct stat *st)
{
    memset(st, 0, sizeof *st);
    uint32_t rom, rsize;
    if (lite_lookup(name, &rom, &rsize)) {
        void *f = lite_open(name, O_RDONLY);
        if (!f)
            return -1;
        lite_fstat(f, st);
        lite_file_t *lf = (lite_file_t *)f;
        free(lf->b.offs);
        free(lf);
        return 0;
    }
    if (lite_is_dir(name)) {
        st->st_mode = S_IFDIR | 0555;
        return 0;
    }
    errno = ENOENT;
    return -1;
}

static int lite_lseek(void *file, int ptr, int dir)
{
    lite_file_t *f = (lite_file_t *)file;
    int64_t np = dir == SEEK_SET ? ptr : dir == SEEK_CUR ? (int64_t)f->pos + ptr : (int64_t)f->size + ptr;
    if (np < 0) {
        errno = EINVAL;
        return -1;
    }
    f->pos = (uint32_t)np;
    return (int)f->pos;
}

static int lite_read(void *file, uint8_t *ptr, int len)
{
    lite_file_t *f = (lite_file_t *)file;
    if (len <= 0 || f->pos >= f->size)
        return 0;
    uint32_t n = (uint32_t)len;
    if (n > f->size - f->pos)
        n = f->size - f->pos;
    switch (f->kind) {
    case LF_RAW:
        rom_read(ptr, f->rom + f->pos, n);
        break;
    case LF_BLK:
        if (!lb_read(&f->b, f->pos, ptr, n)) {
            errno = EIO;
            return -1;
        }
        break;
    case LF_DCA:
        if (!f->cache && f->pos == 0 && n == f->size) {
            /* el caso normal: el motor lee el archivo entero de una vez */
            if (!dca_unpack_guard(f->rom + f->h.hdr, &f->h, ptr, (uint32_t)len)) {
                errno = EIO;
                return -1;
            }
            break;
        }
        if (!f->cache) {
            f->cache = (uint8_t *)memalign(16, dca_bufsize(&f->h, NULL));
            if (!f->cache || !dca_unpack(f->rom + f->h.hdr, &f->h, f->cache)) {
                free(f->cache);
                f->cache = NULL;
                errno = EIO;
                return -1;
            }
            n64_log("lite: lectura a trozos, %u KiB en memoria aparte", (unsigned)(f->size / 1024));
        }
        memcpy(ptr, f->cache + f->pos, n);
        break;
    }
    f->pos += n;
    return (int)n;
}

static int lite_close(void *file)
{
    lite_file_t *f = (lite_file_t *)file;
    free(f->cache);
    free(f->b.offs);
    free(f);
    return 0;
}

static int lite_findfirst(char *path, dir_t *dir)
{
    (void)path;
    (void)dir;
    return -1; /* el motor no necesita listar carpetas de la ROM */
}
static int lite_findnext(dir_t *dir)
{
    (void)dir;
    return -1;
}

static filesystem_t lite_fs = {
    .thread_safe = false,
    .open = lite_open,
    .fstat = lite_fstat,
    .stat = lite_stat,
    .lseek = lite_lseek,
    .read = lite_read,
    .close = lite_close,
    .findfirst = lite_findfirst,
    .findnext = lite_findnext,
};

/* devuelve la direccion en la ROM de "lite:/..." o "rom:/..." (archivo sin comprimir) */
static uint32_t lite_rom_addr(const char *path, uint32_t *size)
{
    const char *p = strstr(path, ":/");
    p = p ? p + 2 : path;
    uint32_t rom = 0, rs = 0;
    if (!lite_lookup(p, &rom, &rs))
        return 0;
    if (size)
        *size = rs;
    return rom;
}

static void lite_init(void)
{
    dfs_init(DFS_DEFAULT_LOCATION);
    asset_init_compression(2);
    wav64_init_compression(2);
    attach_filesystem("lite:/", &lite_fs);
    lb_init(); /* prueba L: la cache de bloques se reserva al arrancar (en la K se pedia al cargar el piso y no cabia) */
}

static void lite_log_stats(void)
{
    n64_log("lite: descomprimido %u KiB en %u ms (in situ %u, aparte %u), bloques %u aciertos / %u fallos",
        lite_unpack_kib, lite_unpack_ms, lite_guard_n, lite_copy_n, lb_hits, lb_misses);
}
