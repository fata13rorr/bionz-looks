#ifndef RX100_INPUT_H
#define RX100_INPUT_H

/*
 * Zero-libc live hardware button reader & temporary key-inhibit controller for Sony DSC-RX100M2.
 *
 * Reads im.elf's InfraInput singleton state_arr in RAM via /proc/<pid>/pagemap -> /dev/mem.
 * Zero process injection, zero flash writes, zero ptrace!
 *
 * Verified live on RX100 II v1.10 (libObj.so @ base + 0x00fbb9a0):
 *   InfraInput->+0x18 : desc_arr  (0x30-byte entries, key_code at +0x08)
 *   InfraInput->+0x1c : num_keys  (485)
 *   InfraInput->+0x24 : state_arr (0x24-byte entries, status at +0x08, inhibit byte at +0x20)
 */

#include <stdint.h>
#include "linux_eabi_sys.h"

#define LIBOBJ_INFRAINPUT_OFF   0x00FBB9A0u

/* Verified live RX100 II physical key codes */
#define KEY_TACT_MENU           0x000001ABu
#define KEY_TACT_STARTSTOP      0x000001F0u
#define KEY_RELEASE_LOCK        0x000001F1u /* Shutter S1 half-press */
#define KEY_RELEASE_CAP         0x000000A7u /* Shutter S2 full-press */
#define KEY_TACT_PLAY           0x000001F7u
#define KEY_TACT_DELETE         0x000001F8u /* ? / Trash button */
#define KEY_TACT_FN             0x00007095u /* Fn button */
#define KEY_TACT_5WAY_ALL       0x000070C3u /* 5-way D-Pad + Center bitmask */
#define KEY_USB_JACK            0x07000001u

/* 5-way bitmasks from libObj.so @ 0x255d04 (handles both low and high byte forms) */
#define FIVEWAY_UP_MASK         0x0101u
#define FIVEWAY_DOWN_MASK       0x0202u
#define FIVEWAY_RIGHT_MASK      0x0404u
#define FIVEWAY_LEFT_MASK       0x0808u
#define FIVEWAY_CENTER_MASK     0x1010u

enum {
    KSLOT_DELETE = 0,
    KSLOT_5WAY,
    KSLOT_FN,
    KSLOT_PLAY,
    KSLOT_MENU,
    KSLOT_S1,
    KSLOT_USB,
    KSLOT_COUNT
};

static const uint32_t KSLOT_CODES[KSLOT_COUNT] = {
    KEY_TACT_DELETE,
    KEY_TACT_5WAY_ALL,
    KEY_TACT_FN,
    KEY_TACT_PLAY,
    KEY_TACT_MENU,
    KEY_RELEASE_LOCK,
    KEY_USB_JACK
};

struct rx100_input_ctx {
    int pm_fd;
    int mem_fd;
    uint32_t im_pid;
    uint32_t libobj_base;
    uint32_t fb_pa[2];
    /* Pre-resolved physical addresses of each tracked key's status (+0x08) and inhibit (+0x20) */
    uint32_t key_st2_pa[KSLOT_COUNT];
    uint32_t key_inh_pa[KSLOT_COUNT];
    uint8_t  key_inhibited[KSLOT_COUNT];
};

static inline int str_has_substr(const char *hay, uint32_t hlen, const char *needle) {
    uint32_t nlen = tiny_strlen(needle);
    if (nlen == 0u || hlen < nlen) return 0;
    for (uint32_t i = 0; i + nlen <= hlen; i++) {
        uint32_t j = 0;
        while (j < nlen && hay[i + j] == needle[j]) j++;
        if (j == nlen) return 1;
    }
    return 0;
}

static inline int parse_hex_prefix(const char *s, uint32_t *out) {
    uint32_t v = 0;
    int any = 0;
    for (; *s; s++) {
        uint32_t d;
        if (*s >= '0' && *s <= '9') d = (uint32_t)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') d = (uint32_t)(*s - 'a' + 10);
        else if (*s >= 'A' && *s <= 'F') d = (uint32_t)(*s - 'A' + 10);
        else break;
        v = (v << 4) | d;
        any = 1;
    }
    if (!any) return -1;
    *out = v;
    return 0;
}

static inline void build_proc_path(uint32_t pid, const char *leaf, char out[48]) {
    int i = 0;
    const char *pre = "/proc/";
    while (pre[i]) { out[i] = pre[i]; i++; }
    char num[12];
    int k = 0;
    uint32_t v = pid;
    do { num[k++] = (char)('0' + (v % 10u)); v /= 10u; } while (v);
    while (k > 0) out[i++] = num[--k];
    out[i++] = '/';
    for (int j = 0; leaf[j]; j++) out[i++] = leaf[j];
    out[i] = '\0';
}

/* Scan /proc/<pid>/cmdline for "im.elf" (typical PID ~429, scan 1..2500) */
static inline uint32_t find_im_elf_pid(void) {
    char path[48];
    char buf[64];
    for (uint32_t pid = 100u; pid < 2500u; pid++) {
        build_proc_path(pid, "cmdline", path);
        int fd = (int)sys_open(path, SYS_O_RDONLY, 0);
        if (fd < 0) continue;
        long n = sys_read(fd, buf, sizeof(buf) - 1u);
        sys_close(fd);
        if (n > 0) {
            buf[n] = '\0';
            if (str_has_substr(buf, (uint32_t)n, "im.elf")) return pid;
        }
    }
    return 0u;
}

/* Parse /proc/<pid>/maps to find libObj.so base and the two 0x96000 /dev/stream OSD PAs */
static inline int parse_im_maps(uint32_t pid, uint32_t *out_libobj, uint32_t out_fb[2]) {
    char path[48];
    build_proc_path(pid, "maps", path);
    int fd = (int)sys_open(path, SYS_O_RDONLY, 0);
    if (fd < 0) return -1;

    *out_libobj = 0u;
    out_fb[0] = 0u;
    out_fb[1] = 0u;
    int fb_n = 0;

    char line[256];
    uint32_t lpos = 0;
    char chunk[512];
    for (;;) {
        long n = sys_read(fd, chunk, sizeof(chunk));
        if (n <= 0) break;
        for (long i = 0; i < n; i++) {
            char c = chunk[i];
            if (c == '\n' || lpos + 1u >= sizeof(line)) {
                line[lpos] = '\0';
                /* Parse start-end perms offset ... */
                uint32_t start = 0, end = 0, off = 0;
                const char *p = line;
                if (parse_hex_prefix(p, &start) == 0) {
                    while (*p && *p != '-') p++;
                    if (*p == '-') p++;
                    if (parse_hex_prefix(p, &end) == 0) {
                        while (*p && *p != ' ') p++;
                        while (*p == ' ') p++;
                        const char *perms = p;
                        while (*p && *p != ' ') p++;
                        while (*p == ' ') p++;
                        (void)parse_hex_prefix(p, &off);

                        if (*out_libobj == 0u && off == 0u &&
                            perms[0] == 'r' && perms[2] == 'x' &&
                            str_has_substr(line, lpos, "/libObj.so")) {
                            *out_libobj = start;
                        }
                        if (fb_n < 2 && (end - start) == 0x96000u &&
                            str_has_substr(line, lpos, "/dev/stream") && off >= 0x80000000u) {
                            out_fb[fb_n++] = off;
                        }
                    }
                }
                lpos = 0;
            } else {
                line[lpos++] = c;
            }
        }
    }
    sys_close(fd);
    return (*out_libobj != 0u) ? 0 : -2;
}

static inline uint32_t pm_va_to_pa(int pm_fd, uint32_t va) {
    uint64_t off = (uint64_t)(va >> 12) * 8ULL;
    uint64_t res = 0;
    uint64_t entry = 0;
#if defined(__arm__)
    long r = sys_call6(140, pm_fd, (long)(off >> 32), (long)(off & 0xffffffffu),
                       (long)&res, 0, 0);
    if (r < 0) return 0u;
#else
    (void)pm_fd; (void)off; (void)res; return 0u;
#endif
    if (sys_read(pm_fd, &entry, 8u) != 8) return 0u;
    if ((entry & (1ULL << 63)) == 0ULL) return 0u;
    uint32_t pfn = (uint32_t)(entry & 0x007fffffffffffffULL);
    return (pfn << 12) | (va & 0xfffu);
}

static inline int pa_read_u32(int mem_fd, uint32_t pa, uint32_t *out) {
    if (!pa) return -1;
    uint32_t pg = pa & ~0xfffu;
    void *m = sys_mmap2(0, 4096u, SYS_PROT_READ, SYS_MAP_SHARED, mem_fd, pg >> 12);
    if (m == SYS_MAP_FAILED) return -2;
    *out = *(const volatile uint32_t *)((const uint8_t *)m + (pa & 0xfffu));
    sys_munmap(m, 4096u);
    return 0;
}

static inline int pa_write_u8(int mem_fd, uint32_t pa, uint8_t val) {
    if (!pa) return -1;
    uint32_t pg = pa & ~0xfffu;
    void *m = sys_mmap2(0, 4096u, SYS_PROT_READ | SYS_PROT_WRITE, SYS_MAP_SHARED, mem_fd, pg >> 12);
    if (m == SYS_MAP_FAILED) return -2;
    *(volatile uint8_t *)((uint8_t *)m + (pa & 0xfffu)) = val;
    armv6_dsb();
    sys_munmap(m, 4096u);
    return 0;
}

static inline int rx100_input_open(struct rx100_input_ctx *ctx) {
    ctx->pm_fd = -1;
    ctx->mem_fd = -1;
    ctx->im_pid = 0u;
    ctx->libobj_base = 0u;
    ctx->fb_pa[0] = 0u;
    ctx->fb_pa[1] = 0u;
    for (int i = 0; i < KSLOT_COUNT; i++) {
        ctx->key_st2_pa[i] = 0u;
        ctx->key_inh_pa[i] = 0u;
        ctx->key_inhibited[i] = 0u;
    }

    ctx->im_pid = find_im_elf_pid();
    if (!ctx->im_pid) return -1;
    if (parse_im_maps(ctx->im_pid, &ctx->libobj_base, ctx->fb_pa) != 0) return -2;

    char pm_path[48];
    build_proc_path(ctx->im_pid, "pagemap", pm_path);
    ctx->pm_fd = (int)sys_open(pm_path, SYS_O_RDONLY, 0);
    /* Normal cached /dev/mem so reads/writes stay coherent with im.elf's L1 cache on ARMv6 */
    ctx->mem_fd = (int)sys_open("/dev/mem", SYS_O_RDWR, 0);
    if (ctx->pm_fd < 0 || ctx->mem_fd < 0) return -3;

    uint32_t inst_pa = pm_va_to_pa(ctx->pm_fd, ctx->libobj_base + LIBOBJ_INFRAINPUT_OFF);
    uint32_t inst_va = 0u;
    if (pa_read_u32(ctx->mem_fd, inst_pa, &inst_va) != 0 || inst_va < 0x40000000u) return -4;

    uint32_t desc_va = 0u, num_keys = 0u, state_va = 0u;
    if (pa_read_u32(ctx->mem_fd, pm_va_to_pa(ctx->pm_fd, inst_va + 0x18u), &desc_va) != 0) return -5;
    if (pa_read_u32(ctx->mem_fd, pm_va_to_pa(ctx->pm_fd, inst_va + 0x1Cu), &num_keys) != 0) return -5;
    if (pa_read_u32(ctx->mem_fd, pm_va_to_pa(ctx->pm_fd, inst_va + 0x24u), &state_va) != 0) return -5;
    if (num_keys == 0u || num_keys > 1024u) return -6;

    /* Locate exact state_arr physical addresses for all tracked keys */
    int found = 0;
    for (uint32_t i = 0; i < num_keys; i++) {
        uint32_t code = 0u;
        uint32_t cpa = pm_va_to_pa(ctx->pm_fd, desc_va + i * 0x30u + 0x08u);
        if (pa_read_u32(ctx->mem_fd, cpa, &code) != 0) continue;
        for (int k = 0; k < KSLOT_COUNT; k++) {
            if (code == KSLOT_CODES[k]) {
                uint32_t entry_va = state_va + i * 0x24u;
                ctx->key_st2_pa[k] = pm_va_to_pa(ctx->pm_fd, entry_va + 0x08u);
                ctx->key_inh_pa[k] = pm_va_to_pa(ctx->pm_fd, entry_va + 0x20u);
                if (ctx->key_st2_pa[k] && ctx->key_inh_pa[k]) found++;
            }
        }
    }
    return (found >= 2 && ctx->key_st2_pa[KSLOT_DELETE] && ctx->key_st2_pa[KSLOT_5WAY]) ? 0 : -7;
}

static inline uint32_t rx100_input_status(const struct rx100_input_ctx *ctx, int kslot) {
    if (kslot < 0 || kslot >= KSLOT_COUNT || !ctx->key_st2_pa[kslot]) return 0u;
    uint32_t st2 = 0u;
    if (pa_read_u32(ctx->mem_fd, ctx->key_st2_pa[kslot], &st2) != 0) return 0u;
    if (st2 == 0x7FFFFFFFu) return 0u;
    return st2;
}

static inline void rx100_input_set_inhibit(struct rx100_input_ctx *ctx, int kslot, uint8_t inh) {
    if (kslot < 0 || kslot >= KSLOT_COUNT || !ctx->key_inh_pa[kslot]) return;
    if (ctx->key_inhibited[kslot] == inh) return;
    if (pa_write_u8(ctx->mem_fd, ctx->key_inh_pa[kslot], inh) == 0) {
        ctx->key_inhibited[kslot] = inh;
    }
}

static inline void rx100_input_release_all(struct rx100_input_ctx *ctx) {
    for (int k = 0; k < KSLOT_COUNT; k++) {
        if (ctx->key_inh_pa[k]) {
            (void)pa_write_u8(ctx->mem_fd, ctx->key_inh_pa[k], 0u);
            ctx->key_inhibited[k] = 0u;
        }
    }
}

static inline void rx100_input_close(struct rx100_input_ctx *ctx) {
    rx100_input_release_all(ctx);
    if (ctx->pm_fd >= 0) { sys_close(ctx->pm_fd); ctx->pm_fd = -1; }
    if (ctx->mem_fd >= 0) { sys_close(ctx->mem_fd); ctx->mem_fd = -1; }
}

#endif /* RX100_INPUT_H */
