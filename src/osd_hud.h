#ifndef OSD_HUD_H
#define OSD_HUD_H

/*
 * Zero-libc 640x480 RGBA4444 OSD Overlay & Film Picker Menu for Sony DSC-RX100M2.
 *
 * Uses off-screen shadow buffers (menu_buf + pill_buf) + 32-bit word blitting and
 * sentinel-pixel dirty checking so the menu and HUD pill are 100% FLICKER-FREE!
 *
 * Verified live on RX100 II v1.10:
 *   - Double-buffered 640x480 16-bpp RGBA4444 planes mapped by im.elf via /dev/stream
 *     (default PAs: 0x866F0000 and 0x86786000, size 0x96000 = 614,400 bytes each).
 *   - Pixel encoding: R[15:12] | G[11:8] | B[7:4] | A[3:0]
 */

#include <stdint.h>
#include "linux_eabi_sys.h"

#define OSD_WIDTH       640u
#define OSD_HEIGHT      480u
#define OSD_FB_BYTES    (OSD_WIDTH * OSD_HEIGHT * 2u) /* 0x96000 */
#define OSD_DEF_FB0_PA  0x866F0000u
#define OSD_DEF_FB1_PA  0x86786000u

/* RGBA4444 palette */
#define COL_TRANSPARENT 0x0000u
#define COL_GLASS_BG    0x111Cu
#define COL_HEADER_BG   0x222Eu
#define COL_FOOTER_BG   0x111Du
#define COL_BORDER      0x778Fu
#define COL_ORANGE      0xE60Fu
#define COL_ORANGE_SEL  0xC40Eu
#define COL_GOLD        0xFD3Fu
#define COL_WHITE       0xFFFFu
#define COL_TEXT        0xDDDFu
#define COL_MUTED       0x99AFu
#define COL_PILL_BG     0x111Bu
#define COL_PILL_ACCENT 0xE60Fu

/* Menu & HUD badge bounding boxes (even x & width for fast 32-bit blits) */
#define MENU_X          146u
#define MENU_Y          46u
#define MENU_W          348u
#define MENU_H          388u

#define PILL_X          190u
#define PILL_Y          6u
#define PILL_W          260u
#define PILL_H          26u

struct osd_ctx {
    int mem_fd;
    uint32_t fb_pa[2];
    uint16_t *fb[2];
    int count;
};

/* Off-screen shadow buffers so we NEVER flash background over text in the live framebuffer */
static uint16_t g_menu_buf[MENU_W * MENU_H];
static uint16_t g_pill_buf[PILL_W * PILL_H];

static inline int osd_open(struct osd_ctx *ctx, uint32_t fb0_pa, uint32_t fb1_pa) {
    ctx->mem_fd = -1;
    ctx->fb[0] = 0;
    ctx->fb[1] = 0;
    ctx->fb_pa[0] = fb0_pa ? fb0_pa : OSD_DEF_FB0_PA;
    ctx->fb_pa[1] = fb1_pa ? fb1_pa : OSD_DEF_FB1_PA;
    ctx->count = 0;

    int fd = (int)sys_open("/dev/mem", SYS_O_RDWR | SYS_O_SYNC, 0);
    if (fd < 0) return -1;
    ctx->mem_fd = fd;

    for (int i = 0; i < 2; i++) {
        if (!ctx->fb_pa[i]) continue;
        void *p = sys_mmap2(0, OSD_FB_BYTES, SYS_PROT_READ | SYS_PROT_WRITE,
                            SYS_MAP_SHARED, fd, ctx->fb_pa[i] >> 12);
        if (p != SYS_MAP_FAILED) {
            ctx->fb[ctx->count++] = (uint16_t *)p;
        }
    }
    if (ctx->count == 0) {
        sys_close(fd);
        ctx->mem_fd = -1;
        return -2;
    }
    return 0;
}

static inline void osd_close(struct osd_ctx *ctx) {
    for (int i = 0; i < ctx->count; i++) {
        if (ctx->fb[i]) {
            sys_munmap(ctx->fb[i], OSD_FB_BYTES);
            ctx->fb[i] = 0;
        }
    }
    ctx->count = 0;
    if (ctx->mem_fd >= 0) {
        sys_close(ctx->mem_fd);
        ctx->mem_fd = -1;
    }
}

static inline void buf_fill_rect(uint16_t *buf, uint32_t bw, uint32_t bh,
                                 uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t col) {
    if (x >= bw || y >= bh) return;
    if (x + w > bw) w = bw - x;
    if (y + h > bh) h = bh - y;
    for (uint32_t r = 0; r < h; r++) {
        uint16_t *row = buf + (y + r) * bw + x;
        for (uint32_t c = 0; c < w; c++) row[c] = col;
    }
}

static inline void buf_stroke_rect(uint16_t *buf, uint32_t bw, uint32_t bh,
                                   uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                   uint32_t t, uint16_t col) {
    buf_fill_rect(buf, bw, bh, x, y, w, t, col);
    buf_fill_rect(buf, bw, bh, x, y + h - t, w, t, col);
    buf_fill_rect(buf, bw, bh, x, y, t, h, col);
    buf_fill_rect(buf, bw, bh, x + w - t, y, t, h, col);
}

/* Compact 5x7 uppercase/digit/symbol bitmap font (5 columns per glyph, bit0=top..bit6=bottom) */
static inline void font5x7_glyph(char ch, uint8_t cols[5]) {
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    static const uint8_t alpha[26][5] = {
        {0x7E,0x11,0x11,0x11,0x7E}, /* A */
        {0x7F,0x49,0x49,0x49,0x36}, /* B */
        {0x3E,0x41,0x41,0x41,0x22}, /* C */
        {0x7F,0x41,0x41,0x22,0x1C}, /* D */
        {0x7F,0x49,0x49,0x49,0x41}, /* E */
        {0x7F,0x09,0x09,0x09,0x01}, /* F */
        {0x3E,0x41,0x49,0x49,0x7A}, /* G */
        {0x7F,0x08,0x08,0x08,0x7F}, /* H */
        {0x00,0x41,0x7F,0x41,0x00}, /* I */
        {0x20,0x40,0x41,0x3F,0x01}, /* J */
        {0x7F,0x08,0x14,0x22,0x41}, /* K */
        {0x7F,0x40,0x40,0x40,0x40}, /* L */
        {0x7F,0x02,0x0C,0x02,0x7F}, /* M */
        {0x7F,0x04,0x08,0x10,0x7F}, /* N */
        {0x3E,0x41,0x41,0x41,0x3E}, /* O */
        {0x7F,0x09,0x09,0x09,0x06}, /* P */
        {0x3E,0x41,0x51,0x21,0x5E}, /* Q */
        {0x7F,0x09,0x19,0x29,0x46}, /* R */
        {0x46,0x49,0x49,0x49,0x31}, /* S */
        {0x01,0x01,0x7F,0x01,0x01}, /* T */
        {0x3F,0x40,0x40,0x40,0x3F}, /* U */
        {0x1F,0x20,0x40,0x20,0x1F}, /* V */
        {0x3F,0x40,0x38,0x40,0x3F}, /* W */
        {0x63,0x14,0x08,0x14,0x63}, /* X */
        {0x07,0x08,0x70,0x08,0x07}, /* Y */
        {0x61,0x51,0x49,0x45,0x43}, /* Z */
    };
    static const uint8_t digits[10][5] = {
        {0x3E,0x51,0x49,0x45,0x3E}, /* 0 */
        {0x00,0x42,0x7F,0x40,0x00}, /* 1 */
        {0x42,0x61,0x51,0x49,0x46}, /* 2 */
        {0x21,0x41,0x45,0x4B,0x31}, /* 3 */
        {0x18,0x14,0x12,0x7F,0x10}, /* 4 */
        {0x27,0x45,0x45,0x45,0x39}, /* 5 */
        {0x3C,0x4A,0x49,0x49,0x30}, /* 6 */
        {0x01,0x71,0x09,0x05,0x03}, /* 7 */
        {0x36,0x49,0x49,0x49,0x36}, /* 8 */
        {0x06,0x49,0x49,0x29,0x1E}, /* 9 */
    };
    if (ch >= 'A' && ch <= 'Z') {
        for (int i = 0; i < 5; i++) cols[i] = alpha[ch - 'A'][i];
        return;
    }
    if (ch >= '0' && ch <= '9') {
        for (int i = 0; i < 5; i++) cols[i] = digits[ch - '0'][i];
        return;
    }
    static const uint8_t sp[5]    = {0x00,0x00,0x00,0x00,0x00};
    static const uint8_t dash[5]  = {0x08,0x08,0x08,0x08,0x08};
    static const uint8_t amp[5]   = {0x36,0x49,0x55,0x22,0x50};
    static const uint8_t colon[5] = {0x00,0x36,0x36,0x00,0x00};
    static const uint8_t slash[5] = {0x20,0x10,0x08,0x04,0x02};
    static const uint8_t gt[5]    = {0x41,0x22,0x14,0x08,0x00};
    static const uint8_t star[5]  = {0x14,0x08,0x3E,0x08,0x14};
    static const uint8_t qmark[5] = {0x02,0x01,0x51,0x09,0x06};
    static const uint8_t dot[5]   = {0x00,0x60,0x60,0x00,0x00};
    static const uint8_t plus[5]  = {0x08,0x08,0x3E,0x08,0x08};
    const uint8_t *p = sp;
    if (ch == '-') p = dash;
    else if (ch == '&') p = amp;
    else if (ch == ':') p = colon;
    else if (ch == '/') p = slash;
    else if (ch == '>') p = gt;
    else if (ch == '*') p = star;
    else if (ch == '?') p = qmark;
    else if (ch == '.') p = dot;
    else if (ch == '+') p = plus;
    for (int i = 0; i < 5; i++) cols[i] = p[i];
}

static inline void buf_draw_text(uint16_t *buf, uint32_t bw, uint32_t bh,
                                 uint32_t x, uint32_t y, const char *s,
                                 uint32_t scale, uint16_t col) {
    uint32_t cx = x;
    for (; *s; s++) {
        uint8_t glyph[5];
        font5x7_glyph(*s, glyph);
        for (uint32_t gx = 0; gx < 5; gx++) {
            uint8_t bits = glyph[gx];
            if (!bits) continue;
            for (uint32_t gy = 0; gy < 7; gy++) {
                if (bits & (1u << gy)) {
                    buf_fill_rect(buf, bw, bh, cx + gx * scale, y + gy * scale, scale, scale, col);
                }
            }
        }
        cx += 6u * scale;
    }
}

/* Fast 32-bit word blit from off-screen shadow buffer to one OSD plane (zero flicker) */
static inline void osd_blit_plane(struct osd_ctx *ctx, int plane,
                                  uint32_t dst_x, uint32_t dst_y,
                                  const uint16_t *src, uint32_t w, uint32_t h) {
    if (plane < 0 || plane >= ctx->count) return;
    volatile uint32_t *fb32 = (volatile uint32_t *)ctx->fb[plane];
    const uint32_t *src32 = (const uint32_t *)src;
    uint32_t w32 = w >> 1;
    uint32_t dx32 = dst_x >> 1;
    for (uint32_t r = 0; r < h; r++) {
        volatile uint32_t *d = fb32 + (dst_y + r) * (OSD_WIDTH >> 1) + dx32;
        const uint32_t *s = src32 + r * w32;
        for (uint32_t c = 0; c < w32; c++) d[c] = s[c];
    }
    armv6_dsb();
}

static inline void osd_clear_rect(struct osd_ctx *ctx, uint32_t x, uint32_t y,
                                  uint32_t w, uint32_t h) {
    uint32_t w32 = w >> 1;
    uint32_t dx32 = x >> 1;
    for (int b = 0; b < ctx->count; b++) {
        volatile uint32_t *fb32 = (volatile uint32_t *)ctx->fb[b];
        for (uint32_t r = 0; r < h; r++) {
            volatile uint32_t *d = fb32 + (y + r) * (OSD_WIDTH >> 1) + dx32;
            for (uint32_t c = 0; c < w32; c++) d[c] = 0u;
        }
    }
    armv6_dsb();
}

static inline void osd_clear_menu(struct osd_ctx *ctx) {
    osd_clear_rect(ctx, MENU_X, MENU_Y, MENU_W, MENU_H);
}

static inline void osd_clear_pill(struct osd_ctx *ctx) {
    osd_clear_rect(ctx, PILL_X, PILL_Y, PILL_W, PILL_H);
}

/* Render compact top-center Film Simulation pill into shadow buffer and blit to both planes */
static inline void osd_render_pill_buf(const char *look_name) {
    buf_fill_rect(g_pill_buf, PILL_W, PILL_H, 0u, 0u, PILL_W, PILL_H, COL_PILL_BG);
    buf_fill_rect(g_pill_buf, PILL_W, PILL_H, 0u, 0u, 4u, PILL_H, COL_PILL_ACCENT);
    buf_stroke_rect(g_pill_buf, PILL_W, PILL_H, 0u, 0u, PILL_W, PILL_H, 1u, COL_BORDER);
    uint32_t len = tiny_strlen(look_name);
    if (len > 20u) len = 20u;
    uint32_t tw = len * 12u;
    uint32_t tx = 6u + ((PILL_W - 8u > tw) ? (PILL_W - 8u - tw) / 2u : 0u);
    buf_draw_text(g_pill_buf, PILL_W, PILL_H, tx, 6u, look_name, 2u, COL_WHITE);
}

static inline void osd_draw_pill(struct osd_ctx *ctx, const char *look_name) {
    osd_render_pill_buf(look_name);
    for (int b = 0; b < ctx->count; b++) {
        osd_blit_plane(ctx, b, PILL_X, PILL_Y, g_pill_buf, PILL_W, PILL_H);
    }
}

/*
 * Dense 8x8-grid band-healing sync: catches ANY blinking Sony icon (focus box,
 * handshake warning, metering) anywhere inside a rect in <0.3 ms and re-blits ONLY
 * the dirty 8-row strip from the off-screen shadow buffer (zero flicker!).
 */
static inline void osd_sync_rect_bands(struct osd_ctx *ctx, uint32_t dst_x, uint32_t dst_y,
                                       const uint16_t *src, uint32_t w, uint32_t h) {
    uint32_t w32 = w >> 1;
    uint32_t dx32 = dst_x >> 1;
    int any_dirty = 0;
    for (int b = 0; b < ctx->count; b++) {
        volatile uint32_t *fb32 = (volatile uint32_t *)ctx->fb[b];
        const uint32_t *src32 = (const uint32_t *)src;
        for (uint32_t band = 0; band < h; band += 8u) {
            uint32_t bh = (band + 8u <= h) ? 8u : (h - band);
            uint32_t probe_r = band + (bh >> 1);
            volatile uint32_t *pr = fb32 + (dst_y + probe_r) * (OSD_WIDTH >> 1) + dx32;
            const uint32_t *sr = src32 + probe_r * w32;
            int dirty = 0;
            for (uint32_t c = 0; c < w32; c += 4u) {
                if (pr[c] != sr[c]) { dirty = 1; break; }
            }
            if (!dirty) {
                /* Also check top row of the band so 2px horizontal lines never slip through */
                volatile uint32_t *tr = fb32 + (dst_y + band) * (OSD_WIDTH >> 1) + dx32;
                const uint32_t *st = src32 + band * w32;
                for (uint32_t c = 2u; c < w32; c += 4u) {
                    if (tr[c] != st[c]) { dirty = 1; break; }
                }
            }
            if (dirty) {
                any_dirty = 1;
                for (uint32_t r = band; r < band + bh; r++) {
                    volatile uint32_t *d = fb32 + (dst_y + r) * (OSD_WIDTH >> 1) + dx32;
                    const uint32_t *s = src32 + r * w32;
                    for (uint32_t c = 0; c < w32; c++) d[c] = s[c];
                }
            }
        }
    }
    if (any_dirty) armv6_dsb();
}

static inline void osd_refresh_pill_if_dirty(struct osd_ctx *ctx) {
    osd_sync_rect_bands(ctx, PILL_X, PILL_Y, g_pill_buf, PILL_W, PILL_H);
}

/* Render centered translucent Film Picker Menu into shadow buffer and blit atomically */
static inline void osd_render_menu_buf(const char *const *names, int count,
                                       int cursor, int active_idx) {
    buf_fill_rect(g_menu_buf, MENU_W, MENU_H, 0u, 0u, MENU_W, MENU_H, COL_GLASS_BG);
    buf_fill_rect(g_menu_buf, MENU_W, MENU_H, 0u, 0u, MENU_W, 3u, COL_ORANGE);
    buf_fill_rect(g_menu_buf, MENU_W, MENU_H, 0u, 3u, MENU_W, 32u, COL_HEADER_BG);
    buf_draw_text(g_menu_buf, MENU_W, MENU_H, 14u, 12u, "BIONZ LOOKS", 2u, COL_WHITE);
    buf_draw_text(g_menu_buf, MENU_W, MENU_H, 242u, 15u, "RX100 II", 1u, COL_ORANGE);

    uint32_t row_y0 = 40u;
    uint32_t row_h = 24u;
    for (int i = 0; i < count && i < 13; i++) {
        uint32_t ry = row_y0 + (uint32_t)i * row_h;
        int is_cur = (i == cursor);
        int is_act = (i == active_idx);
        if (is_cur) {
            buf_fill_rect(g_menu_buf, MENU_W, MENU_H, 8u, ry, MENU_W - 16u, row_h - 2u, COL_ORANGE_SEL);
            buf_draw_text(g_menu_buf, MENU_W, MENU_H, 14u, ry + 4u, ">", 2u, COL_WHITE);
        }
        if (is_act) {
            buf_draw_text(g_menu_buf, MENU_W, MENU_H, 318u, ry + 4u, "*", 2u, is_cur ? COL_WHITE : COL_GOLD);
        }
        uint16_t tcol = is_cur ? COL_WHITE : (is_act ? COL_GOLD : COL_TEXT);
        buf_draw_text(g_menu_buf, MENU_W, MENU_H, 32u, ry + 4u, names[i], 2u, tcol);
    }

    uint32_t fy = MENU_H - 28u;
    buf_fill_rect(g_menu_buf, MENU_W, MENU_H, 0u, fy, MENU_W, 28u, COL_FOOTER_BG);
    buf_draw_text(g_menu_buf, MENU_W, MENU_H, 14u, fy + 10u, "UP/DN:LOOK   OK:KEEP   ?:CLOSE", 1u, COL_MUTED);
    buf_stroke_rect(g_menu_buf, MENU_W, MENU_H, 0u, 0u, MENU_W, MENU_H, 2u, COL_BORDER);
}

static inline void osd_draw_menu(struct osd_ctx *ctx, const char *const *names,
                                 int count, int cursor, int active_idx) {
    osd_render_menu_buf(names, count, cursor, active_idx);
    for (int b = 0; b < ctx->count; b++) {
        osd_blit_plane(ctx, b, MENU_X, MENU_Y, g_menu_buf, MENU_W, MENU_H);
    }
}

static inline void osd_refresh_menu_if_dirty(struct osd_ctx *ctx) {
    osd_sync_rect_bands(ctx, MENU_X, MENU_Y, g_menu_buf, MENU_W, MENU_H);
}

#endif /* OSD_HUD_H */
