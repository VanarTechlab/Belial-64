/* splash_n64.inc - Belial 64 Lite MJ21 (Vanar): pantalla de arranque.
 * Imagen de Vanar (infierno + logo Belial 64, 320x240 RGBA 5551) y fotos del Expansion Pak y del Controller Pak,
 * guardadas en la ROM como belial.spl (detras del codigo, lo encuentra la tabla de la ROM: rompak). Se copian por
 * DMA directo a la pantalla: no gastan RAM. Si falta la imagen, un fondo negro.
 * belial.spl: "BSPL" u16 ancho/alto expansion, u16 ancho/alto cpak, fondo 320*240*2, expansion, cpak (big endian,
 * bit de alfa = 1 visible). */
uint32_t rompak_search_ext(const char *ext, size_t *size);
static inline void spl_px(surface_t *s, int x, int y, uint16_t c)
{
    if (x < 0 || y < 0 || x >= (int)s->width || y >= (int)s->height)
        return;
    ((uint16_t *)((uint8_t *)s->buffer + y * s->stride))[x] = c;
}
/* cruz roja encima del dibujo si falta */
static void spl_cross(surface_t *s, int x, int y, int w, int h)
{
    const uint16_t c = (uint16_t)((29 << 11) | (3 << 6) | (2 << 1) | 1);
    for (int i = 0; i < w; i++) {
        const int yy = y + i * h / w;
        for (int t = -2; t <= 2; t++) {
            spl_px(s, x + i, yy + t, c);
            spl_px(s, x + w - 1 - i, yy + t, c);
        }
    }
}
static void spl_text(surface_t *s, int x, int y, const char *txt, uint32_t col)
{
    graphics_set_color(graphics_make_color(0, 0, 0, 255), 0);
    graphics_draw_text(s, x + 1, y + 1, txt);
    graphics_set_color(col, 0);
    graphics_draw_text(s, x, y, txt);
}
static int spl_center(const char *t) { return (320 - (int)strlen(t) * 8) / 2; }
static int spl_cx(int cx, const char *t) { return cx - (int)strlen(t) * 4; }
/* lee de la ROM a un bufer alineado */
static void spl_rom(void *dst, uint32_t addr, uint32_t n)
{
    data_cache_hit_writeback_invalidate(dst, (n + 15) & ~15u);
    dma_read(dst, addr, n);
}
/* dibuja un recorte con alfa de 1 bit */
static void spl_sprite(surface_t *s, uint32_t addr, int w, int h, int x0, int y0)
{
    uint16_t *b = (uint16_t *)memalign(16, (size_t)(w * h * 2 + 16));
    if (!b)
        return;
    spl_rom(b, addr, (uint32_t)(w * h * 2));
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint16_t c = b[y * w + x];
            if (c & 1)
                spl_px(s, x0 + x, y0 + y, c);
        }
    free(b);
}
/* CI3: busca la foto del Rumble Pak al final de belial.spl ("RMBL" u16 ancho u16 alto + imagen); 0 si no esta */
static uint32_t spl_rumble(uint32_t spl, size_t splsz, int ew, int eh, int cw, int ch, int *rw, int *rh)
{
    *rw = *rh = 0;
    const uint32_t at = spl + 12 + 320u * 240u * 2u + (uint32_t)(ew * eh * 2) + (uint32_t)(cw * ch * 2);
    if (splsz < at - spl + 8)
        return 0;
    uint8_t rb[16] __attribute__((aligned(16)));
    spl_rom(rb, at, 16);
    if (memcmp(rb, "RMBL", 4) != 0)
        return 0;
    const int w = (rb[4] << 8) | rb[5], h = (rb[6] << 8) | rb[7];
    if (splsz < at - spl + 8 + (uint32_t)(w * h * 2))
        return 0;
    *rw = w;
    *rh = h;
    return at + 8;
}
/* una foto con su nombre en dos lineas y "OK" / "No detectado" debajo (cx = centro) */
static void spl_item(surface_t *d, uint32_t addr, int w, int h, int cx, int iy, const char *n1, const char *n2, int ok)
{
    const uint32_t gold = graphics_make_color(232, 200, 120, 255), white = graphics_make_color(235, 235, 235, 255);
    const uint32_t red = graphics_make_color(255, 90, 70, 255);
    if (addr && w) {
        spl_sprite(d, addr, w, h, cx - w / 2, iy);
        if (!ok)
            spl_cross(d, cx - w / 2 - 4, iy - 4, w + 8, h + 8);
    }
    spl_text(d, spl_cx(cx, n1), 184, n1, white);
    spl_text(d, spl_cx(cx, n2), 193, n2, white);
    if (ok)
        spl_text(d, spl_cx(cx, "OK"), 204, "OK", gold);
    else {
        spl_text(d, spl_cx(cx, "No detectado"), 204, "No detectado", red);
        spl_text(d, spl_cx(cx, "Not detected"), 213, "Not detected", red);
    }
}
/* expansion: 1 si esta; cpak: 1 si hay Controller Pak; flash: 1 si el cartucho guarda; rumble: 1 si hay Rumble Pak
   (CI3: tres fotos, Expansion Pak, Controller Pak y Rumble Pak; los dos ultimos van en la misma ranura del mando 1) */
static void boot_splash(int expansion, int cpak, int flash, int rumble)
{
    surface_t *d = display_get();
    size_t splsz = 0;
    const uint32_t spl = rompak_search_ext(".spl", &splsz);
    int ew = 0, eh = 0, cw = 0, ch = 0, rw = 0, rh = 0;
    uint32_t eaddr = 0, caddr = 0, raddr = 0;
    if (spl && splsz > 12 + 320 * 240 * 2) {
        uint8_t hdr[16] __attribute__((aligned(16)));
        spl_rom(hdr, spl, 16);
        ew = (hdr[4] << 8) | hdr[5];
        eh = (hdr[6] << 8) | hdr[7];
        cw = (hdr[8] << 8) | hdr[9];
        ch = (hdr[10] << 8) | hdr[11];
        /* fondo: fila a fila directo a la pantalla (la superficie puede tener otro paso que 640 bytes) */
        for (int y = 0; y < 240 && y < (int)d->height; y++)
            spl_rom((uint8_t *)d->buffer + y * d->stride, spl + 12 + (uint32_t)y * 640u, 640);
        eaddr = spl + 12 + 320u * 240u * 2u;
        caddr = eaddr + (uint32_t)(ew * eh * 2);
        raddr = spl_rumble(spl, splsz, ew, eh, cw, ch, &rw, &rh);
    } else {
        graphics_fill_screen(d, graphics_make_color(0, 0, 0, 255));
    }
    const uint32_t gold = graphics_make_color(232, 200, 120, 255), white = graphics_make_color(235, 235, 235, 255);
    const uint32_t red = graphics_make_color(255, 90, 70, 255);
    if (!spl)
        spl_text(d, spl_center("BELIAL 64"), 40, "BELIAL 64", gold);
    const int iy = 108;
    if (!expansion) {
        /* sin Expansion Pak: solo el, en el centro, tachado */
        if (ew) {
            spl_sprite(d, eaddr, ew, eh, 160 - ew / 2, iy);
            spl_cross(d, 160 - ew / 2 - 4, iy - 4, ew + 8, eh + 8);
        }
        const char *l1 = "Este juego necesita el Expansion Pak.";
        const char *l2 = "This game requires the Expansion Pak.";
        const char *l3 = "Apaga la consola y conectalo.";
        const char *l4 = "Turn off the console and insert it.";
        spl_text(d, spl_center(l1), 192, l1, red);
        spl_text(d, spl_center(l2), 202, l2, red);
        spl_text(d, spl_center(l3), 216, l3, white);
        spl_text(d, spl_center(l4), 226, l4, white);
        display_show(d);
        return;
    }
    /* centros x = 58, 160 y 262 */
    spl_item(d, eaddr, ew, eh, 58, iy, "Expansion", "Pak", 1);
    spl_item(d, caddr, cw, ch, 160, iy, "Controller", "Pak", cpak);
    spl_item(d, raddr, rw, rh, 262, iy, "Rumble", "Pak", rumble);
    const char *l1 = flash ? "Partidas: cartucho / Saves: cartridge"
                           : cpak ? "Partidas en el Controller Pak" : "Sin guardado / No saving";
    spl_text(d, spl_center(l1), 228, l1, gold);
    display_show(d);
}
/* Clasica v1.0 (Vanar): arranque con Expansion Pak (izquierda) y Rumble Pak (derecha). El Rumble Pak va al final de
   belial.spl: "RMBL" u16 ancho, u16 alto y la imagen (si falta, solo el texto). */
static void boot_splash_rumble(int rumble)
{
    surface_t *d = display_get();
    size_t splsz = 0;
    const uint32_t spl = rompak_search_ext(".spl", &splsz);
    int ew = 0, eh = 0, rw = 0, rh = 0;
    uint32_t eaddr = 0, raddr = 0;
    if (spl && splsz > 12 + 320 * 240 * 2) {
        uint8_t hdr[16] __attribute__((aligned(16)));
        spl_rom(hdr, spl, 16);
        ew = (hdr[4] << 8) | hdr[5];
        eh = (hdr[6] << 8) | hdr[7];
        const int cw = (hdr[8] << 8) | hdr[9], ch = (hdr[10] << 8) | hdr[11];
        for (int y = 0; y < 240 && y < (int)d->height; y++)
            spl_rom((uint8_t *)d->buffer + y * d->stride, spl + 12 + (uint32_t)y * 640u, 640);
        eaddr = spl + 12 + 320u * 240u * 2u;
        const uint32_t rh_at = eaddr + (uint32_t)(ew * eh * 2) + (uint32_t)(cw * ch * 2);
        if (splsz >= rh_at - spl + 8) {
            uint8_t rb[16] __attribute__((aligned(16)));
            spl_rom(rb, rh_at & ~1u, 16); /* rh_at es par: el DMA del PI lee bien */
            if (memcmp(rb, "RMBL", 4) == 0) {
                rw = (rb[4] << 8) | rb[5];
                rh = (rb[6] << 8) | rb[7];
                raddr = rh_at + 8;
                if (splsz < raddr - spl + (uint32_t)(rw * rh * 2))
                    rw = rh = 0;
            }
        }
    } else {
        graphics_fill_screen(d, graphics_make_color(0, 0, 0, 255));
    }
    const uint32_t gold = graphics_make_color(232, 200, 120, 255), white = graphics_make_color(235, 235, 235, 255);
    const uint32_t red = graphics_make_color(255, 90, 70, 255);
    if (!spl)
        spl_text(d, spl_center("BELIAL 64"), 40, "BELIAL 64", gold);
    const int iy = 112;
    if (ew)
        spl_sprite(d, eaddr, ew, eh, 92 - ew / 2, iy);
    if (rw) {
        spl_sprite(d, raddr, rw, rh, 228 - rw / 2, iy);
        if (!rumble)
            spl_cross(d, 228 - rw / 2 - 4, iy - 4, rw + 8, rh + 8);
    }
    spl_text(d, spl_cx(92, "Expansion Pak"), 190, "Expansion Pak", white);
    spl_text(d, spl_cx(92, "OK"), 200, "OK", gold);
    spl_text(d, spl_cx(228, "Rumble Pak"), 190, "Rumble Pak", white);
    if (rumble)
        spl_text(d, spl_cx(228, "OK"), 200, "OK", gold);
    else {
        spl_text(d, spl_cx(228, "No detectado"), 200, "No detectado", red);
        spl_text(d, spl_cx(228, "Not detected"), 210, "Not detected", red);
    }
    const char *l1 = "Partidas en la SD / Saves on the SD";
    spl_text(d, spl_center(l1), 228, l1, gold);
    display_show(d);
}
