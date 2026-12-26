#ifndef BLOOK_FORMAT_H
#define BLOOK_FORMAT_H

#include <stdint.h>

#define BLOOK_MAGIC_0 'B'
#define BLOOK_MAGIC_1 'L'
#define BLOOK_MAGIC_2 'O'
#define BLOOK_MAGIC_3 'K'

#define BLOOK_VERSION 2u

#define BLOOK_HAS_GAMMA       (1u << 0)
#define BLOOK_HAS_MATRIX      (1u << 1)
#define BLOOK_HAS_LUT3D       (1u << 2)
#define BLOOK_HAS_LV_MATRIX   (1u << 3)
#define BLOOK_MATRIX_COMPOSE  (1u << 4) /* Multiply look matrix x stock matrix */

#define BLOOK_VALID_FLAGS (BLOOK_HAS_GAMMA | BLOOK_HAS_MATRIX | BLOOK_HAS_LUT3D | \
                           BLOOK_HAS_LV_MATRIX | BLOOK_MATRIX_COMPOSE)

#define BLOOK_GAMMA_COUNT     96u
#define BLOOK_GAMMA_SEG_COUNT 9u
#define BLOOK_LUT3D_COUNT     405u

/*
 * Packed 2,144-byte binary look format (BLOK v2) produced by tools/cube_to_blook.py.
 *
 * 3D LUT SRAM word packing (verified against av-cam.bin Create3DLUT):
 *   bits [22:16] = dY  (7-bit signed, [-64, +63], scale 1/256)
 *   bits [14: 8] = dCb (7-bit signed, [-64, +63], scale 0.75/256)
 *   bits [ 6: 0] = dCr (7-bit signed, [-64, +63], scale 0.75/256)
 */
struct __attribute__((packed)) blook_v2 {
    uint8_t  magic[4];
    uint32_t version;
    uint32_t flags;
    char     name[32];                          /* Always NUL-terminated (name[31] == 0) */
    uint32_t gamma_seg_counts[BLOOK_GAMMA_SEG_COUNT]; /* Log2 knot counts at 0xF4015494 */
    uint32_t gamma[BLOOK_GAMMA_COUNT];          /* 96 x 10-bit (0..1023) at 0xF4015300 */
    int32_t  matrix_main[9];                    /* 3x3 Q10 (1024 = 1.0), [-4096..4095] */
    int16_t  matrix_lv[9];                      /* 3x3 Q10 signed 13-bit, [-4096..4095] */
    uint16_t reserved_pad;
    uint32_t lut3d[BLOOK_LUT3D_COUNT];          /* 405 pre-scattered 8-bank words */
    uint32_t crc32;                             /* IEEE 802.3 CRC32 of preceding bytes */
};

typedef char blook_size_check[(sizeof(struct blook_v2) == 2144) ? 1 : -1];

static inline uint32_t blook_crc32(const uint8_t *buf, uint32_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= (uint32_t)buf[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static inline int blook_validate(const struct blook_v2 *blk) {
    if (blk->magic[0] != BLOOK_MAGIC_0 || blk->magic[1] != BLOOK_MAGIC_1 ||
        blk->magic[2] != BLOOK_MAGIC_2 || blk->magic[3] != BLOOK_MAGIC_3) {
        return -1;
    }
    if (blk->version != BLOOK_VERSION) {
        return -2;
    }
    if ((blk->flags & ~BLOOK_VALID_FLAGS) != 0u) {
        return -3;
    }
    if (blk->reserved_pad != 0u) {
        return -4;
    }
    if (blk->name[31] != '\0') {
        return -5;
    }
    uint32_t calc = blook_crc32((const uint8_t *)blk, (uint32_t)(sizeof(*blk) - 4));
    if (calc != blk->crc32) {
        return -6;
    }
    /* Validate gamma segment counts sum to 96 knots */
    if (blk->flags & BLOOK_HAS_GAMMA) {
        uint32_t knot_sum = 0;
        for (uint32_t i = 0; i < BLOOK_GAMMA_SEG_COUNT; i++) {
            if (blk->gamma_seg_counts[i] > 6u) return -7;
            knot_sum += (1u << blk->gamma_seg_counts[i]);
        }
        if (knot_sum != BLOOK_GAMMA_COUNT) return -7;
        for (uint32_t i = 0; i < BLOOK_GAMMA_COUNT; i++) {
            if (blk->gamma[i] > 1023u) return -8;
        }
    }
    /* Validate 13-bit signed range [-4096, 4095] on matrices */
    if (blk->flags & BLOOK_HAS_MATRIX) {
        for (int i = 0; i < 9; i++) {
            if (blk->matrix_main[i] < -4096 || blk->matrix_main[i] > 4095) return -9;
        }
    }
    if (blk->flags & BLOOK_HAS_LV_MATRIX) {
        for (int i = 0; i < 9; i++) {
            if (blk->matrix_lv[i] < -4096 || blk->matrix_lv[i] > 4095) return -10;
        }
    }
    /* Validate LUT words have no stray high bits outside [22:16],[14:8],[6:0] */
    if (blk->flags & BLOOK_HAS_LUT3D) {
        for (uint32_t i = 0; i < BLOOK_LUT3D_COUNT; i++) {
            if ((blk->lut3d[i] & ~0x007F7F7Fu) != 0u) return -11;
        }
    }
    return 0;
}

#endif /* BLOOK_FORMAT_H */
