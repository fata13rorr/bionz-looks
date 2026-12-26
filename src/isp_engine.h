#ifndef ISP_ENGINE_H
#define ISP_ENGINE_H

/*
 * RAM-only CXD4132 ISP engine for DSC-RX100M2 v1.10.
 *
 * Safety contract:
 *   1. Never writes to NAND flash.
 *   2. Validates avcam_pa alignment + memrsv bounds + ORIL magic + 32-byte writer sigs.
 *   3. Patches Thumb prologues with a single atomic 16-bit write (never byte-by-byte),
 *      followed by ARMv6 DSB + per-CPU cacheflush across online Linux CPUs.
 *   4. Pre-maps all DDR/MMIO regions before touching hardware; rolls back on any error.
 *   5. Snapshots stock hardware registers before first apply and restores both
 *      writer prologues AND stock SRAM registers on restore.
 *   6. Always clears 3D LUT WEN (0xF4015D40) on exit.
 */

#include <stdint.h>
#include "../include/blook_format.h"
#include "../include/cxd4132_isp.h"
#include "linux_eabi_sys.h"

#define PAGE_SIZE_4K 4096u
#define PAGE_MASK_4K (~(PAGE_SIZE_4K - 1u))

#define SNAP_MAGIC 0x50414E53u /* "SNAP" */

struct isp_snapshot {
    uint32_t magic;
    uint32_t valid;
    uint32_t gamma_segs[BLOOK_GAMMA_SEG_COUNT];
    uint32_t gamma[BLOOK_GAMMA_COUNT];
    int32_t  matrix_main[9];
    uint32_t matrix_lv_raw[6]; /* raw 0xF401C308..0xF401C31C */
    int16_t  matrix_lv[9];     /* unpacked 13-bit signed */
    uint32_t lut3d[BLOOK_LUT3D_COUNT];
};

struct devmem_region {
    void     *base;
    uint32_t  map_len;
    volatile uint8_t *ptr;
};

static inline int devmem_open_region(int fd, uint32_t phys, uint32_t size,
                                     int writable, struct devmem_region *r) {
    r->base = 0;
    r->map_len = 0;
    r->ptr = 0;
    uint32_t page = phys & PAGE_MASK_4K;
    uint32_t off  = phys - page;
    uint32_t mlen = (off + size + PAGE_SIZE_4K - 1u) & PAGE_MASK_4K;
    int prot = SYS_PROT_READ | (writable ? SYS_PROT_WRITE : 0);
    void *base = sys_mmap2(0, mlen, prot, SYS_MAP_SHARED, fd, page >> 12);
    if (base == SYS_MAP_FAILED) {
        return -1;
    }
    r->base = base;
    r->map_len = mlen;
    r->ptr = ((volatile uint8_t *)base) + off;
    return 0;
}

static inline void devmem_close_region(struct devmem_region *r) {
    if (r->base) {
        (void)sys_munmap(r->base, r->map_len);
        r->base = 0;
        r->map_len = 0;
        r->ptr = 0;
    }
}

static inline int avcam_pa_in_bounds(uint32_t avcam_pa) {
    if ((avcam_pa & (PAGE_SIZE_4K - 1u)) != 0u) return 0;
    if (avcam_pa < RX100M2_MEMRSV_START) return 0;
    if (avcam_pa > RX100M2_MEMRSV_END - RX100M2_AVCAM_SIZE) return 0;
    return 1;
}

static inline int16_t sign_extend_13(uint32_t v) {
    v &= 0x1FFFu;
    if (v & 0x1000u) v |= 0xE000u;
    return (int16_t)v;
}

static inline int32_t clamp_s13(int32_t v) {
    if (v < -4096) return -4096;
    if (v >  4095) return  4095;
    return v;
}

/* Flush I/D cache across all online Linux CPUs by cycling affinity */
static inline void flush_code_all_cpus(void *addr, uint32_t len) {
    uint32_t orig_mask = 0;
    long got = sys_sched_getaffinity(0, sizeof(orig_mask), &orig_mask);
    armv6_dsb();
    sys_cacheflush(addr, (uint8_t *)addr + len);
    if (got >= 0 && orig_mask != 0) {
        for (uint32_t cpu = 0; cpu < 4u; cpu++) {
            uint32_t m = 1u << cpu;
            if ((orig_mask & m) == 0) continue;
            if (sys_sched_setaffinity(0, sizeof(m), &m) == 0) {
                armv6_dsb();
                sys_cacheflush(addr, (uint8_t *)addr + len);
            }
        }
        (void)sys_sched_setaffinity(0, sizeof(orig_mask), &orig_mask);
    }
    armv6_dsb();
}

/* Check 32-byte signature: 0 = stock, 1 = patched (bx lr), -1 = mismatch */
static inline int check_writer_sig32(const volatile uint8_t *code, const uint8_t expected[WRITER_SIG_LEN]) {
    for (uint32_t i = 2u; i < WRITER_SIG_LEN; i++) {
        if (code[i] != expected[i]) return -1;
    }
    uint16_t cur   = *(const volatile uint16_t *)code;
    uint16_t stock = (uint16_t)expected[0] | ((uint16_t)expected[1] << 8);
    if (cur == stock) return 0;
    if (cur == THUMB_BX_LR_U16) return 1;
    return -1;
}

/* Atomic 16-bit Thumb prologue patch/unpatch */
static inline int set_writer_patched(volatile uint8_t *code, const uint8_t expected[WRITER_SIG_LEN], int enable) {
    int st = check_writer_sig32(code, expected);
    if (st < 0) return -1;
    uint16_t stock = (uint16_t)expected[0] | ((uint16_t)expected[1] << 8);
    uint16_t want  = enable ? THUMB_BX_LR_U16 : stock;
    if ((enable && st == 0) || (!enable && st == 1)) {
        armv6_dmb();
        *(volatile uint16_t *)code = want;
        flush_code_all_cpus((void *)code, WRITER_SIG_LEN);
    }
    return 0;
}

/* Verify ORIL magic at avcam_pa + 4 (read-only) */
static inline int isp_verify_oril(int mem_fd, uint32_t avcam_pa) {
    if (!avcam_pa_in_bounds(avcam_pa)) return -1;
    struct devmem_region r;
    if (devmem_open_region(mem_fd, avcam_pa, 16u, 0, &r) != 0) return -2;
    uint32_t magic = ((const volatile uint32_t *)r.ptr)[1];
    devmem_close_region(&r);
    return (magic == RX100M2_ORIL_MAGIC) ? 0 : -3;
}

/* Read-only signature check for all 4 ISP writer functions */
static inline int isp_verify_all_writers(int mem_fd, uint32_t avcam_pa, int out_states[4]) {
    if (isp_verify_oril(mem_fd, avcam_pa) != 0) {
        for (int i = 0; i < 4; i++) out_states[i] = -20;
        return -1;
    }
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
        struct devmem_region r;
        if (devmem_open_region(mem_fd, avcam_pa + offs[i], WRITER_SIG_LEN, 0, &r) != 0) {
            out_states[i] = -10;
            all_ok = 0;
            continue;
        }
        out_states[i] = check_writer_sig32(r.ptr, sigs[i]);
        if (out_states[i] < 0) all_ok = 0;
        devmem_close_region(&r);
    }
    return all_ok ? 0 : -1;
}

/* Snapshot current hardware ISP SRAM registers (read-only) */
static inline int isp_capture_snapshot(int mem_fd, struct isp_snapshot *snap) {
    struct devmem_region r_gam = {0}, r_segs = {0}, r_mat = {0}, r_lv = {0};
    struct devmem_region r_banks[8];
    for (int b = 0; b < 8; b++) { r_banks[b].base = 0; r_banks[b].map_len = 0; r_banks[b].ptr = 0; }

    int rc = 0;
    if (devmem_open_region(mem_fd, CXD4132_GAMMA_PA, CXD4132_GAMMA_WORDS * 4u, 0, &r_gam) != 0 ||
        devmem_open_region(mem_fd, CXD4132_GAMMA_SEGS_PA, BLOOK_GAMMA_SEG_COUNT * 4u, 0, &r_segs) != 0 ||
        devmem_open_region(mem_fd, CXD4132_MAT_MAIN_PA, CXD4132_MAT_MAIN_WORDS * 4u, 0, &r_mat) != 0 ||
        devmem_open_region(mem_fd, CXD4132_MAT_LV_BASE_PA, 0x40u, 0, &r_lv) != 0) {
        rc = -1;
        goto cleanup;
    }
    for (int b = 0; b < 8; b++) {
        if (devmem_open_region(mem_fd, CXD4132_LUT3D_BANKS[b].phys_addr,
                               CXD4132_LUT3D_BANKS[b].word_count * 4u, 0, &r_banks[b]) != 0) {
            rc = -2;
            goto cleanup;
        }
    }

    snap->magic = SNAP_MAGIC;
    snap->valid = 1u;

    const volatile uint32_t *gam = (const volatile uint32_t *)r_gam.ptr;
    for (uint32_t i = 0; i < CXD4132_GAMMA_WORDS; i++) snap->gamma[i] = gam[i];

    const volatile uint32_t *segs = (const volatile uint32_t *)r_segs.ptr;
    for (uint32_t i = 0; i < BLOOK_GAMMA_SEG_COUNT; i++) snap->gamma_segs[i] = segs[i];

    const volatile uint32_t *mat = (const volatile uint32_t *)r_mat.ptr;
    for (uint32_t i = 0; i < CXD4132_MAT_MAIN_WORDS; i++) snap->matrix_main[i] = (int32_t)mat[i];

    const volatile uint32_t *lv = (const volatile uint32_t *)r_lv.ptr;
    for (int row = 0; row < 3; row++) {
        uint32_t v0 = lv[2u + (uint32_t)(row * 2)];
        uint32_t v1 = lv[3u + (uint32_t)(row * 2)];
        snap->matrix_lv_raw[row * 2 + 0] = v0;
        snap->matrix_lv_raw[row * 2 + 1] = v1;
        snap->matrix_lv[row * 3 + 0] = sign_extend_13(v0 >> 16);
        snap->matrix_lv[row * 3 + 1] = sign_extend_13(v0);
        snap->matrix_lv[row * 3 + 2] = sign_extend_13(v1 >> 16);
    }

    for (int b = 0; b < 8; b++) {
        const volatile uint32_t *bk = (const volatile uint32_t *)r_banks[b].ptr;
        uint32_t woff = CXD4132_LUT3D_BANKS[b].word_offset;
        uint32_t cnt  = CXD4132_LUT3D_BANKS[b].word_count;
        for (uint32_t i = 0; i < cnt; i++) snap->lut3d[woff + i] = bk[i];
    }

cleanup:
    for (int b = 0; b < 8; b++) devmem_close_region(&r_banks[b]);
    devmem_close_region(&r_lv);
    devmem_close_region(&r_mat);
    devmem_close_region(&r_segs);
    devmem_close_region(&r_gam);
    return rc;
}

/* Restore all 4 writer prologues AND (if provided) write back snapshotted stock SRAM */
static inline int isp_restore_stock(uint32_t avcam_pa, const struct isp_snapshot *snap) {
    if (!avcam_pa_in_bounds(avcam_pa)) return -1;
    int fd = (int)sys_open("/dev/mem", SYS_O_RDWR | SYS_O_SYNC, 0);
    if (fd < 0) return -3;

    int rc = 0;
    struct devmem_region rw[4];
    const uint32_t offs[4] = {
        RX100M2_OFF_GAMMA_WRITER, RX100M2_OFF_MAT_MAIN_WRITER,
        RX100M2_OFF_MAT_LV_WRITER, RX100M2_OFF_LUT3D_WRITER
    };
    const uint8_t *sigs[4] = {
        SIG_GAMMA_WRITER, SIG_MAT_MAIN_WRITER, SIG_MAT_LV_WRITER, SIG_LUT3D_WRITER
    };
    for (int i = 0; i < 4; i++) { rw[i].base = 0; rw[i].map_len = 0; rw[i].ptr = 0; }

    if (isp_verify_oril(fd, avcam_pa) != 0) { rc = -4; goto out_close; }

    /* Pre-map all 4 writer pages before touching any */
    for (int i = 0; i < 4; i++) {
        if (devmem_open_region(fd, avcam_pa + offs[i], WRITER_SIG_LEN, 1, &rw[i]) != 0) {
            rc = -5;
            goto out_unmap;
        }
        if (check_writer_sig32(rw[i].ptr, sigs[i]) < 0) {
            rc = -6;
            goto out_unmap;
        }
    }

    /* 1. Un-patch all 4 writers atomically */
    for (int i = 0; i < 4; i++) {
        if (set_writer_patched(rw[i].ptr, sigs[i], 0) != 0) rc = -7;
    }

    /* 2. If we have a valid stock snapshot, also restore hardware SRAM immediately */
    if (snap && snap->magic == SNAP_MAGIC && snap->valid) {
        struct devmem_region r_gam = {0}, r_segs = {0}, r_mat = {0}, r_lv = {0}, r_wen = {0};
        struct devmem_region r_banks[8];
        for (int b = 0; b < 8; b++) { r_banks[b].base = 0; r_banks[b].map_len = 0; r_banks[b].ptr = 0; }

        if (devmem_open_region(fd, CXD4132_GAMMA_PA, CXD4132_GAMMA_WORDS * 4u, 1, &r_gam) == 0) {
            volatile uint32_t *g = (volatile uint32_t *)r_gam.ptr;
            for (uint32_t i = 0; i < CXD4132_GAMMA_WORDS; i++) g[i] = snap->gamma[i];
            devmem_close_region(&r_gam);
        } else { rc = -8; }

        if (devmem_open_region(fd, CXD4132_GAMMA_SEGS_PA, BLOOK_GAMMA_SEG_COUNT * 4u, 1, &r_segs) == 0) {
            volatile uint32_t *s = (volatile uint32_t *)r_segs.ptr;
            for (uint32_t i = 0; i < BLOOK_GAMMA_SEG_COUNT; i++) s[i] = snap->gamma_segs[i];
            devmem_close_region(&r_segs);
        } else { rc = -8; }

        if (devmem_open_region(fd, CXD4132_MAT_MAIN_PA, CXD4132_MAT_MAIN_WORDS * 4u, 1, &r_mat) == 0) {
            volatile uint32_t *m = (volatile uint32_t *)r_mat.ptr;
            for (uint32_t i = 0; i < CXD4132_MAT_MAIN_WORDS; i++) m[i] = (uint32_t)snap->matrix_main[i];
            devmem_close_region(&r_mat);
        } else { rc = -8; }

        if (devmem_open_region(fd, CXD4132_MAT_LV_BASE_PA, 0x40u, 1, &r_lv) == 0) {
            volatile uint32_t *lv = (volatile uint32_t *)r_lv.ptr;
            for (int row = 0; row < 3; row++) {
                lv[2u + (uint32_t)(row * 2)] = snap->matrix_lv_raw[row * 2 + 0];
                lv[3u + (uint32_t)(row * 2)] = snap->matrix_lv_raw[row * 2 + 1];
            }
            devmem_close_region(&r_lv);
        } else { rc = -8; }

        if (devmem_open_region(fd, CXD4132_LUT3D_WEN_PA, 4u, 1, &r_wen) == 0) {
            int banks_ok = 1;
            for (int b = 0; b < 8; b++) {
                if (devmem_open_region(fd, CXD4132_LUT3D_BANKS[b].phys_addr,
                                       CXD4132_LUT3D_BANKS[b].word_count * 4u, 1, &r_banks[b]) != 0) {
                    banks_ok = 0;
                    break;
                }
            }
            if (banks_ok) {
                volatile uint32_t *wen = (volatile uint32_t *)r_wen.ptr;
                *wen = 1u;
                armv6_dsb();
                for (int b = 0; b < 8; b++) {
                    volatile uint32_t *bk = (volatile uint32_t *)r_banks[b].ptr;
                    uint32_t woff = CXD4132_LUT3D_BANKS[b].word_offset;
                    uint32_t cnt  = CXD4132_LUT3D_BANKS[b].word_count;
                    for (uint32_t i = 0; i < cnt; i++) bk[i] = snap->lut3d[woff + i];
                }
                armv6_dsb();
                *wen = 0u; /* Always clear WEN */
                armv6_dsb();
            } else {
                rc = -8;
            }
            for (int b = 0; b < 8; b++) devmem_close_region(&r_banks[b]);
            devmem_close_region(&r_wen);
        } else { rc = -8; }
    }

out_unmap:
    for (int i = 0; i < 4; i++) devmem_close_region(&rw[i]);
out_close:
    sys_close(fd);
    return rc;
}

/* Compose Q10 3x3 matrix: out = (look * stock) >> 10 */
static inline void mat3_mul_q10_i32(const int32_t look[9], const int32_t stock[9], int32_t out[9]) {
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            int32_t acc = 512;
            for (int k = 0; k < 3; k++) acc += look[r * 3 + k] * stock[k * 3 + c];
            out[r * 3 + c] = clamp_s13(acc >> 10);
        }
    }
}

static inline void mat3_mul_q10_i16(const int16_t look[9], const int16_t stock[9], int16_t out[9]) {
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            int32_t acc = 512;
            for (int k = 0; k < 3; k++) acc += (int32_t)look[r * 3 + k] * (int32_t)stock[k * 3 + c];
            out[r * 3 + c] = (int16_t)clamp_s13(acc >> 10);
        }
    }
}

/*
 * Apply a validated `.blook` v2 to RX100 II hardware ISP SRAM (RAM-only).
 * - Pre-maps every required DDR & MMIO region before modifying anything.
 * - Captures stock snapshot on first apply if `snap` is not yet valid.
 * - Restores prior custom blocks first so switching to a look with fewer flags
 *   never leaves stale patched blocks active.
 * - Performs readback verification after a brief settle delay (H1 check).
 */
static inline int isp_apply_blook(uint32_t avcam_pa, const struct blook_v2 *blk,
                                  struct isp_snapshot *snap, int *out_readback_ok) {
    if (out_readback_ok) *out_readback_ok = 0;
    if (blook_validate(blk) != 0) return -2;
    if (!avcam_pa_in_bounds(avcam_pa)) return -1;

    /* If we already have a stock snapshot, restore cleanly first (fixes H3 stale-block bug) */
    if (snap && snap->magic == SNAP_MAGIC && snap->valid) {
        int rrc = isp_restore_stock(avcam_pa, snap);
        if (rrc != 0) return -12;
    }

    int fd = (int)sys_open("/dev/mem", SYS_O_RDWR | SYS_O_SYNC, 0);
    if (fd < 0) return -3;

    int rc = 0;
    struct devmem_region rw[4];
    struct devmem_region r_gam = {0}, r_segs = {0}, r_mat = {0}, r_lv = {0}, r_wen = {0};
    struct devmem_region r_banks[8];
    const uint32_t offs[4] = {
        RX100M2_OFF_GAMMA_WRITER, RX100M2_OFF_MAT_MAIN_WRITER,
        RX100M2_OFF_MAT_LV_WRITER, RX100M2_OFF_LUT3D_WRITER
    };
    const uint8_t *sigs[4] = {
        SIG_GAMMA_WRITER, SIG_MAT_MAIN_WRITER, SIG_MAT_LV_WRITER, SIG_LUT3D_WRITER
    };
    const uint32_t flag_bits[4] = {
        BLOOK_HAS_GAMMA, BLOOK_HAS_MATRIX, BLOOK_HAS_LV_MATRIX, BLOOK_HAS_LUT3D
    };
    int patched[4] = {0, 0, 0, 0};

    for (int i = 0; i < 4; i++) { rw[i].base = 0; rw[i].map_len = 0; rw[i].ptr = 0; }
    for (int b = 0; b < 8; b++) { r_banks[b].base = 0; r_banks[b].map_len = 0; r_banks[b].ptr = 0; }

    /* Capture stock snapshot BEFORE first apply */
    if (snap && (snap->magic != SNAP_MAGIC || !snap->valid)) {
        if (isp_capture_snapshot(fd, snap) != 0) {
            rc = -13;
            goto cleanup;
        }
    }

    /* Verify ORIL magic + pre-map all 4 writer pages + verify 32-byte signatures */
    if (isp_verify_oril(fd, avcam_pa) != 0) { rc = -4; goto cleanup; }
    for (int i = 0; i < 4; i++) {
        if (devmem_open_region(fd, avcam_pa + offs[i], WRITER_SIG_LEN, 1, &rw[i]) != 0) {
            rc = -5; goto cleanup;
        }
        if (check_writer_sig32(rw[i].ptr, sigs[i]) < 0) {
            rc = -4; goto cleanup;
        }
    }

    /* Pre-map all needed MMIO regions BEFORE patching any code */
    if (blk->flags & BLOOK_HAS_GAMMA) {
        if (devmem_open_region(fd, CXD4132_GAMMA_PA, CXD4132_GAMMA_WORDS * 4u, 1, &r_gam) != 0 ||
            devmem_open_region(fd, CXD4132_GAMMA_SEGS_PA, BLOOK_GAMMA_SEG_COUNT * 4u, 1, &r_segs) != 0) {
            rc = -14; goto cleanup;
        }
    }
    if (blk->flags & BLOOK_HAS_MATRIX) {
        if (devmem_open_region(fd, CXD4132_MAT_MAIN_PA, CXD4132_MAT_MAIN_WORDS * 4u, 1, &r_mat) != 0) {
            rc = -15; goto cleanup;
        }
    }
    if (blk->flags & BLOOK_HAS_LV_MATRIX) {
        if (devmem_open_region(fd, CXD4132_MAT_LV_BASE_PA, 0x40u, 1, &r_lv) != 0) {
            rc = -16; goto cleanup;
        }
    }
    if (blk->flags & BLOOK_HAS_LUT3D) {
        if (devmem_open_region(fd, CXD4132_LUT3D_WEN_PA, 4u, 1, &r_wen) != 0) {
            rc = -17; goto cleanup;
        }
        for (int b = 0; b < 8; b++) {
            if (devmem_open_region(fd, CXD4132_LUT3D_BANKS[b].phys_addr,
                                   CXD4132_LUT3D_BANKS[b].word_count * 4u, 1, &r_banks[b]) != 0) {
                rc = -18; goto cleanup;
            }
        }
    }

    /* 1. Patch active writers atomically; roll back on any failure */
    for (int i = 0; i < 4; i++) {
        if (blk->flags & flag_bits[i]) {
            if (set_writer_patched(rw[i].ptr, sigs[i], 1) != 0) {
                rc = -20 - i;
                goto rollback;
            }
            patched[i] = 1;
        }
    }

    /* 2. Write Gamma SRAM + verify/write segment knot-count registers */
    if (blk->flags & BLOOK_HAS_GAMMA) {
        volatile uint32_t *gam  = (volatile uint32_t *)r_gam.ptr;
        volatile uint32_t *segs = (volatile uint32_t *)r_segs.ptr;
        for (uint32_t i = 0; i < BLOOK_GAMMA_SEG_COUNT; i++) segs[i] = blk->gamma_seg_counts[i];
        for (uint32_t i = 0; i < CXD4132_GAMMA_WORDS; i++)   gam[i]  = blk->gamma[i] & 0x3FFu;
        armv6_dsb();
    }

    /* 3. Write Main/Still 3x3 Color Matrix (optionally composed with stock matrix) */
    int32_t eff_main[9];
    if (blk->flags & BLOOK_HAS_MATRIX) {
        if ((blk->flags & BLOOK_MATRIX_COMPOSE) && snap && snap->magic == SNAP_MAGIC && snap->valid) {
            mat3_mul_q10_i32(blk->matrix_main, snap->matrix_main, eff_main);
        } else {
            for (int i = 0; i < 9; i++) eff_main[i] = blk->matrix_main[i];
        }
        volatile uint32_t *mat = (volatile uint32_t *)r_mat.ptr;
        for (uint32_t i = 0; i < CXD4132_MAT_MAIN_WORDS; i++) mat[i] = (uint32_t)eff_main[i];
        armv6_dsb();
    }

    /* 4. Write Live View 3x3 Color Matrix (packed 13-bit signed) */
    int16_t eff_lv[9];
    if (blk->flags & BLOOK_HAS_LV_MATRIX) {
        if ((blk->flags & BLOOK_MATRIX_COMPOSE) && snap && snap->magic == SNAP_MAGIC && snap->valid) {
            mat3_mul_q10_i16(blk->matrix_lv, snap->matrix_lv, eff_lv);
        } else {
            for (int i = 0; i < 9; i++) eff_lv[i] = blk->matrix_lv[i];
        }
        volatile uint32_t *lv = (volatile uint32_t *)r_lv.ptr;
        for (int row = 0; row < 3; row++) {
            uint32_t c0 = ((uint32_t)(uint16_t)eff_lv[row * 3 + 0]) & 0x1FFFu;
            uint32_t c1 = ((uint32_t)(uint16_t)eff_lv[row * 3 + 1]) & 0x1FFFu;
            uint32_t c2 = ((uint32_t)(uint16_t)eff_lv[row * 3 + 2]) & 0x1FFFu;
            uint32_t reg_pair = 2u + (uint32_t)(row * 2);
            uint32_t reg_tail = reg_pair + 1u;
            lv[reg_pair] = (lv[reg_pair] & 0xE000E000u) | (c0 << 16) | c1;
            lv[reg_tail] = (lv[reg_tail] & 0xE000FFFFu) | (c2 << 16);
        }
        armv6_dsb();
    }

    /* 5. Write 8-bank Hardware 3D LUT (always clear WEN=0) */
    if (blk->flags & BLOOK_HAS_LUT3D) {
        volatile uint32_t *wen = (volatile uint32_t *)r_wen.ptr;
        *wen = 1u;
        armv6_dsb();
        for (int b = 0; b < 8; b++) {
            volatile uint32_t *bk = (volatile uint32_t *)r_banks[b].ptr;
            uint32_t woff = CXD4132_LUT3D_BANKS[b].word_offset;
            uint32_t cnt  = CXD4132_LUT3D_BANKS[b].word_count;
            for (uint32_t i = 0; i < cnt; i++) bk[i] = blk->lut3d[woff + i];
        }
        armv6_dsb();
        *wen = 0u;
        armv6_dsb();
    }

    /* 6. Brief settle + MMIO readback check to confirm writers did not overwrite */
    sys_sleep_ms(60u);
    int rb_ok = 1;
    if (blk->flags & BLOOK_HAS_GAMMA) {
        const volatile uint32_t *gam = (const volatile uint32_t *)r_gam.ptr;
        if ((gam[0] & 0x3FFu) != (blk->gamma[0] & 0x3FFu) ||
            (gam[48] & 0x3FFu) != (blk->gamma[48] & 0x3FFu) ||
            (gam[95] & 0x3FFu) != (blk->gamma[95] & 0x3FFu)) {
            rb_ok = 0;
        }
    }
    if (blk->flags & BLOOK_HAS_MATRIX) {
        const volatile uint32_t *mat = (const volatile uint32_t *)r_mat.ptr;
        if ((int32_t)mat[0] != eff_main[0] || (int32_t)mat[4] != eff_main[4]) rb_ok = 0;
    }
    if (out_readback_ok) *out_readback_ok = rb_ok;
    goto cleanup;

rollback:
    for (int i = 0; i < 4; i++) {
        if (patched[i]) (void)set_writer_patched(rw[i].ptr, sigs[i], 0);
    }

cleanup:
    if (r_wen.ptr) {
        *(volatile uint32_t *)r_wen.ptr = 0u; /* M1: guarantee WEN is cleared */
        armv6_dsb();
    }
    for (int b = 0; b < 8; b++) devmem_close_region(&r_banks[b]);
    devmem_close_region(&r_wen);
    devmem_close_region(&r_lv);
    devmem_close_region(&r_mat);
    devmem_close_region(&r_segs);
    devmem_close_region(&r_gam);
    for (int i = 0; i < 4; i++) devmem_close_region(&rw[i]);
    sys_close(fd);
    return rc;
}

static inline int load_blook_file(const char *path, struct blook_v2 *out) {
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
    out->name[31] = '\0';
    return blook_validate(out);
}

static inline int save_snapshot_file(const char *path, const struct isp_snapshot *snap) {
    int fd = (int)sys_open(path, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, 0644);
    if (fd < 0) return -1;
    const uint8_t *src = (const uint8_t *)snap;
    uint32_t sent = 0;
    while (sent < sizeof(*snap)) {
        long n = sys_write(fd, src + sent, (uint32_t)(sizeof(*snap) - sent));
        if (n <= 0) { sys_close(fd); return -2; }
        sent += (uint32_t)n;
    }
    sys_close(fd);
    return 0;
}

static inline int load_snapshot_file(const char *path, struct isp_snapshot *snap) {
    int fd = (int)sys_open(path, SYS_O_RDONLY, 0);
    if (fd < 0) return -1;
    uint8_t *dst = (uint8_t *)snap;
    uint32_t got = 0;
    while (got < sizeof(*snap)) {
        long n = sys_read(fd, dst + got, (uint32_t)(sizeof(*snap) - got));
        if (n <= 0) break;
        got += (uint32_t)n;
    }
    sys_close(fd);
    if (got != sizeof(*snap) || snap->magic != SNAP_MAGIC || !snap->valid) return -2;
    return 0;
}

#endif /* ISP_ENGINE_H */
