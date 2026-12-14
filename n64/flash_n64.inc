/* flash_n64.inc - Belial 64 Lite MJ21: partidas en el cartucho.
 * SR1 (2026-12-12): SRAM en vez de FlashRAM. El tamano se mide al arrancar (trozos de 32 KiB hasta 512 KiB, sin
 * perder lo que hubiera escrito); los bancos son la mitad de lo que haya (32 KiB -> 2 de 16 KiB).
 *
 * Dos bancos (A = primera mitad, B = segunda mitad). Cada vez que algo cambia se escribe una imagen ENTERA en el
 * banco que no esta en uso y la cabecera (en el primer sector) se escribe la ULTIMA: si se apaga a medias, la
 * imagen anterior sigue valida. Al arrancar vale la cabecera correcta con el numero de serie mas alto.
 * Imagen: cabecera fl_hdr_t (1 KiB) + notas (las mismas de siempre del Memory Pak: "B64Z" comprimidas), cada una
 * alineada a 16 bytes.
 * Las notas NO se cargan todas en la RAM: la carpeta de un heroe se lee de la FlashRAM la primera vez que el motor
 * la usa (mpk_ensure) y, si hay mas de 3 cargadas, se suelta la menos usada que no tenga cambios sin guardar.
 * Todo acceso a la FlashRAM toma el candado del cartucho (pi_mtx) y espera los DMA (la musica lee la ROM). */
#include <sram.h>
#include <flashram.h>
/* de flashram_internal.h de libdragon (estan en libdragon.a) */
bool flashram_erase_sector_at_page(unsigned int page);
bool flashram_program_page(unsigned int page, const void *data);
/* FL1 (2026-12-13, version definitiva de guardado de la Lite): FlashRAM si el cartucho la tiene (EverDrive con
   "force flash", placas con FlashRAM, emuladores), si no SRAM (placas con SRAM), y siempre el Controller Pak.
   MEDIDO en la ED64 Plus: "force sram 128" escribe a veces tambien en la mitad de abajo (no sirve); "force sram"
   (32 KiB) y "force flash" (128 KiB) van bien. */
static int sv_flash;       /* 1 = FlashRAM, 0 = SRAM */
static size_t fl_page = 128;
/* SR1: la SRAM se ve como trozos de 32 KiB en el espacio del PI (0x08000000...). Algunos cartuchos solo tienen uno
   (32 KiB, repetido en todo el espacio), otros los tienen seguidos (128/256/512 KiB) y la de 96 KiB (Dezaemon)
   pone los trozos cada 256 KiB. Se prueban todas las posiciones y se quedan los trozos que son memoria de verdad
   y no son copia de otro. */
#define SR_SEGSZ 32768u
#define SR_MAXSEG 16
static uint32_t sr_seg[SR_MAXSEG]; /* posicion en el PI de cada trozo (logico i -> sr_seg[i]) */
static int sr_nseg;
static uint32_t fl_banksz; /* la mitad de la SRAM */
static char sr_summary[200]; /* SR4: se vuelve a anotar cuando ya se escribe el registro en la SD */
#define FL_BANK fl_banksz
#define FL_SECT (sv_flash ? 16384u : 4096u) /* FlashRAM: sector de borrado de 16 KiB; SRAM: de 4 KiB en 4 KiB */
#define FL_HDRSZ 1024u
#define FL_MAXE 24
#define FL_KEEP 3
typedef struct {
    char name[24];
    uint32_t off, len, hash; /* hash = FNV-1a del paquete B64M sin comprimir */
    uint32_t zhash;          /* SR5: FNV-1a de los bytes tal como estan en la SRAM (se comprueba sin descomprimir) */
} fl_ent_t;
typedef struct {
    char magic[8];
    uint32_t seq, count, pref, hsum; /* pref: 1 = guardar en el cartucho, 0 = en el Controller Pak */
    uint32_t banksz; /* SR3: tamano de banco con el que se escribio (el banco B empieza ahi) */
    fl_ent_t e[FL_MAXE];
} fl_hdr_t;
_Static_assert(sizeof(fl_hdr_t) <= FL_HDRSZ, "la cabecera no cabe en 1 KiB");
typedef struct {
    char name[24];
    const uint8_t *ram; /* NULL = se copia del banco actual */
    uint32_t src, len, hash; /* hash: el del paquete guardado (comprobacion al leer) */
    uint32_t rhash;          /* hash de la carpeta en la RAM (para saber si cambio) */
    uint8_t loaded;
} fl_item_t;
static fl_hdr_t fl_cur;
static int fl_bank = -1;
static uint8_t fl_loaded[FL_MAXE];
static uint32_t fl_rhash[FL_MAXE]; /* hash de la carpeta tal como quedo en la RAM al leerla (el orden de los archivos
                                      puede no ser el del paquete guardado) */
static uint32_t fl_tick[FL_MAXE], fl_clock;
static int fl_full; /* 1 = la ultima escritura no cabia */

static void fl_lock(void)
{
    if (pi_mtx_ok)
        kmutex_lock(&pi_mtx);
    dma_wait();
}
static void fl_unlock(void)
{
    if (pi_mtx_ok)
        kmutex_unlock(&pi_mtx);
}
/* lectura de la SRAM por un bufer alineado, partiendo en los bordes de los trozos de 32 KiB */
static void fl_read(void *dst, uint32_t off, uint32_t n)
{
    static uint8_t tmp[1024] __attribute__((aligned(16)));
    uint8_t *d = (uint8_t *)dst;
    if (sv_flash) {
        fl_lock();
        flashram_read(dst, off, n);
        fl_unlock();
        return;
    }
    fl_lock();
    while (n) {
        const uint32_t seg = off / SR_SEGSZ, so = off % SR_SEGSZ;
        if ((int)seg >= sr_nseg) {
            memset(d, 0xFF, n);
            break;
        }
        const uint32_t a = so & ~7u, skip = so - a;
        uint32_t len = (skip + n + 7u) & ~7u;
        if (len > sizeof tmp)
            len = sizeof tmp;
        if (a + len > SR_SEGSZ)
            len = SR_SEGSZ - a;
        data_cache_hit_writeback_invalidate(tmp, len);
        dma_read_raw_async(tmp, sr_seg[seg] + a, len);
        dma_wait();
        uint32_t take = len - skip;
        if (take > n)
            take = n;
        memcpy(d, tmp + skip, take);
        d += take;
        off += take;
        n -= take;
    }
    fl_unlock();
}
static uint32_t fl_hsum(const fl_hdr_t *h)
{
    fl_hdr_t c = *h;
    c.hsum = 0;
    return mpk_fnv((const uint8_t *)&c, sizeof c, 2166136261u);
}
/* SR3: cabecera valida leida en la posicion at (0 = banco A, banksz = banco B) */
/* SR5: FNV-1a de len bytes de la SRAM desde off */
static uint32_t fl_zhash_sram(uint32_t off, uint32_t len)
{
    uint8_t buf[512];
    uint32_t hh = 2166136261u;
    while (len) {
        const uint32_t n = len < sizeof buf ? len : (uint32_t)sizeof buf;
        fl_read(buf, off, n);
        hh = mpk_fnv(buf, n, hh);
        off += n;
        len -= n;
    }
    return hh;
}
/* FL1: cabecera de las partidas de la FlashRAM de la v1.0 (MJ21..damero2): sin banksz ni zhash */
typedef struct {
    char name[24];
    uint32_t off, len, hash;
} fl_ent_old_t;
typedef struct {
    char magic[8];
    uint32_t seq, count, pref, hsum;
    fl_ent_old_t e[FL_MAXE];
} fl_hdr_old_t;
static int fl_hdr_at(uint32_t at, fl_hdr_t *h)
{
    fl_read(h, at, sizeof *h);
    if (sv_flash && memcmp(h->magic, "BL64FL01", 8) == 0) {
        fl_hdr_old_t o;
        memcpy(&o, h, sizeof o);
        const uint32_t hs = o.hsum;
        o.hsum = 0;
        if (o.count > FL_MAXE || hs != mpk_fnv((const uint8_t *)&o, sizeof o, 2166136261u))
            return 0;
        memset(h, 0, sizeof *h);
        memcpy(h->magic, "BL64SR03", 8);
        h->seq = o.seq;
        h->count = o.count;
        h->pref = o.pref;
        h->banksz = 65536u;
        for (uint32_t i = 0; i < o.count; i++) {
            memcpy(h->e[i].name, o.e[i].name, 24);
            h->e[i].off = o.e[i].off;
            h->e[i].len = o.e[i].len;
            h->e[i].hash = o.e[i].hash;
            h->e[i].zhash = 0; /* 0 = sin comprobacion de bytes (partida vieja) */
        }
        h->hsum = fl_hsum(h);
    }
    if (memcmp(h->magic, "BL64SR03", 8) != 0 || h->count > FL_MAXE || h->hsum != fl_hsum(h))
        return 0;
    if (h->banksz < 16384u || (h->banksz % FL_SECT) != 0 || 2u * h->banksz > (uint32_t)sr_nseg * SR_SEGSZ)
        return 0;
    if (at != 0 && at != h->banksz)
        return 0;
    for (uint32_t i = 0; i < h->count; i++)
        if (h->e[i].off < FL_HDRSZ || h->e[i].off + h->e[i].len > h->banksz || h->e[i].name[23] != 0)
            return 0;
    return 1;
}
static int fl_read_hdr(int bank, fl_hdr_t *h)
{
    return fl_hdr_at((uint32_t)bank * FL_BANK, h) && h->banksz == FL_BANK;
}
static int fl_find(const char *note)
{
    for (uint32_t i = 0; i < fl_cur.count; i++)
        if (strcmp(fl_cur.e[i].name, note) == 0)
            return (int)i;
    return -1;
}
/* SR1: escribe 4 KiB (off alineado a 4 KiB, buf alineado a 16) en la SRAM y lo comprueba leyendolo */
/* SD2 (2026-12-13): borrar y programar la FlashRAM con ordenes propias. MEDIDO en ares v148: dentro de
   flashram_erase_sector_at_page de libdragon el juego se quedaba para siempre (ni siquiera saltaba su tiempo
   limite). SUPUESTO: las esperas de libdragon duermen hasta un aviso del bus (PI) que ares no da. Aqui se espera
   mirando el registro de estado del PI, con tiempo limite, y el estado de la FlashRAM se lee directamente
   (como hace la libreria de Nintendo: orden de estado + lectura). */
#define FLC_ADDR 0xA8010000u  /* orden (0x08010000 sin cache) */
#define FLD_ADDR 0xA8000000u  /* datos / estado (0x08000000 sin cache) */
static int fl_pi_idle(void)
{
    const uint64_t t0 = get_ticks_ms();
    while (*(volatile uint32_t *)0xA4600010u & 3u) /* PI_STATUS: DMA u E/S ocupados */
        if (get_ticks_ms() - t0 > 100)
            return 0;
    return 1;
}
static void fl_cmd(uint32_t c)
{
    disable_interrupts();
    fl_pi_idle();
    *(volatile uint32_t *)FLC_ADDR = c;
    fl_pi_idle();
    enable_interrupts();
}
static uint8_t fl_status(void)
{
    fl_cmd(0xD2000000u); /* modo estado (dos veces, como libdragon para MX29L1100) */
    fl_cmd(0xD2000000u);
    disable_interrupts();
    fl_pi_idle();
    const uint32_t v = *(volatile uint32_t *)FLD_ADDR;
    fl_pi_idle();
    enable_interrupts();
    return (uint8_t)v;
}
static void fl_clear_status(void)
{
    fl_cmd(0xD2000000u);
    fl_cmd(0xD2000000u);
    disable_interrupts();
    fl_pi_idle();
    *(volatile uint32_t *)FLD_ADDR = 0;
    fl_pi_idle();
    enable_interrupts();
}
/* espera a que se apague busy; devuelve 1 si queda encendido ok.
   SD4: MEDIDO en la ED64 Plus (MX29L1100): mandar la orden de estado una y otra vez MIENTRAS borra dejaba despues
   datos de la ROM estropeados ("descompresion MAL" al cargar un piso). Como libdragon: mientras esta ocupada solo se
   LEE el estado (tras borrar/programar la FlashRAM queda sola en modo estado); la orden de estado solo al final,
   si no se ve el bit de "bien". */
static uint8_t fl_status_raw(void)
{
    disable_interrupts();
    fl_pi_idle();
    const uint32_t v = *(volatile uint32_t *)FLD_ADDR;
    fl_pi_idle();
    enable_interrupts();
    return (uint8_t)v;
}
static int fl_wait(uint8_t busy, uint8_t ok, uint32_t ms, uint8_t *last)
{
    const uint64_t t0 = get_ticks_ms();
    uint8_t s = 0;
    for (;;) {
        s = fl_status_raw();
        if (!(s & busy))
            break;
        if (get_ticks_ms() - t0 > ms)
            break;
        wait_ticks(TICKS_FROM_US(500));
    }
    if (!(s & busy) && (s & ok) != ok)
        s = fl_status(); /* ya termino: se pide el estado con la orden para confirmar */
    if (last)
        *last = s;
    return !(s & busy) && (s & ok) == ok;
}
static int fl_write_sector_flash(uint32_t off, const uint8_t *buf)
{
    static uint8_t pgbuf[128] __attribute__((aligned(16)));
    const unsigned page0 = (unsigned)(off / fl_page);
    uint8_t st = 0;
    const uint64_t te = get_ticks_ms();
    fl_lock();
    fl_cmd(0x4B000000u | page0); /* elegir el sector por la pagina */
    fl_cmd(0x78000000u);         /* borrar */
    const int ok = fl_wait(0x02, 0x08, 3000, &st);
    fl_clear_status();
    fl_unlock();
    n64_log("cartucho: FlashRAM borrar sector en %u: %s (estado %02x) en %u ms", (unsigned)off, ok ? "bien" : "MAL",
        st, (unsigned)(get_ticks_ms() - te));
    n64_audio_pump();
    if (!ok)
        return 0;
    const unsigned np = (unsigned)(16384u / fl_page);
    for (unsigned p = 0; p < np; p++) {
        const uint8_t *pg = buf + p * fl_page;
        int blank = 1;
        for (size_t k = 0; k < fl_page && blank; k++)
            blank = pg[k] == 0xFF;
        if (blank)
            continue;
        memcpy(pgbuf, pg, 128);
        fl_lock();
        fl_cmd(0xB4000000u); /* cargar la pagina en el bufer de la FlashRAM */
        data_cache_hit_writeback(pgbuf, 128);
        dma_write_raw_async(pgbuf, 0x08000000u, 128); /* el DMA si avisa al terminar */
        dma_wait();
        fl_cmd(0xA5000000u | (page0 + p)); /* programar */
        const int pok = fl_wait(0x01, 0x04, 1000, &st);
        fl_clear_status();
        fl_unlock();
        if (!pok) {
            n64_log("cartucho: FlashRAM programar pagina %u MAL (estado %02x)", page0 + p, st);
            return 0;
        }
        if ((p & 15) == 15)
            n64_audio_pump();
    }
    fl_cmd(0xF0000000u); /* volver a modo lectura */
    return 1;
}
static int fl_write_sector(uint32_t off, const uint8_t *buf)
{
    if (sv_flash)
        return fl_write_sector_flash(off, buf);
    const uint32_t seg = off / SR_SEGSZ, so = off % SR_SEGSZ;
    if ((int)seg >= sr_nseg || so + FL_SECT > SR_SEGSZ)
        return 0;
    /* SR7: de 128 en 128 bytes con una pausa corta entre trozos (MEDIDO en la ED64 Plus "sram 128": se pierden
       trozos de unos 128 bytes de escrituras que en la sesion se leian bien; SUPUESTO: la EverDrive no aguanta
       escrituras largas seguidas en la SRAM) */
    fl_lock();
    data_cache_hit_writeback(buf, FL_SECT);
    for (uint32_t k = 0; k < FL_SECT; k += 128) {
        dma_write_raw_async(buf + k, sr_seg[seg] + so + k, 128);
        dma_wait();
        (void)io_read(0x10000000u);
        wait_ticks(TICKS_FROM_US(20));
    }
    fl_unlock();
    n64_audio_pump();
    /* comprobar (de 1 KiB en 1 KiB, con el bufer de fl_read) */
    static uint8_t chk[1024] __attribute__((aligned(16)));
    for (uint32_t k = 0; k < FL_SECT; k += sizeof chk) {
        fl_read(chk, off + k, sizeof chk);
        if (memcmp(chk, buf + k, sizeof chk) != 0) {
            n64_log("cartucho: la SRAM no guarda bien en %u", (unsigned)(off + k));
            return 0;
        }
    }
    return 1;
}
/* escribe una imagen nueva en el otro banco; 0 = bien, <0 = error (-2 = no cabe) */
static int fl_write_image(const fl_item_t *it, int n, uint32_t pref)
{
    if (n > FL_MAXE)
        return -2;
    const int tb = fl_bank == 0 ? 1 : 0;
    const uint32_t base = (uint32_t)tb * FL_BANK;
    fl_hdr_t h;
    memset(&h, 0, sizeof h);
    memcpy(h.magic, "BL64SR03", 8);
    h.seq = fl_cur.seq + 1;
    h.count = (uint32_t)n;
    h.pref = pref;
    h.banksz = fl_banksz;
    uint32_t off = FL_HDRSZ;
    for (int i = 0; i < n; i++) {
        snprintf(h.e[i].name, sizeof h.e[i].name, "%s", it[i].name);
        h.e[i].off = off;
        h.e[i].len = it[i].len;
        h.e[i].hash = it[i].hash;
        h.e[i].zhash = it[i].ram ? mpk_fnv(it[i].ram, it[i].len, 2166136261u) : fl_zhash_sram(it[i].src, it[i].len);
        off += (it[i].len + 15u) & ~15u;
    }
    if (off > FL_BANK) {
        n64_log("cartucho: las partidas no caben (%u de %u bytes)", (unsigned)off, (unsigned)FL_BANK);
        fl_full = 1;
        return -2;
    }
    h.hsum = fl_hsum(&h);
    n64_log("cartucho: escribir imagen de %d notas (%u bytes) en el banco %d...", n, (unsigned)off, tb);
    uint8_t *sb = (uint8_t *)memalign(16, FL_SECT);
    if (!sb)
        return -3;
    const uint64_t t0 = get_ticks_ms();
    const int nsec = (int)((off + FL_SECT - 1) / FL_SECT);
    for (int k = nsec - 1; k >= 0; k--) { /* la cabecera (sector 0) la ultima */
        memset(sb, 0xFF, FL_SECT);
        const uint32_t s0 = (uint32_t)k * FL_SECT, s1 = s0 + FL_SECT;
        if (k == 0)
            memcpy(sb, &h, sizeof h);
        for (int i = 0; i < n; i++) {
            const uint32_t e0 = h.e[i].off, e1 = e0 + h.e[i].len;
            const uint32_t a = e0 > s0 ? e0 : s0, b = e1 < s1 ? e1 : s1;
            if (a >= b)
                continue;
            if (it[i].ram)
                memcpy(sb + (a - s0), it[i].ram + (a - e0), b - a);
            else
                fl_read(sb + (a - s0), it[i].src + (a - e0), b - a);
        }
        int wok = 0;
        for (int tr = 0; tr < 3 && !wok; tr++) /* SR5: hasta 3 intentos */
            wok = fl_write_sector(base + s0, sb);
        if (!wok) {
            free(sb);
            n64_log("cartucho: ERROR al escribir el sector %d del banco %d", k, tb);
            return -1;
        }
    }
    free(sb);
    /* comprobar la cabecera escrita */
    fl_hdr_t chk;
    if (!fl_read_hdr(tb, &chk) || chk.seq != h.seq) {
        n64_log("cartucho: ERROR, la cabecera escrita no se lee bien");
        return -1;
    }
    /* SR5: y todas las notas, leyendolas otra vez de la SRAM */
    for (int i = 0; i < n; i++)
        if (fl_zhash_sram(base + h.e[i].off, h.e[i].len) != h.e[i].zhash) {
            n64_log("cartucho: ERROR, %s no se lee igual despues de escribirla", h.e[i].name);
            return -1;
        }
    fl_cur = h;
    fl_bank = tb;
    fl_full = 0;
    n64_log("cartucho: %d notas, %u bytes en el banco %d (serie %u) en %u ms", n, (unsigned)off, tb, (unsigned)h.seq,
        (unsigned)(get_ticks_ms() - t0));
    return 0;
}
/* imagen igual a la actual salvo la preferencia */
static int fl_rewrite_pref(uint32_t pref)
{
    fl_item_t it[FL_MAXE];
    const int n = (int)fl_cur.count;
    for (int i = 0; i < n; i++) {
        memset(&it[i], 0, sizeof it[i]);
        snprintf(it[i].name, sizeof it[i].name, "%s", fl_cur.e[i].name);
        it[i].src = (uint32_t)fl_bank * FL_BANK + fl_cur.e[i].off;
        it[i].len = fl_cur.e[i].len;
        it[i].hash = fl_cur.e[i].hash;
        it[i].loaded = fl_loaded[i];
    }
    uint8_t keep[FL_MAXE];
    uint32_t keeph[FL_MAXE];
    memcpy(keep, fl_loaded, sizeof keep);
    memcpy(keeph, fl_rhash, sizeof keeph);
    const int r = fl_write_image(it, n, pref);
    if (r == 0) {
        memcpy(fl_loaded, keep, sizeof keep);
        memcpy(fl_rhash, keeph, sizeof keeph);
    }
    return r;
}

/* SR1/SR3: medir la SRAM. Para cada posicion posible (cada 32 KiB hasta 512 KiB, y 512 KiB para la de 96 KiB) se
   escriben 16 bytes de marca distinta: vale si se leen igual y no cambio la marca de un trozo ya aceptado (si cambia,
   es el mismo chip repetido). Al final se deja todo como estaba.
   SR3: por DMA y con una lectura de la ROM entre escribir y leer (MEDIDO en la ED64 Plus con io_read/io_write: a
   veces salian 96 KiB y a veces 128 KiB; el bus del PI devuelve lo ultimo que paso por el si no hay nada que lea). */
static uint8_t sr_tmp[16] __attribute__((aligned(16)));
static void sr_rd16(uint32_t addr, uint8_t *out)
{
    (void)io_read(0x10000000u); /* limpia lo que quedara en el bus */
    data_cache_hit_writeback_invalidate(sr_tmp, 16);
    dma_read_raw_async(sr_tmp, addr, 16);
    dma_wait();
    memcpy(out, sr_tmp, 16);
}
static void sr_wr16(uint32_t addr, const uint8_t *in)
{
    memcpy(sr_tmp, in, 16);
    data_cache_hit_writeback(sr_tmp, 16);
    dma_write_raw_async(sr_tmp, addr, 16);
    dma_wait();
    (void)io_read(0x10000000u);
}
static int sr_detect_once(uint32_t *seg, char *lst, size_t lstsz)
{
    static const uint32_t cand[] = { 0x00000, 0x08000, 0x10000, 0x18000, 0x20000, 0x28000, 0x30000, 0x38000, 0x40000,
        0x48000, 0x50000, 0x58000, 0x60000, 0x68000, 0x70000, 0x78000, 0x80000 };
    uint8_t old[SR_MAXSEG][16], spat[SR_MAXSEG][16];
    size_t lp = 0;
    int n = 0;
    lst[0] = 0;
    for (unsigned c = 0; c < sizeof cand / sizeof cand[0] && n < SR_MAXSEG; c++) {
        /* SR6: la marca va en los ultimos 16 bytes del trozo (lejos de las cabeceras de las partidas) */
        const uint32_t addr = SRAM_ADDRESS + cand[c] + SR_SEGSZ - 16;
        uint8_t o[16], pat[16], r[16];
        for (int k = 0; k < 16; k++)
            pat[k] = (uint8_t)(0xB6 ^ (k * 37) ^ (c * 11) ^ (k == 0 ? 0x55 : 0));
        sr_rd16(addr, o);
        sr_wr16(addr, pat);
        sr_rd16(addr, r);
        if (memcmp(r, pat, 16) != 0) {
            sr_wr16(addr, o);
            continue; /* no hay memoria aqui */
        }
        int alias = 0;
        for (int s = 0; s < n && !alias; s++) {
            sr_rd16(seg[s], r);
            alias = memcmp(r, spat[s], 16) != 0; /* su marca cambio: es el mismo chip repetido */
        }
        if (alias) {
            sr_wr16(addr, o); /* devuelve la marca del trozo del que es copia */
            continue;
        }
        memcpy(old[n], o, 16);
        memcpy(spat[n], pat, 16);
        seg[n++] = addr;
        lp += (size_t)snprintf(lst + lp, lstsz - lp, "%s%uK", lp ? "," : "", (unsigned)(cand[c] / 1024));
        if (lp >= lstsz)
            lp = lstsz - 1;
    }
    for (int s = n - 1; s >= 0; s--)
        sr_wr16(seg[s], old[s]);
    return n;
}
/* SR6: MEDIDO en la ED64 Plus con "force sram 128": la medida sale distinta entre pasadas y entre arranques (128, 96,
   64 KiB). Ahora: 5 pasadas, vale cada posicion que salga bien al menos 3 veces, y la SRAM se toma seguida desde 0
   (trozo i en 0x08000000 + i*32 KiB). Ademas, si hay una partida guardada, su tamano de banco manda (ver fl_boot). */
static int sr_detected; /* trozos medidos (antes de mirar las partidas) */
static void sr_detect(void)
{
    uint32_t s[SR_MAXSEG];
    char l[200];
    int tally[SR_MAXSEG] = { 0 };
    char per[64];
    size_t pp = 0;
    per[0] = 0;
    fl_lock();
    for (int pass = 0; pass < 5; pass++) {
        const int n = sr_detect_once(s, l, sizeof l);
        for (int i = 0; i < n; i++) {
            const uint32_t k = (s[i] - SRAM_ADDRESS) / SR_SEGSZ;
            if (k < SR_MAXSEG)
                tally[k]++;
        }
        pp += (size_t)snprintf(per + pp, sizeof per - pp, "%s%d", pass ? "/" : "", n * 32);
        if (pp >= sizeof per)
            pp = sizeof per - 1;
        wait_ms(2);
    }
    fl_unlock();
    int n = 0;
    while (n < SR_MAXSEG && tally[n] >= 3)
        n++;
    for (int i = 0; i < SR_MAXSEG; i++)
        sr_seg[i] = SRAM_ADDRESS + (uint32_t)i * SR_SEGSZ;
    sr_nseg = n;
    sr_detected = n;
    snprintf(sr_summary, sizeof sr_summary, "SRAM medida: %d KiB (5 pasadas: %s KiB)", n * 32, per);
    n64_log("cartucho: %s", sr_summary);
}
static void fl_set_sram_timings(void)
{
    disable_interrupts();
    *(volatile uint32_t *)0xA4600024 = 0x5; /* los mismos que sram_init() de libdragon */
    *(volatile uint32_t *)0xA4600028 = 0xc;
    *(volatile uint32_t *)0xA460002C = 0xd;
    *(volatile uint32_t *)0xA4600030 = 0x2;
    enable_interrupts();
}
static void fl_boot(void)
{
    sram_init(); /* tiempos del PI para la SRAM */
    /* FL1: primero se pregunta por FlashRAM. La pregunta escribe una palabra en 0x08010000: si el cartucho tiene
       SRAM, esa palabra es de la SRAM (en una de 32 KiB, la cabecera del banco A): se guarda antes y se devuelve. */
    uint8_t keep[16];
    fl_lock();
    sr_rd16(SRAM_ADDRESS + 0x10000u, keep);
    fl_unlock();
    flashram_info_t info;
    memset(&info, 0, sizeof info);
    const bool fok = flashram_init(NULL, &info);
    if (fok && info.total_size >= 2u * 65536u && info.sector_size == 16384u) {
        sv_flash = 1;
        fl_page = info.page_size ? info.page_size : 128;
        sr_nseg = 4;
        sr_detected = 4;
        snprintf(sr_summary, sizeof sr_summary, "FlashRAM %s (%u KiB)", info.name, (unsigned)(info.total_size / 1024));
        n64_log("cartucho: %s", sr_summary);
    } else {
        sv_flash = 0;
        fl_set_sram_timings();
        fl_lock();
        sr_wr16(SRAM_ADDRESS + 0x10000u, keep);
        fl_unlock();
        n64_log("cartucho: sin FlashRAM (%d, %u bytes); se mira la SRAM", fok ? 1 : 0, (unsigned)info.total_size);
        sr_detect();
    }
    /* SR6: se buscan partidas en todas las posiciones aunque la medida haya dado poco (se miran 512 KiB) */
    if (!sv_flash)
        sr_nseg = SR_MAXSEG;
    static const uint32_t bpos_sram[] = { 0, 16384, 32768, 49152, 65536, 98304, 131072, 196608, 262144 };
    static const uint32_t bpos_flash[] = { 0, 65536 };
    const uint32_t *bpos = sv_flash ? bpos_flash : bpos_sram;
    const unsigned nbpos = sv_flash ? 2u : (unsigned)(sizeof bpos_sram / sizeof bpos_sram[0]);
    fl_hdr_t h;
    int found = 0;
    uint32_t found_at = 0;
    for (unsigned k = 0; k < nbpos; k++) {
        if (!fl_hdr_at(bpos[k], &h))
            continue;
        /* SR5: todas las notas deben tener sus bytes bien; si no, esta imagen no vale (se usa la otra) */
        int okn = 1;
        for (uint32_t i = 0; i < h.count && okn; i++)
            if (h.e[i].zhash && fl_zhash_sram(bpos[k] + h.e[i].off, h.e[i].len) != h.e[i].zhash) {
                okn = 0;
                n64_log("cartucho: imagen en %u KiB (serie %u): %s ESTROPEADA", (unsigned)(bpos[k] / 1024), (unsigned)h.seq,
                    h.e[i].name);
            }
        n64_log("cartucho: imagen en %u KiB: serie %u, %u notas, %s", (unsigned)(bpos[k] / 1024), (unsigned)h.seq,
            (unsigned)h.count, okn ? "bien" : "NO vale");
        if (okn && (!found || h.seq > fl_cur.seq)) {
            fl_cur = h;
            found = 1;
            found_at = bpos[k];
        }
    }
    if (found) {
        fl_banksz = fl_cur.banksz;
        fl_bank = found_at ? 1 : 0;
        const int need = (int)(2u * fl_banksz / SR_SEGSZ);
        sr_nseg = sr_detected > need ? sr_detected : need;
    } else {
        sr_nseg = sr_detected;
    }
    if (sr_nseg < 1) {
        snprintf(sr_summary, sizeof sr_summary, "sin SRAM (se guarda en el Controller Pak)");
        n64_log("cartucho: sin SRAM");
        mpk_store = 0;
        return;
    }
    mpk_flash = 1;
    if (!found) {
        fl_banksz = (uint32_t)sr_nseg * SR_SEGSZ / 2;
        fl_banksz -= fl_banksz % FL_SECT;
        memset(&fl_cur, 0, sizeof fl_cur);
        memcpy(fl_cur.magic, "BL64SR03", 8);
        fl_cur.pref = 1;
        fl_bank = -1;
    }
    {
        const size_t l = strlen(sr_summary);
        snprintf(sr_summary + l, sizeof sr_summary - l, "; %s", found ? "partida encontrada" : "SIN partida en la SRAM");
        if (found) {
            const size_t l2 = strlen(sr_summary);
            snprintf(sr_summary + l2, sizeof sr_summary - l2, " (banco %d, serie %u, %u notas, bancos de %u KiB)", fl_bank,
                (unsigned)fl_cur.seq, (unsigned)fl_cur.count, (unsigned)(fl_banksz / 1024));
        }
    }
    if (fl_bank < 0 && mpk_cpak) {
        /* cartucho nuevo y Controller Pak con partidas de Belial 64: se empieza en el Controller Pak (asi se ven los
           heroes que ya tenia; desde el menu se cambia y se copian) */
        dir_t d;
        int k = dir_findfirst("cpak:/", &d);
        while (k == 0) {
            if (strncmp(d.d_name, "BL64.", 5) == 0) {
                fl_cur.pref = 0;
                break;
            }
            k = dir_findnext("cpak:/", &d);
        }
    }
    mpk_store = (fl_cur.pref == 0 && mpk_cpak) ? 0 : 1;
    n64_log("cartucho: %s %u KiB (bancos de %u KiB), banco %d, %u notas, serie %u; se guarda en %s",
        sv_flash ? "FlashRAM" : "SRAM", (unsigned)(sr_nseg * 32), (unsigned)(fl_banksz / 1024), fl_bank, (unsigned)fl_cur.count, (unsigned)fl_cur.seq,
        mpk_store ? "el cartucho" : "el Controller Pak");
}

/* al arrancar: las carpetas existen (para la lista de heroes) pero sus archivos se leen al usarlas */
static void fl_load_notes(void)
{
    memset(fl_loaded, 0, sizeof fl_loaded);
    for (uint32_t i = 0; i < fl_cur.count; i++) {
        char dir[MPK_PATH];
        if (!mpk_note_dir(fl_cur.e[i].name, dir, sizeof dir))
            continue;
        if (!mpk_is_dir(dir))
            mpk_new(dir, 1);
        n64_log("cartucho: nota %s (%u bytes) -> %s (se lee al usarla)", fl_cur.e[i].name, (unsigned)fl_cur.e[i].len, dir);
    }
    mpk_dirty = 0;
}
static void fl_drop_files(const char *dir)
{
    const size_t l = strlen(dir);
    for (int i = 0; i < MPK_MAXN; i++) {
        mpk_node_t *n = &mpk_n[i];
        if (n->used && !n->isdir && strncmp(n->path, dir, l) == 0 && n->path[l] == '/') {
            free(n->data);
            memset(n, 0, sizeof *n);
        }
    }
}
/* hash del paquete de una carpeta (0 si esta vacia) */
static uint32_t fl_dir_hash(const char *dir)
{
    uint32_t plen = 0;
    uint8_t *pk = mpk_pack(dir, &plen);
    if (!pk)
        return 0;
    const uint32_t h = mpk_fnv(pk, plen, 2166136261u);
    free(pk);
    return h;
}
static void fl_evict(int keep)
{
    for (;;) {
        int nl = 0, best = -1;
        for (uint32_t i = 0; i < fl_cur.count; i++)
            if (fl_loaded[i]) {
                nl++;
                if ((int)i != keep && fl_loaded[i] == 1 && (best < 0 || fl_tick[i] < fl_tick[best]))
                    best = (int)i;
            }
        if (nl <= FL_KEEP || best < 0 || mpk_open_count > 0)
            return;
        char dir[MPK_PATH];
        if (!mpk_note_dir(fl_cur.e[best].name, dir, sizeof dir) || fl_dir_hash(dir) != fl_rhash[best]) {
            fl_tick[best] = ++fl_clock; /* con cambios: no se suelta (se mira la siguiente) */
            fl_loaded[best] = 2;        /* 2 = cargada y fijada hasta el proximo guardado */
            continue;
        }
        fl_drop_files(dir);
        fl_loaded[best] = 0;
        n64_log("cartucho: %s soltada de la RAM (libre %d KiB)", fl_cur.e[best].name, n64_heap_free_kib());
    }
}
/* la ruta p (sin "/" al principio) esta dentro de una carpeta de la FlashRAM: cargarla si hace falta */
static void mpk_ensure(const char *p)
{
    if (mpk_store != 1 || fl_bank < 0)
        return;
    char dir[MPK_PATH], note[24];
    snprintf(dir, sizeof dir, "%s", p);
    char *s = strchr(dir, '/');
    if (s)
        *s = 0;
    if (!mpk_note_name(dir, note, sizeof note))
        return;
    const int i = fl_find(note);
    if (i < 0)
        return;
    fl_tick[i] = ++fl_clock;
    if (fl_loaded[i])
        return;
    const fl_ent_t *e = &fl_cur.e[i];
    uint8_t *b = (uint8_t *)memalign(16, e->len + 16);
    if (!b) {
        n64_log("cartucho: sin memoria para leer %s (%u bytes)", e->name, (unsigned)e->len);
        return;
    }
    fl_read(b, (uint32_t)fl_bank * FL_BANK + e->off, e->len);
    uint32_t plen = e->len;
    uint8_t *pk = b;
    if (e->len >= 4 && memcmp(b, "B64Z", 4) == 0) {
        pk = mpkz_note_decode(b, e->len, &plen);
        free(b);
        b = NULL;
    }
    if (pk && mpk_fnv(pk, plen, 2166136261u) == e->hash) {
        const int nf = mpk_unpack(dir, pk, plen);
        fl_loaded[i] = 1;
        fl_rhash[i] = fl_dir_hash(dir);
        n64_log("cartucho: %s leida -> %s (%d archivos, libre %d KiB)", e->name, dir, nf, n64_heap_free_kib());
    } else {
        /* SR2: antes la nota estropeada se quedaba "sin cargar" para siempre y al guardar se copiaba otra vez la
           version estropeada. Ahora cuenta como cargada y vacia: lo nuevo que escriba el juego se guarda. */
        char txt[33];
        n64_log("cartucho: %s ESTROPEADA, no se carga (%u bytes en %u, banco %d)", e->name, (unsigned)e->len,
            (unsigned)e->off, fl_bank);
        {
            uint8_t raw[32];
            const uint32_t m = e->len < 32 ? e->len : 32;
            fl_read(raw, (uint32_t)fl_bank * FL_BANK + e->off, m);
            for (uint32_t q = 0; q < m; q++)
                txt[q] = (raw[q] >= 32 && raw[q] < 127) ? (char)raw[q] : '.';
            txt[m] = 0;
            n64_log("cartucho:   empieza con %02x %02x %02x %02x %02x %02x %02x %02x \"%s\"", raw[0], raw[1], raw[2],
                raw[3], raw[4], raw[5], raw[6], raw[7], txt);
        }
        fl_loaded[i] = 1;
        fl_rhash[i] = 0;
    }
    free(pk);
    fl_evict(i);
}
/* escribe la imagen nueva si alguna carpeta cambio */
static void fl_sync(void)
{
    fl_item_t it[FL_MAXE];
    uint8_t *own[FL_MAXE];
    int n = 0, nown = 0, changed = 0;
    char seen[MPK_MAXN][24];
    int nseen = 0;
    for (int k = 0; k < MPK_MAXN && n < FL_MAXE; k++) {
        if (!mpk_n[k].used)
            continue;
        char dir[MPK_PATH], note[24];
        snprintf(dir, sizeof dir, "%s", mpk_n[k].path);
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
        const int idx = fl_find(note);
        fl_item_t *t = &it[n];
        memset(t, 0, sizeof *t);
        snprintf(t->name, sizeof t->name, "%s", note);
        if (idx >= 0 && !fl_loaded[idx]) {
            t->src = (uint32_t)fl_bank * FL_BANK + fl_cur.e[idx].off;
            t->len = fl_cur.e[idx].len;
            t->hash = fl_cur.e[idx].hash;
            n++;
            continue;
        }
        uint32_t plen = 0;
        uint8_t *pk = mpk_pack(dir, &plen);
        if (!pk) {
            if (idx >= 0)
                changed = 1; /* heroe borrado */
            continue;
        }
        const uint32_t h = mpk_fnv(pk, plen, 2166136261u);
        t->loaded = 1;
        t->rhash = h;
        if (idx >= 0 && h == fl_rhash[idx]) {
            free(pk);
            t->src = (uint32_t)fl_bank * FL_BANK + fl_cur.e[idx].off;
            t->len = fl_cur.e[idx].len;
            t->hash = fl_cur.e[idx].hash;
            n++;
            continue;
        }
        uint32_t zlen = 0;
        int ncod = 0;
        uint8_t *z = mpkz_note_encode(pk, plen, &zlen, &ncod);
        if (z) {
            free(pk);
            t->ram = z;
            t->len = zlen;
        } else {
            t->ram = pk;
            t->len = plen;
        }
        own[nown++] = (uint8_t *)t->ram;
        t->hash = h;
        n64_log("cartucho: %s cambio: paquete %u bytes -> %u", note, (unsigned)plen, (unsigned)t->len);
        changed = 1;
        n++;
    }
    for (uint32_t i = 0; i < fl_cur.count; i++) { /* notas que ya no estan en la RAM */
        int alive = 0;
        for (int j = 0; j < nseen; j++)
            alive |= strcmp(seen[j], fl_cur.e[i].name) == 0;
        if (!alive)
            changed = 1;
    }
    if (changed) {
        const int r = fl_write_image(it, n, fl_cur.pref);
        if (r == 0) {
            memset(fl_loaded, 0, sizeof fl_loaded);
            for (int i = 0; i < n; i++) {
                fl_loaded[i] = it[i].loaded;
                fl_rhash[i] = it[i].rhash;
            }
        }
    }
    for (int i = 0; i < nown; i++)
        free(own[i]);
    /* las fijadas (2) ya estan guardadas: se pueden soltar otra vez */
    for (uint32_t i = 0; i < fl_cur.count; i++)
        if (fl_loaded[i] == 2)
            fl_loaded[i] = 1;
}
