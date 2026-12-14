/* Belial 64 Lite, prueba AD: partidas en el Memory Pak (Controller Pak) cuando NO hay SD (emulador).
 *
 * El motor guarda en "mpk:/" (un disco en la RAM con carpetas). Ahi:
 *  - los archivos grandes de la partida (game, niveles temp/perm, levelseeds, additionalMissiles) se
 *    tiran al escribir y no existen al leer: los pisos se generan de nuevo, como en multijugador;
 *  - el resto (hero, heroitems, hotkeys, alijo, opciones) se guarda en la RAM.
 * Las carpetas de heroes (single_N_sv) y el alijo (stash_sv) se copian al Memory Pak del mando 1, una
 * nota por carpeta ("BL64.VT-HERON", "BL64.VT-STASH"), cuando el motor termina de guardar (n64_mpk_sync).
 * Al arrancar se leen las notas y se rellena el disco de la RAM.
 */
#include <cpakfs.h>
#include <joybus_accessory.h>
#include <cpak.h>
void joypad_accessory_detect_async(joypad_port_t port); /* interna de libdragon (joypad_accessory.c) */
/* prueba AE7: el estado interno de la deteccion (joypad_accessory_internal.h de libdragon 39d0d60; solo se usan los
   primeros campos y los de la prueba del Memory Pak) */
#include "joybus/joypad_internal.h"
#pragma GCC diagnostic ignored "-Wformat-truncation"
void n64_audio_pump(void);
#define MPKZ_PUMP() n64_audio_pump() /* prueba AJ: que no se corte la musica al comprimir */
/* prueba AK: los bufer de trabajo (comprimir, descomprimir, paquetes) salen del bloque fijo de 448 KiB (pila;
   free() lo reconoce) y solo si no cabe del heap. MEDIDO AJ: con todo en el heap, el hueco mas grande bajaba
   en cada guardado (90 -> 57 -> 28 KiB). */
static int mpk_tmp_big, mpk_tmp_heap;
static void *mpk_tmp_alloc(size_t n)
{
    void *p = n64_big_alloc(n);
    if (p) {
        mpk_tmp_big++;
        return p;
    }
    mpk_tmp_heap++;
    return malloc(n);
}
#define MPKZ_TMP_ALLOC(n) mpk_tmp_alloc(n)
#include "mpkz.inc" /* prueba AG: notas comprimidas (B64Z) */

#define MPK_MAXN 96 /* MJ21: con la FlashRAM caben mas heroes (sus carpetas existen aunque no esten cargadas) */
#define MPK_PATH 72
typedef struct {
    char path[MPK_PATH]; /* sin "/" al principio; las carpetas sin "/" al final */
    uint8_t *data;
    uint32_t size, cap;
    uint8_t used, isdir;
    uint8_t z;        /* prueba AH: data es un blob "B6RC" (game comprimido); rawsize = tamano del original */
    uint32_t rawsize;
} mpk_node_t;
typedef struct {
    mpk_node_t *n; /* NULL = archivo que se tira */
    uint32_t pos;
    uint8_t zgame; /* prueba AH: abierto para escribir "game": solo vale una escritura entera (ver __wrap_fwrite) */
} mpk_fh_t;
static int mpk_zopen; /* manijas abiertas de "game" (para no mirar fstat en cada fread/fwrite) */
static mpk_node_t mpk_n[MPK_MAXN];
static int mpk_mode;      /* 1 = no hay SD: el motor guarda en mpk:/ */
static int mpk_cpak;      /* 1 = hay Memory Pak montado en cpak:/ */
static int mpk_dirty;
static uint32_t mpk_saved_hash[MPK_MAXN]; /* por nota escrita: ver mpk_note_slot */
static char mpk_saved_name[MPK_MAXN][24];
static int mpk_flash;      /* MJ21: 1 = el cartucho tiene FlashRAM */
static int mpk_store;      /* MJ21: 1 = se guarda en la FlashRAM, 0 = en el Controller Pak */
static int mpk_open_count; /* MJ21: archivos abiertos (no se suelta una carpeta con algo abierto) */
static void mpk_ensure(const char *p);

int n64_mpk_mode(void);
int n64_mpk_mode(void) { return mpk_mode; }

static void mpk_norm(const char *in, char *out)
{
    int o = 0;
    while (*in == '/' || *in == '\\')
        in++;
    for (; *in && o < MPK_PATH - 1; in++) {
        char c = *in == '\\' ? '/' : *in;
        if (c == '/' && o > 0 && out[o - 1] == '/')
            continue;
        out[o++] = c;
    }
    while (o > 0 && out[o - 1] == '/')
        o--;
    out[o] = 0;
}
static const char *mpk_base(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}
/* archivos que no caben en el Memory Pak: se tiran (prueba AH: "game", levelseeds y additionalMissiles ya
   se guardan; los pisos no) */
static int mpk_discard(const char *p)
{
    const char *b = mpk_base(p);
    return strncmp(b, "templ", 5) == 0 || strncmp(b, "temps", 5) == 0 || strncmp(b, "perml", 5) == 0
        || strncmp(b, "perms", 5) == 0;
}
static int mpk_is_game(const char *p) { return strcmp(mpk_base(p), "game") == 0; }
static mpk_node_t *mpk_find(const char *p)
{
    for (int i = 0; i < MPK_MAXN; i++)
        if (mpk_n[i].used && strcmp(mpk_n[i].path, p) == 0)
            return &mpk_n[i];
    return NULL;
}
static mpk_node_t *mpk_new(const char *p, int isdir)
{
    for (int i = 0; i < MPK_MAXN; i++)
        if (!mpk_n[i].used) {
            memset(&mpk_n[i], 0, sizeof mpk_n[i]);
            snprintf(mpk_n[i].path, MPK_PATH, "%s", p);
            mpk_n[i].used = 1;
            mpk_n[i].isdir = (uint8_t)isdir;
            return &mpk_n[i];
        }
    return NULL;
}
static int mpk_is_dir(const char *p)
{
    if (p[0] == 0)
        return 1;
    mpk_node_t *n = mpk_find(p);
    if (n)
        return n->isdir;
    const size_t l = strlen(p);
    for (int i = 0; i < MPK_MAXN; i++)
        if (mpk_n[i].used && strncmp(mpk_n[i].path, p, l) == 0 && mpk_n[i].path[l] == '/')
            return 1;
    return 0;
}

static void *mpk_open(char *name, int flags)
{
    char p[MPK_PATH];
    mpk_norm(name, p);
    mpk_ensure(p);
    mpk_fh_t *h = (mpk_fh_t *)calloc(1, sizeof *h);
    if (!h) {
        errno = ENOMEM;
        return NULL;
    }
    const int acc = flags & O_ACCMODE;
    if (mpk_discard(p)) {
        if (acc == O_RDONLY || !(flags & O_CREAT)) {
            free(h);
            errno = ENOENT;
            return NULL;
        }
        mpk_open_count++;
        return h; /* se escribe y se tira */
    }
    mpk_node_t *n = mpk_find(p);
    if (n && n->isdir) {
        free(h);
        errno = EISDIR;
        return NULL;
    }
    if (!n) {
        if (!(flags & O_CREAT)) {
            free(h);
            errno = ENOENT;
            return NULL;
        }
        n = mpk_new(p, 0);
        if (!n) {
            free(h);
            errno = ENOSPC;
            return NULL;
        }
    }
    if (mpk_is_game(p) && acc != O_RDONLY) {
        /* prueba AH: no se vacia todavia; el blob nuevo sustituye al viejo en __wrap_fwrite */
        h->zgame = 1;
        h->n = n;
        h->pos = 0;
        mpk_zopen++;
        mpk_open_count++;
        return h;
    }
    if (n->z)
        mpk_zopen++;
    if (acc != O_RDONLY && (flags & O_TRUNC)) {
        n->size = 0;
        n->z = 0;
        mpk_dirty = 1;
    }
    h->n = n;
    h->pos = (flags & O_APPEND) ? n->size : 0;
    mpk_open_count++;
    return h;
}
static int mpk_read(void *f, uint8_t *ptr, int len)
{
    mpk_fh_t *h = (mpk_fh_t *)f;
    if (h->n && h->n->z) {
        n64_log("Memory Pak: lectura de game sin pasar por fread entero (pos %u, %d bytes): NO SE PUEDE", (unsigned)h->pos, len);
        errno = EIO;
        return -1;
    }
    if (!h->n || h->pos >= h->n->size)
        return 0;
    uint32_t k = h->n->size - h->pos;
    if (k > (uint32_t)len)
        k = (uint32_t)len;
    memcpy(ptr, h->n->data + h->pos, k);
    h->pos += k;
    return (int)k;
}
static int mpk_write(void *f, uint8_t *ptr, int len)
{
    mpk_fh_t *h = (mpk_fh_t *)f;
    if (!h->n)
        return len;
    if (h->zgame) {
        n64_log("Memory Pak: escritura de game a trozos (pos %u, %d bytes): NO SE PUEDE", (unsigned)h->pos, len);
        errno = ENOSPC;
        return -1;
    }
    mpk_node_t *n = h->n;
    const uint32_t end = h->pos + (uint32_t)len;
    if (end > n->cap) {
        uint32_t nc = n->cap ? n->cap : 256;
        while (nc < end)
            nc *= 2;
        uint8_t *nd = (uint8_t *)realloc(n->data, nc);
        if (!nd) {
            errno = ENOSPC;
            return -1;
        }
        n->data = nd;
        n->cap = nc;
    }
    if (h->pos > n->size)
        memset(n->data + n->size, 0, h->pos - n->size);
    memcpy(n->data + h->pos, ptr, (size_t)len);
    h->pos = end;
    if (end > n->size)
        n->size = end;
    mpk_dirty = 1;
    return len;
}
static int mpk_lseek(void *f, int off, int dir)
{
    mpk_fh_t *h = (mpk_fh_t *)f;
    const int64_t size = h->n ? h->n->size : 0;
    int64_t np = dir == SEEK_SET ? off : dir == SEEK_CUR ? (int64_t)h->pos + off : size + off;
    if (np < 0) {
        errno = EINVAL;
        return -1;
    }
    h->pos = (uint32_t)np;
    return (int)np;
}
static int mpk_close(void *f)
{
    mpk_fh_t *h = (mpk_fh_t *)f;
    if (h->zgame || (h->n && h->n->z))
        mpk_zopen--;
    if (h->zgame && h->n && !h->n->z && h->n->size == 0) {
        /* se abrio "game" para escribir y no se guardo nada: que no quede un archivo vacio */
        memset(h->n, 0, sizeof *h->n);
    }
    if (mpk_open_count > 0)
        mpk_open_count--;
    free(f);
    return 0;
}
#define MPK_ZMAGIC 0x4D504B5Al
static int mpk_fstat(void *f, struct stat *st)
{
    mpk_fh_t *h = (mpk_fh_t *)f;
    memset(st, 0, sizeof *st);
    st->st_mode = S_IFREG;
    st->st_size = h->n ? (h->n->z ? h->n->rawsize : h->n->size) : 0;
    /* prueba AH: para que __wrap_fread/__wrap_fwrite reconozcan la manija */
    st->st_blocks = MPK_ZMAGIC;
    st->st_blksize = (long)(uintptr_t)h;
    return 0;
}
static int mpk_stat(char *name, struct stat *st)
{
    char p[MPK_PATH];
    mpk_norm(name, p);
    if (strchr(p, '/'))
        mpk_ensure(p);
    memset(st, 0, sizeof *st);
    if (mpk_is_dir(p)) {
        st->st_mode = S_IFDIR;
        return 0;
    }
    mpk_node_t *n = mpk_discard(p) ? NULL : mpk_find(p);
    if (!n) {
        errno = ENOENT;
        return -1;
    }
    st->st_mode = S_IFREG;
    st->st_size = n->z ? n->rawsize : n->size;
    return 0;
}
static int mpk_unlink(char *name)
{
    char p[MPK_PATH];
    mpk_norm(name, p);
    mpk_ensure(p);
    mpk_node_t *n = mpk_find(p);
    if (!n)
        return mpk_discard(p) ? 0 : (errno = ENOENT, -1);
    free(n->data);
    memset(n, 0, sizeof *n);
    mpk_dirty = 1;
    return 0;
}
static int mpk_mkdir(char *name, mode_t mode)
{
    (void)mode;
    char p[MPK_PATH];
    mpk_norm(name, p);
    if (mpk_is_dir(p)) {
        errno = EEXIST;
        return -1;
    }
    return mpk_new(p, 1) ? 0 : (errno = ENOSPC, -1);
}
/* entradas directas de la carpeta 'path' (archivos y carpetas); d_cookie = siguiente indice */
static int mpk_dir_from(const char *path, dir_t *d, int start)
{
    char p[MPK_PATH];
    mpk_norm(path, p);
    if (start == 0 && p[0])
        mpk_ensure(p);
    const size_t l = strlen(p);
    for (int i = start; i < MPK_MAXN; i++) {
        if (!mpk_n[i].used)
            continue;
        const char *q = mpk_n[i].path;
        if (l) {
            if (strncmp(q, p, l) != 0 || q[l] != '/')
                continue;
            q += l + 1;
        }
        if (strchr(q, '/'))
            continue;
        snprintf(d->d_name, sizeof d->d_name, "%s", q);
        d->d_type = mpk_n[i].isdir ? DT_DIR : DT_REG;
        d->d_size = mpk_n[i].z ? mpk_n[i].rawsize : mpk_n[i].size;
        d->d_cookie = (uint32_t)(i + 1);
        return 0;
    }
    errno = ENOENT;
    return -1;
}
static int mpk_findfirst(char *path, dir_t *d) { return mpk_dir_from(path, d, 0); }
static int mpk_findnext2(const char *path, dir_t *d) { return mpk_dir_from(path, d, (int)d->d_cookie); }
static int mpk_ftruncate(void *f, int len)
{
    mpk_fh_t *h = (mpk_fh_t *)f;
    if (h->n && (uint32_t)len < h->n->size) {
        h->n->size = (uint32_t)len;
        mpk_dirty = 1;
    }
    return 0;
}
static filesystem_t mpk_fs = {
    .thread_safe = false,
    .open = mpk_open,
    .fstat = mpk_fstat,
    .stat = mpk_stat,
    .lseek = mpk_lseek,
    .read = mpk_read,
    .write = mpk_write,
    .close = mpk_close,
    .unlink = mpk_unlink,
    .findfirst = mpk_findfirst,
    .findnext2 = mpk_findnext2,
    .ftruncate = mpk_ftruncate,
    .mkdir = mpk_mkdir,
};

/* ---- notas del Memory Pak ---- */
/* carpeta del disco de la RAM -> nombre de la nota (o 0 si no se guarda) */
static int mpk_note_name(const char *dir, char *out, size_t outsz)
{
    int num;
    if (sscanf(dir, "single_%d_sv", &num) == 1 && num >= 0 && num < 100) {
        char chk[32];
        snprintf(chk, sizeof chk, "single_%d_sv", num);
        if (strcmp(chk, dir) == 0) {
            snprintf(out, outsz, "BL64.VT-HERO%d", num);
            return 1;
        }
    }
    if (strcmp(dir, "stash_sv") == 0) {
        snprintf(out, outsz, "BL64.VT-STASH");
        return 1;
    }
    if (strcmp(dir, "config_sv") == 0) { /* MJ25: ajustes (diablo.ini) */
        snprintf(out, outsz, "BL64.VT-CONFIG");
        return 1;
    }
    return 0;
}
static int mpk_note_dir(const char *note, char *out, size_t outsz)
{
    int num;
    if (sscanf(note, "BL64.VT-HERO%d", &num) == 1) {
        snprintf(out, outsz, "single_%d_sv", num);
        return 1;
    }
    if (strcmp(note, "BL64.VT-STASH") == 0) {
        snprintf(out, outsz, "stash_sv");
        return 1;
    }
    if (strcmp(note, "BL64.VT-CONFIG") == 0) {
        snprintf(out, outsz, "config_sv");
        return 1;
    }
    return 0;
}
static uint32_t mpk_fnv(const uint8_t *p, uint32_t n, uint32_t h)
{
    for (uint32_t i = 0; i < n; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}
/* empaqueta los archivos de la carpeta 'dir': "B64M" n {u8 len, nombre, u32 tamano, datos} */
static uint8_t *mpk_pack(const char *dir, uint32_t *outlen)
{
    const size_t l = strlen(dir);
    uint32_t total = 8, count = 0;
    for (int i = 0; i < MPK_MAXN; i++) {
        const mpk_node_t *n = &mpk_n[i];
        if (!n->used || n->isdir || strncmp(n->path, dir, l) != 0 || n->path[l] != '/' || strchr(n->path + l + 1, '/'))
            continue;
        total += 1 + (uint32_t)strlen(n->path + l + 1) + 4 + n->size;
        count++;
    }
    if (count == 0) {
        *outlen = 0;
        return NULL;
    }
    uint8_t *b = (uint8_t *)mpk_tmp_alloc(total), *w = b;
    if (!b)
        return NULL;
    memcpy(w, "B64M", 4);
    w[4] = 1;
    w[5] = (uint8_t)count;
    w[6] = w[7] = 0;
    w += 8;
    for (int i = 0; i < MPK_MAXN; i++) {
        const mpk_node_t *n = &mpk_n[i];
        if (!n->used || n->isdir || strncmp(n->path, dir, l) != 0 || n->path[l] != '/' || strchr(n->path + l + 1, '/'))
            continue;
        const char *nm = n->path + l + 1;
        const uint8_t nl = (uint8_t)strlen(nm);
        *w++ = nl;
        memcpy(w, nm, nl);
        w += nl;
        w[0] = (uint8_t)(n->size >> 24);
        w[1] = (uint8_t)(n->size >> 16);
        w[2] = (uint8_t)(n->size >> 8);
        w[3] = (uint8_t)n->size;
        w += 4;
        memcpy(w, n->data, n->size);
        w += n->size;
    }
    *outlen = total;
    return b;
}
static int mpk_unpack(const char *dir, const uint8_t *b, uint32_t len)
{
    if (len < 8 || memcmp(b, "B64M", 4) != 0 || b[4] != 1)
        return 0;
    const uint32_t count = b[5];
    uint32_t pos = 8, got = 0;
    char p[MPK_PATH];
    if (!mpk_is_dir(dir))
        mpk_new(dir, 1);
    for (uint32_t k = 0; k < count && pos < len; k++) {
        const uint8_t nl = b[pos++];
        if (pos + nl + 4 > len)
            break;
        char nm[64];
        memcpy(nm, b + pos, nl < 63 ? nl : 63);
        nm[nl < 63 ? nl : 63] = 0;
        pos += nl;
        const uint32_t sz = ((uint32_t)b[pos] << 24) | ((uint32_t)b[pos + 1] << 16) | ((uint32_t)b[pos + 2] << 8) | b[pos + 3];
        pos += 4;
        if (pos + sz > len)
            break;
        snprintf(p, sizeof p, "%s/%s", dir, nm);
        mpk_node_t *n = mpk_find(p);
        if (!n)
            n = mpk_new(p, 0);
        if (!n)
            break;
        free(n->data);
        n->data = (uint8_t *)malloc(sz ? sz : 1);
        if (!n->data) {
            n->used = 0;
            break;
        }
        memcpy(n->data, b + pos, sz);
        n->size = n->cap = sz;
        n->z = (strcmp(nm, "game") == 0 && mpkz_is_gblob(n->data, sz)) ? 1 : 0; /* prueba AH */
        n->rawsize = n->z ? mpkz_gblob_raw(n->data) : 0;
        pos += sz;
        got++;
    }
    return (int)got;
}
static int mpk_saved_slot(const char *note)
{
    int freei = -1;
    for (int i = 0; i < MPK_MAXN; i++) {
        if (mpk_saved_name[i][0] && strcmp(mpk_saved_name[i], note) == 0)
            return i;
        if (!mpk_saved_name[i][0] && freei < 0)
            freei = i;
    }
    if (freei >= 0)
        snprintf(mpk_saved_name[freei], sizeof mpk_saved_name[0], "%s", note);
    return freei;
}

static void mpk_acc_log(const char *que)
{
    volatile joypad_accessory_t *a = &joypad_accessories_hot[JOYPAD_PORT_1];
    n64_log("Memory Pak: %s: tipo %d, paso %d, error %d, reintentos %u, estado 0x%02x", que, (int)a->type,
        (int)a->state, (int)a->error, (unsigned)a->retries, (unsigned)a->status);
}

/* una orden del mando con reintentos (MEDIDO: libdragon solo reintenta 2 veces) */
static int mpk_io(int wr, uint16_t addr, uint8_t *d)
{
    int r = -9;
    for (int i = 0; i < 6; i++) {
        r = wr ? joybus_accessory_write(JOYPAD_PORT_1, addr, d) : joybus_accessory_read(JOYPAD_PORT_1, addr, d);
        if (r == JOYBUS_ACCESSORY_IO_STATUS_OK)
            return r;
        wait_ms(5);
    }
    return r;
}

/* prueba AE7: prueba propia del Memory Pak (lo mismo que hace libdragon, pero con mas reintentos):
   banco 0, copia de la etiqueta (primeros 32 bytes), escribir un patron, leerlo, devolver la etiqueta. */
static __attribute__((noinline)) int mpk_probe_manual(void)
{
    uint8_t bak[32], pat[32], rd[32];
    memset(pat, 0, sizeof pat);
    const int r0 = mpk_io(1, 0x8000, pat); /* banco 0 */
    const int r1 = mpk_io(0, 0x0000, bak);
    n64_log("Memory Pak: prueba propia: banco 0 -> %d, leer etiqueta -> %d (%02x %02x %02x %02x)", r0, r1, bak[0],
        bak[1], bak[2], bak[3]);
    if (r1 != JOYBUS_ACCESSORY_IO_STATUS_OK)
        return 0;
    for (int i = 0; i < 32; i++)
        pat[i] = (uint8_t)(0x5A ^ (i * 37));
    const int r2 = mpk_io(1, 0x0000, pat);
    memset(rd, 0, sizeof rd);
    const int r3 = mpk_io(0, 0x0000, rd);
    const int ok = r2 == JOYBUS_ACCESSORY_IO_STATUS_OK && r3 == JOYBUS_ACCESSORY_IO_STATUS_OK && memcmp(rd, pat, 32) == 0;
    const int r4 = mpk_io(1, 0x0000, bak); /* devolver la etiqueta */
    memset(rd, 0, sizeof rd);
    const int r5 = mpk_io(0, 0x0000, rd);
    const int same = r5 == JOYBUS_ACCESSORY_IO_STATUS_OK && memcmp(rd, bak, 32) == 0;
    n64_log("Memory Pak: prueba propia: escribir %d, leer %d, igual %d, devolver %d, comprobado %d", r2, r3, ok, r4,
        same);
    n64_log_flush();
    return ok;
}


/* prueba AE8: el Memory Pak se reconoce pero cpakfs dice "sin formato o dañado" (ENODEV = la suma de la tabla FAT
   no cuadra en las dos copias). Solo LEER y apuntar las paginas 0-4 (ID, FAT, copia de la FAT, notas), dos veces,
   para saber si esta dañado de verdad o si la lectura llega mal. No se escribe nada. */
static __attribute__((noinline)) void mpk_diag(void)
{
    static uint8_t p1[5 * 256], p2[5 * 256];
    const int a = cpak_read(JOYPAD_PORT_1, 0, 0, p1, sizeof p1);
    const int b = cpak_read(JOYPAD_PORT_1, 0, 0, p2, sizeof p2);
    int dif = 0;
    for (int i = 0; i < (int)sizeof p1; i++)
        dif += p1[i] != p2[i];
    n64_log("Memory Pak (diag): leer 0-4: %d y %d (errno %d), bytes distintos entre las 2 lecturas: %d", a, b, errno,
        dif);
    for (int pg = 1; pg <= 2; pg++) {
        const uint8_t *f = p1 + pg * 256;
        unsigned sum = 0, libres = 0, usadas = 0, raras = 0;
        for (int i = 5; i < 128; i++) {
            sum += f[2 * i] + f[2 * i + 1];
            const unsigned e = ((unsigned)f[2 * i] << 8) | f[2 * i + 1];
            if (e == 3)
                libres++;
            else if (e == 1 || (e >= 5 && e < 128))
                usadas++;
            else
                raras++;
        }
        n64_log("Memory Pak (diag): FAT %s: suma guardada %u, calculada %u, libres %u, usadas %u, raras %u",
            pg == 1 ? "principal" : "copia", f[1], sum & 0xFF, libres, usadas, raras);
    }
    int fd = 0;
    for (int i = 0; i < 256; i++)
        fd += p1[256 + i] != p1[512 + i];
    n64_log("Memory Pak (diag): bytes distintos entre la FAT y su copia: %d", fd);
    for (int pg = 0; pg < 5; pg++) {
        char h[3 * 24 + 1];
        for (int i = 0; i < 24; i++)
            snprintf(h + 3 * i, 4, "%02x ", p1[pg * 256 + i]);
        n64_log("Memory Pak (diag): pagina %d: %s", pg, h);
    }
    for (int i = 0; i < 16; i++) {
        const uint8_t *n = p1 + 3 * 256 + i * 32;
        if (n[0] | n[1] | n[2] | n[3])
            n64_log("Memory Pak (diag): nota %d: juego %c%c%c%c, primera pagina %u", i, n[0], n[1], n[2], n[3], n[7]);
    }
    n64_log_flush();
}

#include "flash_n64.inc" /* MJ21: partidas en la FlashRAM del cartucho */

/* al arrancar sin SD: disco en la RAM + leer las notas del Memory Pak del mando 1 */
static __attribute__((noinline)) void mpk_start(void)
{
    mpk_mode = 1;
    attach_filesystem("mpk:/", &mpk_fs);
    int r = -1;
    n64_log("Memory Pak: montando el del mando 1...");
    mpk_acc_log("al empezar");
    n64_log_flush();
    volatile joypad_accessory_t *a = &joypad_accessories_hot[JOYPAD_PORT_1];
    /* prueba AE7: 1) esperar a que la deteccion de libdragon termine (hasta 2 s) y pedirla otra vez (3 veces);
       2) si no sale Memory Pak, la prueba propia con mas reintentos; si pasa, se le dice a libdragon que lo es. */
    for (int tries = 0; tries < 3 && r < 0; tries++) {
        int w = 0;
        while (w < 40 && (a->state != JOYPAD_ACCESSORY_STATE_IDLE ||
                             ((int)a->type == (int)JOYPAD_ACCESSORY_TYPE_UNKNOWN && w < 10))) {
            wait_ms(50);
            w++;
        }
        char que[32];
        snprintf(que, sizeof que, "intento %d (%d ms)", tries + 1, w * 50);
        mpk_acc_log(que);
        if ((int)a->type == (int)JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK) {
            r = cpakfs_mount(JOYPAD_PORT_1, "cpak:/");
            if (r < 0)
                n64_log("Memory Pak: montar dio %d (errno %d)", r, errno);
        }
        if (r < 0 && tries < 2 && a->state == JOYPAD_ACCESSORY_STATE_IDLE)
            joypad_accessory_detect_async(JOYPAD_PORT_1); /* detectarlo de nuevo */
        n64_log_flush();
    }
    if (r < 0 && (int)a->type != (int)JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK) {
        if (a->state != JOYPAD_ACCESSORY_STATE_IDLE) {
            n64_log("Memory Pak: la deteccion sigue a medias (paso %d): se corta", (int)a->state);
            disable_interrupts();
            a->state = JOYPAD_ACCESSORY_STATE_IDLE;
            enable_interrupts();
            wait_ms(100);
        }
        if (mpk_probe_manual()) {
            disable_interrupts();
            a->type = JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK;
            a->cpak_bankswitching = false;
            a->cpak_curbank = 0;
            a->error = JOYPAD_ACCESSORY_ERROR_NONE;
            enable_interrupts();
            r = cpakfs_mount(JOYPAD_PORT_1, "cpak:/");
            n64_log("Memory Pak: montado tras la prueba propia: %d (errno %d)", r, r < 0 ? errno : 0);
        }
    }
    if (r < 0) {
        const int e = errno;
        const int acc = (int)joypad_get_accessory_type(JOYPAD_PORT_1);
        n64_log("Memory Pak: no se pudo montar (errno %d, accesorio del mando 1: %d, Memory Pak = %d)", e, acc,
            (int)JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK);
        if (acc == (int)JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK)
            mpk_diag();
        errno = e;
        /* prueba AD3: un Memory Pak nuevo (p. ej. el de ares) viene sin formato: se formatea */
        if (e == ENODEV && acc == (int)JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK && !lite_sd) { /* prueba AE: en consola real (hay SD) nunca se formatea */
            const int fr = cpakfs_format(JOYPAD_PORT_1, false);
            n64_log("Memory Pak: sin formato -> formateado (%d, errno %d)", fr, fr < 0 ? errno : 0);
            if (fr >= 0)
                r = cpakfs_mount(JOYPAD_PORT_1, "cpak:/");
        }
    }
    if (r < 0) {
        n64_log("Memory Pak: no hay en el mando 1 (errno %d): se juega sin guardar", errno);
        return;
    }
    mpk_cpak = 1;
    cpakfs_stats_t cs;
    if (cpakfs_get_stats(JOYPAD_PORT_1, &cs) == 0)
        n64_log("Memory Pak: montado (paginas libres %d de %d, notas %d de %d)", cs.pages.total - cs.pages.used,
            cs.pages.total, cs.notes.used, cs.notes.total);
    n64_log_flush();
}

/* prueba AE5: leer las notas en el hilo del motor (MEDIDO AE4: leerlas en el hilo principal al arrancar dejaba
   la consola en "Invalid program counter" al empezar el motor; escribir desde el hilo del motor si funcionaba) */
static __attribute__((noinline)) void mpk_load_notes(void)
{
    if (mpk_store == 1) {
        fl_load_notes(); /* MJ21 */
        return;
    }
    if (!mpk_cpak)
        return;
    /* prueba AE3: primero se apuntan los nombres (como mucho 16 notas) y luego se leen; cada paso al
       registro de la SD al momento (AE2 se quedaba en pantalla azul al arrancar con la nota ya escrita) */
    char names[16][64];
    int nn = 0;
    {
        dir_t d;
        int k = dir_findfirst("cpak:/", &d);
        while (k == 0 && nn < 16) {
            n64_log("Memory Pak: nota %d: %s (%d bytes)", nn, d.d_name, (int)d.d_size);
            snprintf(names[nn++], sizeof names[0], "%s", d.d_name);
            k = dir_findnext("cpak:/", &d);
        }
        n64_log("Memory Pak: %d notas listadas", nn);
        n64_log_flush();
    }
    for (int q = 0; q < nn; q++) {
        char dir[MPK_PATH];
        if (!mpk_note_dir(names[q], dir, sizeof dir))
            continue;
        char full[96];
        snprintf(full, sizeof full, "cpak:/%s", names[q]);
        n64_log("Memory Pak: leyendo %s...", full);
        n64_log_flush();
        const int fd = open(full, O_RDONLY);
        if (fd < 0) {
            n64_log("Memory Pak: no se pudo abrir (errno %d)", errno);
            continue;
        }
        struct stat st;
        long sz = fstat(fd, &st) == 0 ? (long)st.st_size : -1;
        n64_log("Memory Pak: abierta, %ld bytes", sz);
        n64_log_flush();
        uint8_t *b = (sz > 0 && sz < 128 * 1024) ? (uint8_t *)mpk_tmp_alloc((size_t)sz) : NULL;
        long got = 0;
        while (b && got < sz) {
            const int r2 = read(fd, b + got, (size_t)(sz - got) > 4096 ? 4096 : (size_t)(sz - got));
            if (r2 <= 0)
                break;
            got += r2;
        }
        close(fd);
        n64_log("Memory Pak: leidos %ld de %ld bytes", got, sz);
        n64_log_flush();
        if (b && got == sz && sz >= 4 && memcmp(b, "B64Z", 4) == 0) {
            /* prueba AG: nota comprimida -> paquete B64M de siempre */
            const uint64_t tz = get_ticks_ms();
            uint32_t plen0 = 0;
            uint8_t *pk0 = mpkz_note_decode(b, (uint32_t)sz, &plen0);
            n64_log("Memory Pak: %s comprimida (%ld bytes) -> %u bytes en %u ms%s", names[q], sz, (unsigned)plen0,
                (unsigned)(get_ticks_ms() - tz), pk0 ? "" : " ERROR: NOTA ESTROPEADA, no se carga");
            free(b);
            b = pk0;
            sz = got = pk0 ? (long)plen0 : -1;
        }
        if (b && got == sz) {
            const int nf = mpk_unpack(dir, b, (uint32_t)sz);
            n64_log("Memory Pak: %s -> %s (%d archivos)", names[q], dir, nf);
            uint32_t plen = 0;
            uint8_t *pk = mpk_pack(dir, &plen);
            const int s2 = mpk_saved_slot(names[q]);
            if (s2 >= 0)
                mpk_saved_hash[s2] = pk ? mpk_fnv(pk, plen, 2166136261u) : 0;
            free(pk);
        }
        free(b);
        n64_log_flush();
    }
    mpk_dirty = 0;
}

/* lo llama el motor al terminar de guardar: escribe en el Memory Pak las carpetas que cambiaron */
void n64_mpk_sync(void);
void n64_mpk_sync(void)
{
    /* prueba AE2: decir siempre que se llamo y que hay en el disco de la RAM */
    {
        int nf = 0;
        char lst[400];
        int lo = 0;
        lst[0] = 0;
        for (int i = 0; i < MPK_MAXN; i++)
            if (mpk_n[i].used) {
                nf++;
                if (lo < (int)sizeof lst - 40)
                    lo += snprintf(lst + lo, sizeof lst - lo, " %s%s(%u)", mpk_n[i].path, mpk_n[i].isdir ? "/" : "",
                        (unsigned)mpk_n[i].size);
            }
        n64_log("Memory Pak: sincronizar (modo %d, montado %d, cambios %d, %d entradas):%s", mpk_mode, mpk_cpak,
            mpk_dirty, nf, lst);
    }
    if (!mpk_mode || (!mpk_cpak && mpk_store != 1) || !mpk_dirty) {
        n64_log_flush();
        return;
    }
    mpk_dirty = 0;
    if (mpk_store == 1) {
        fl_sync(); /* MJ21: en la FlashRAM */
        n64_log_flush();
        return;
    }
    const uint64_t t0 = get_ticks_ms();
    /* 1) carpetas que existen en la RAM */
    char seen[MPK_MAXN][24];
    int nseen = 0;
    for (int i = 0; i < MPK_MAXN; i++) {
        if (!mpk_n[i].used)
            continue;
        char dir[MPK_PATH], note[24];
        snprintf(dir, sizeof dir, "%s", mpk_n[i].path);
        char *s = strchr(dir, '/');
        if (s)
            *s = 0;
        if (!mpk_note_name(dir, note, sizeof note))
            continue;
        int dup = 0;
        for (int j = 0; j < nseen; j++)
            dup |= strcmp(seen[j], note) == 0;
        if (dup)
            continue;
        snprintf(seen[nseen++], sizeof seen[0], "%s", note);
        uint32_t plen = 0;
        uint8_t *pk = mpk_pack(dir, &plen);
        if (!pk)
            continue;
        const uint32_t h = mpk_fnv(pk, plen, 2166136261u);
        const int slot = mpk_saved_slot(note);
        if (slot >= 0 && mpk_saved_hash[slot] == h) {
            free(pk);
            continue;
        }
        char full[64];
        snprintf(full, sizeof full, "cpak:/%s", note);
        /* prueba AG: se escribe comprimida (B64Z); si no se puede comprimir (sin memoria), el B64M tal cual */
        const uint64_t tz = get_ticks_ms();
        uint32_t zlen = 0;
        int ncod = 0;
        uint8_t *z = mpkz_note_encode(pk, plen, &zlen, &ncod);
        const uint8_t *wbuf = z ? z : pk;
        const uint32_t wlen = z ? zlen : plen;
        n64_log("Memory Pak: %s: paquete %u bytes -> %s %u bytes (%u paginas, %d cifrados) en %u ms", note,
            (unsigned)plen, z ? "comprimido" : "SIN COMPRIMIR", (unsigned)wlen, (unsigned)((wlen + 255) / 256), ncod,
            (unsigned)(get_ticks_ms() - tz));
        const uint64_t tw = get_ticks_ms();
        FILE *f = fopen(full, "wb");
        int ok = f != NULL;
        /* prueba AJ: de pagina en pagina, rellenando el sonido entre una y otra (MEDIDO AI: 36 paginas
           = 559 ms seguidos sin sonido) */
        for (uint32_t o = 0; ok && o < wlen; o += 256) {
            const uint32_t c = wlen - o < 256 ? wlen - o : 256;
            ok = fwrite(wbuf + o, 1, c, f) == c && fflush(f) == 0;
            n64_audio_pump();
        }
        if (f && fclose(f) != 0)
            ok = 0;
        free(z);
        n64_log("Memory Pak: %s %s (%u bytes) en %u ms", note, ok ? "guardada" : "NO SE PUDO GUARDAR", (unsigned)wlen,
            (unsigned)(get_ticks_ms() - tw));
        if (!ok)
            n64_log("Memory Pak: errno %d", errno);
        if (ok && slot >= 0)
            mpk_saved_hash[slot] = h;
        free(pk);
    }
    /* 2) notas escritas antes cuya carpeta ya no existe (heroe borrado) */
    for (int i = 0; i < MPK_MAXN; i++) {
        if (!mpk_saved_name[i][0])
            continue;
        int alive = 0;
        for (int j = 0; j < nseen; j++)
            alive |= strcmp(seen[j], mpk_saved_name[i]) == 0;
        if (alive)
            continue;
        char full[64];
        snprintf(full, sizeof full, "cpak:/%s", mpk_saved_name[i]);
        const int rr = remove(full);
        n64_log("Memory Pak: %s borrada (%d)", mpk_saved_name[i], rr);
        mpk_saved_name[i][0] = 0;
        mpk_saved_hash[i] = 0;
    }
    n64_log("Memory Pak: sincronizado en %u ms (bufer de trabajo: %d del bloque fijo, %d del heap; hueco mas grande %d KiB)",
        (unsigned)(get_ticks_ms() - t0), mpk_tmp_big, mpk_tmp_heap, n64_largest_kib());
    n64_log_flush(); /* prueba AE2: al momento en la SD (si se apaga justo despues, no se pierde) */
}

/* ---- prueba AH: "game" comprimido, sin copia de 230 KB (lo llaman __wrap_fwrite y __wrap_fread) ---- */
static mpk_fh_t *mpk_fh_of(FILE *f)
{
    if (!mpk_mode || mpk_zopen <= 0 || !f)
        return NULL;
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || st.st_blocks != MPK_ZMAGIC)
        return NULL;
    return (mpk_fh_t *)(uintptr_t)st.st_blksize;
}
/* fwrite entero de "game": se comprime desde el bufer del motor (que queda descifrado: lo tira despues) */
static int mpk_game_write(mpk_fh_t *h, uint8_t *raw, uint32_t total)
{
    const uint64_t t0 = get_ticks_ms();
    uint32_t bl = 0;
    const char *err = "";
    uint8_t *blob = mpkz_game_pack(raw, total, &bl, &err);
    mpk_node_t *n = h->n;
    if (!blob) {
        n64_log("Memory Pak: game NO SE GUARDA (%s; %u bytes, libre %d KiB): solo el heroe", err, (unsigned)total,
            (int)(heap_free_kib()));
        free(n->data);
        n->data = NULL;
        n->size = n->cap = 0;
        n->z = 0;
        mpk_dirty = 1;
        return 0;
    }
    free(n->data);
    n->data = blob;
    n->size = n->cap = bl;
    n->z = 1;
    n->rawsize = total;
    h->pos = total;
    mpk_dirty = 1;
    n64_log("Memory Pak: game %u bytes -> %u comprimido en %u ms (bufer de trabajo: %d del bloque fijo, %d del heap)",
        (unsigned)total, (unsigned)bl, (unsigned)(get_ticks_ms() - t0), mpk_tmp_big, mpk_tmp_heap);
    return 1;
}
static int mpk_game_read(mpk_fh_t *h, uint8_t *out, uint32_t want)
{
    const uint64_t t0 = get_ticks_ms();
    mpk_node_t *n = h->n;
    if (want > n->rawsize)
        want = n->rawsize;
    const int ok = mpkz_game_unpack(n->data, n->size, out, want);
    h->pos = want;
    if (want > 64 || !ok)
        n64_log("Memory Pak: game leido %u de %u bytes en %u ms%s", (unsigned)want, (unsigned)n->rawsize,
            (unsigned)(get_ticks_ms() - t0), ok ? "" : " ERROR");
    return ok ? (int)want : -1;
}

/* ---- MJ21: para los menus (main menu y eleccion de heroe) ---- */
int n64_save_store(void);
int n64_save_has_flash(void);
int n64_save_has_cpak(void);
int n64_save_full(void);
int n64_save_set_store(int s);
int n64_save_copy_hero(int num, int *outnum);
int n64_save_store(void) { return mpk_store; }
int n64_save_has_flash(void) { return mpk_flash; }
int n64_save_has_cpak(void) { return mpk_cpak; }
int n64_save_full(void) { return fl_full; }
/* cambiar donde se guarda: 1 bien, 0 no hay FlashRAM, -1 no hay Controller Pak, -2 error al escribir */
int n64_save_set_store(int s)
{
    if (s == mpk_store)
        return 1;
    if (s == 1 && !mpk_flash)
        return 0;
    if (s == 0 && !mpk_cpak)
        return -1;
    if (mpk_flash && fl_rewrite_pref((uint32_t)s) != 0)
        return -2;
    /* fuera de la RAM las carpetas de partidas del sitio anterior */
    for (int i = 0; i < MPK_MAXN; i++) {
        if (!mpk_n[i].used)
            continue;
        char dir[MPK_PATH], note[24];
        snprintf(dir, sizeof dir, "%s", mpk_n[i].path);
        char *sl = strchr(dir, '/');
        if (sl)
            *sl = 0;
        if (!mpk_note_name(dir, note, sizeof note))
            continue;
        free(mpk_n[i].data);
        memset(&mpk_n[i], 0, sizeof mpk_n[i]);
    }
    memset(mpk_saved_hash, 0, sizeof mpk_saved_hash);
    memset(mpk_saved_name, 0, sizeof mpk_saved_name);
    memset(fl_loaded, 0, sizeof fl_loaded);
    mpk_store = s;
    n64_log("partidas: ahora en %s", s ? "el cartucho" : "el Controller Pak");
    mpk_load_notes();
    mpk_dirty = 0;
    return 1;
}
/* copia el heroe 'num' al otro sitio: 1 bien (*outnum = su numero alli), 0 no hay donde, -1 no cabe, -2 error */
int n64_save_copy_hero(int num, int *outnum)
{
    const int target = mpk_store == 1 ? 0 : 1;
    if ((target == 1 && !mpk_flash) || (target == 0 && !mpk_cpak))
        return 0;
    char dir[MPK_PATH];
    snprintf(dir, sizeof dir, "single_%d_sv", num);
    mpk_ensure(dir);
    uint32_t plen = 0;
    uint8_t *pk = mpk_pack(dir, &plen);
    if (!pk)
        return -2;
    const uint32_t h = mpk_fnv(pk, plen, 2166136261u);
    uint32_t zlen = 0;
    int ncod = 0;
    uint8_t *z = mpkz_note_encode(pk, plen, &zlen, &ncod);
    const uint8_t *buf = z ? z : pk;
    const uint32_t len = z ? zlen : plen;
    char note[24];
    int k = 0;
    for (; k < 99; k++) {
        snprintf(note, sizeof note, "BL64.VT-HERO%d", k);
        int used = 0;
        if (target == 1) {
            used = fl_find(note) >= 0;
        } else {
            char full[48];
            struct stat st;
            snprintf(full, sizeof full, "cpak:/%s", note);
            used = stat(full, &st) == 0;
        }
        if (!used)
            break;
    }
    int r = -2;
    if (k < 99 && target == 0) {
        cpakfs_stats_t cs;
        const int need = (int)((len + 255) / 256);
        if (cpakfs_get_stats(JOYPAD_PORT_1, &cs) == 0
            && (cs.pages.total - cs.pages.used < need || cs.notes.used >= cs.notes.total)) {
            r = -1;
        } else {
            char full[48];
            snprintf(full, sizeof full, "cpak:/%s", note);
            FILE *f = fopen(full, "wb");
            int ok = f != NULL;
            for (uint32_t o = 0; ok && o < len; o += 256) {
                const uint32_t c = len - o < 256 ? len - o : 256;
                ok = fwrite(buf + o, 1, c, f) == c && fflush(f) == 0;
                n64_audio_pump();
            }
            if (f && fclose(f) != 0)
                ok = 0;
            if (!ok)
                remove(full);
            r = ok ? 1 : -2;
        }
    } else if (k < 99) {
        fl_item_t it[FL_MAXE];
        const int n = (int)fl_cur.count;
        if (n >= FL_MAXE) {
            r = -1;
        } else {
            for (int i = 0; i < n; i++) {
                memset(&it[i], 0, sizeof it[i]);
                snprintf(it[i].name, sizeof it[i].name, "%s", fl_cur.e[i].name);
                it[i].src = (uint32_t)fl_bank * FL_BANK + fl_cur.e[i].off;
                it[i].len = fl_cur.e[i].len;
                it[i].hash = fl_cur.e[i].hash;
            }
            memset(&it[n], 0, sizeof it[n]);
            snprintf(it[n].name, sizeof it[n].name, "%s", note);
            it[n].ram = buf;
            it[n].len = len;
            it[n].hash = h;
            const int w = fl_write_image(it, n + 1, fl_cur.pref);
            r = w == 0 ? 1 : w == -2 ? -1 : -2;
            memset(fl_loaded, 0, sizeof fl_loaded); /* el sitio actual es el Controller Pak: nada cargado de aqui */
        }
    }
    free(z);
    free(pk);
    n64_log("copiar heroe %d (%s) a %s como %s: %d (%u bytes)", num, dir, target ? "el cartucho" : "el Controller Pak",
        note, r, (unsigned)len);
    if (outnum)
        *outnum = k;
    return r;
}
