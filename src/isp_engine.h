#ifndef ISP_ENGINE_H
#define ISP_ENGINE_H

/*
 * RAM-only CXD4132 ISP engine for DSC-RX100M2 v1.10.
 *
 * Safety contract:
 *   1. Never writes to flash / NAND.
 *   2. Verifies exact 16-byte writer signatures in av-cam DDR before patching.
 *   3. Refuses to act on any signature mismatch (fail-closed).
 *   4. Always supports clean restore of stock writer prologues.
 */

#include <stdint.h>
#include "../include/blook_format.h"
#include "../include/cxd4132_isp.h"
#include "linux_eabi_sys.h"

#define PAGE_SIZE_4K 4096u
#define PAGE_MASK_4K (~(PAGE_SIZE_4K - 1u))

/* Map a physical range [phys, phys + size) via /dev/mem */
static inline volatile uint8_t *devmem_map(int fd, uint32_t phys, uint32_t size,
                                           int writable, void **out_base, uint32_t *out_map_len) {
    uint32_t page = phys & PAGE_MASK_4K;
    uint32_t off  = phys - page;
    uint32_t mlen = (off + size + PAGE_SIZE_4K - 1u) & PAGE_MASK_4K;
    int prot = SYS_PROT_READ | (writable ? SYS_PROT_WRITE : 0);
    void *base = sys_mmap2(0, mlen, prot, SYS_MAP_SHARED, fd, page >> 12);
    if (base == SYS_MAP_FAILED) {
        return 0;
    }
    *out_base = base;
    *out_map_len = mlen;
    return ((volatile uint8_t *)base) + off;
}

/* Returns: 0 = matches stock sig, 1 = already patched (bx lr + remaining 14 bytes), -1 = mismatch */
static inline int check_writer_sig(const volatile uint8_t *code, const uint8_t expected[16]) {
    for (int i = 2; i < 16; i++) {
        if (code[i] != expected[i]) return -1;
    }
    if (code[0] == expected[0] && code[1] == expected[1]) return 0;
    if (code[0] == THUMB_BX_LR_B0 && code[1] == THUMB_BX_LR_B1) return 1;
    return -1;
}

static inline int patch_writer_fn(int mem_fd, uint32_t phys_addr, const uint8_t sig[16], int enable_patch) {
    void *base = 0;
    uint32_t mlen = 0;
    volatile uint8_t *p = devmem_map(mem_fd, phys_addr, 16u, 1, &base, &mlen);
    if (!p) return -10;

    int state = check_writer_sig(p, sig);
    if (state < 0) {
        sys_munmap(base, mlen);
        return -1; /* FAIL CLOSED: unknown firmware/address */
    }

    if (enable_patch && state == 0) {
        p[0] = THUMB_BX_LR_B0;
        p[1] = THUMB_BX_LR_B1;
        sys_cacheflush((void *)p, (void *)(p + 16));
    } else if (!enable_patch && state == 1) {
        p[0] = sig[0];
        p[1] = sig[1];
        sys_cacheflush((void *)p, (void *)(p + 16));
    }

    sys_munmap(base, mlen);
    return state;
}

/* Read-only signature check for all 4 ISP writer functions */
static inline int isp_verify_all_writers(int mem_fd, uint32_t avcam_pa, int out_states[4]) {
    const uint32_t offs[4] = {
        RX100M2_OFF_GAMMA_WRITER,
        RX100M2_OFF_MAT_MAIN_WRITER,
        RX100M2_OFF_MAT_LV_WRITER,
        RX100M2_OFF_LUT3D_WRITER
    };
    const uint8_t *sigs[4] = {
        SIG_GAMMA_WRITER,
        SIG_MAT_MAIN_WRITER,
        SIG_MAT_LV_WRITER,
        SIG_LUT3D_WRITER
    };
    int all_ok = 1;
    for (int i = 0; i < 4; i++) {
        void *base = 0;
        uint32_t mlen = 0;
        volatile uint8_t *p = devmem_map(mem_fd, avcam_pa + offs[i], 16u, 0, &base, &mlen);
        if (!p) {
            out_states[i] = -10;
            all_ok = 0;
            continue;
        }
        out_states[i] = check_writer_sig(p, sigs[i]);
        if (out_states[i] < 0) all_ok = 0;
        sys_munmap(base, mlen);
    }
    return all_ok ? 0 : -1;
}

/* Apply a validated `.blook` to RX100 II hardware ISP SRAM */
static inline int isp_apply_blook(uint32_t avcam_pa, const struct blook_v1 *blk) {
    if (blook_validate(blk) != 0) return -2;

    int fd = (int)sys_open("/dev/mem", SYS_O_RDWR | SYS_O_SYNC, 0);
    if (fd < 0) return -3;

    int states[4];
    if (isp_verify_all_writers(fd, avcam_pa, states) != 0) {
        sys_close(fd);
        return -4; /* Signature mismatch — refuse before touching anything */
    }

    /* 1. Patch active writers to `bx lr` first so av-cam cannot race our SRAM writes */
    if (blk->flags & BLOOK_HAS_GAMMA) {
        if (patch_writer_fn(fd, avcam_pa + RX100M2_OFF_GAMMA_WRITER, SIG_GAMMA_WRITER, 1) < 0) {
            sys_close(fd); return -5;
        }
    }
    if (blk->flags & BLOOK_HAS_MATRIX) {
        if (patch_writer_fn(fd, avcam_pa + RX100M2_OFF_MAT_MAIN_WRITER, SIG_MAT_MAIN_WRITER, 1) < 0) {
            sys_close(fd); return -6;
        }
    }
    if (blk->flags & BLOOK_HAS_LV_MATRIX) {
        if (patch_writer_fn(fd, avcam_pa + RX100M2_OFF_MAT_LV_WRITER, SIG_MAT_LV_WRITER, 1) < 0) {
            sys_close(fd); return -7;
        }
    }
    if (blk->flags & BLOOK_HAS_LUT3D) {
        if (patch_writer_fn(fd, avcam_pa + RX100M2_OFF_LUT3D_WRITER, SIG_LUT3D_WRITER, 1) < 0) {
            sys_close(fd); return -8;
        }
    }

    /* 2. Write Gamma SRAM (0xF4015300, 96 x u32) */
    if (blk->flags & BLOOK_HAS_GAMMA) {
        void *base = 0; uint32_t mlen = 0;
        volatile uint32_t *gam = (volatile uint32_t *)devmem_map(
            fd, CXD4132_GAMMA_PA, CXD4132_GAMMA_WORDS * 4u, 1, &base, &mlen);
        if (gam) {
            for (uint32_t i = 0; i < CXD4132_GAMMA_WORDS; i++) {
                gam[i] = blk->gamma[i] & 0x3FFu;
            }
            sys_munmap(base, mlen);
        }
    }

    /* 3. Write Main/Still 3x3 Color Matrix (0xF401550C, 9 x u32 signed) */
    if (blk->flags & BLOOK_HAS_MATRIX) {
        void *base = 0; uint32_t mlen = 0;
        volatile uint32_t *mat = (volatile uint32_t *)devmem_map(
            fd, CXD4132_MAT_MAIN_PA, CXD4132_MAT_MAIN_WORDS * 4u, 1, &base, &mlen);
        if (mat) {
            for (uint32_t i = 0; i < CXD4132_MAT_MAIN_WORDS; i++) {
                mat[i] = (uint32_t)blk->matrix_main[i];
            }
            sys_munmap(base, mlen);
        }
    }

    /* 4. Write Live View 3x3 Color Matrix (0xF401C308..0xF401C31C, packed 13-bit signed) */
    if (blk->flags & BLOOK_HAS_LV_MATRIX) {
        void *base = 0; uint32_t mlen = 0;
        volatile uint32_t *lv = (volatile uint32_t *)devmem_map(
            fd, CXD4132_MAT_LV_BASE_PA, 0x40u, 1, &base, &mlen);
        if (lv) {
            for (int row = 0; row < 3; row++) {
                uint32_t c0 = ((uint32_t)(uint16_t)blk->matrix_lv[row * 3 + 0]) & 0x1FFFu;
                uint32_t c1 = ((uint32_t)(uint16_t)blk->matrix_lv[row * 3 + 1]) & 0x1FFFu;
                uint32_t c2 = ((uint32_t)(uint16_t)blk->matrix_lv[row * 3 + 2]) & 0x1FFFu;
                uint32_t reg_pair = 2u + (uint32_t)(row * 2); /* +0x08, +0x10, +0x18 */
                uint32_t reg_tail = reg_pair + 1u;            /* +0x0C, +0x14, +0x1C */
                uint32_t v0 = lv[reg_pair] & 0xE000E000u;
                lv[reg_pair] = v0 | (c0 << 16) | c1;
                uint32_t v1 = lv[reg_tail] & 0xE000FFFFu;
                lv[reg_tail] = v1 | (c2 << 16);
            }
            sys_munmap(base, mlen);
        }
    }

    /* 5. Write 8-bank Hardware 3D LUT (0xF4015D40 wen=1 -> banks -> wen=0) */
    if (blk->flags & BLOOK_HAS_LUT3D) {
        void *wbase = 0; uint32_t wlen = 0;
        volatile uint32_t *wen = (volatile uint32_t *)devmem_map(
            fd, CXD4132_LUT3D_WEN_PA, 4u, 1, &wbase, &wlen);
        if (wen) {
            *wen = 1u;
            for (int b = 0; b < 8; b++) {
                void *bbase = 0; uint32_t blen = 0;
                uint32_t cnt = CXD4132_LUT3D_BANKS[b].word_count;
                uint32_t woff = CXD4132_LUT3D_BANKS[b].word_offset;
                volatile uint32_t *bank = (volatile uint32_t *)devmem_map(
                    fd, CXD4132_LUT3D_BANKS[b].phys_addr, cnt * 4u, 1, &bbase, &blen);
                if (bank) {
                    for (uint32_t i = 0; i < cnt; i++) {
                        bank[i] = blk->lut3d[woff + i];
                    }
                    sys_munmap(bbase, blen);
                }
            }
            *wen = 0u;
            sys_munmap(wbase, wlen);
        }
    }

    sys_close(fd);
    return 0;
}

/* Restore all 4 av-cam writer prologues to stock so Sony's firmware retakes ISP control */
static inline int isp_restore_stock(uint32_t avcam_pa) {
    int fd = (int)sys_open("/dev/mem", SYS_O_RDWR | SYS_O_SYNC, 0);
    if (fd < 0) return -3;
    (void)patch_writer_fn(fd, avcam_pa + RX100M2_OFF_GAMMA_WRITER,    SIG_GAMMA_WRITER,    0);
    (void)patch_writer_fn(fd, avcam_pa + RX100M2_OFF_MAT_MAIN_WRITER, SIG_MAT_MAIN_WRITER, 0);
    (void)patch_writer_fn(fd, avcam_pa + RX100M2_OFF_MAT_LV_WRITER,   SIG_MAT_LV_WRITER,   0);
    (void)patch_writer_fn(fd, avcam_pa + RX100M2_OFF_LUT3D_WRITER,    SIG_LUT3D_WRITER,    0);
    sys_close(fd);
    return 0;
}

static inline int load_blook_file(const char *path, struct blook_v1 *out) {
    int fd = (int)sys_open(path, SYS_O_RDONLY, 0);
    if (fd < 0) return -1;
    uint8_t *dst = (uint8_t *)out;
    uint32_t got = 0;
    while (got < sizeof(*out)) {
        long n = sys_read(fd, dst + got, (uint32_t)(sizeof(*out) - got));
        if (n <= 0) break;
        got += (uint32_t)n;
    }
    sys_close(fd);
    if (got != sizeof(*out)) return -2;
    return blook_validate(out);
}

#endif /* ISP_ENGINE_H */
