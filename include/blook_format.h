#ifndef BLOOK_FORMAT_H
#define BLOOK_FORMAT_H

#include <stdint.h>

#define BLOOK_MAGIC_0 'B'
#define BLOOK_MAGIC_1 'L'
#define BLOOK_MAGIC_2 'O'
#define BLOOK_MAGIC_3 'K'

#define BLOOK_VERSION 1u

#define BLOOK_HAS_GAMMA     (1u << 0)
#define BLOOK_HAS_MATRIX    (1u << 1)
#define BLOOK_HAS_LUT3D     (1u << 2)
#define BLOOK_HAS_LV_MATRIX (1u << 3)

#define BLOOK_GAMMA_COUNT 96u
#define BLOOK_LUT3D_COUNT 405u

/* Packed 2,108-byte binary look format produced by tools/cube_to_blook.py */
struct __attribute__((packed)) blook_v1 {
    uint8_t  magic[4];
    uint32_t version;
    uint32_t flags;
    char     name[32];
    uint32_t gamma[BLOOK_GAMMA_COUNT];      /* 96 x 10-bit (0..1023) */
    int32_t  matrix_main[9];                /* 3x3 Q10 (1024 = 1.0) */
    int16_t  matrix_lv[9];                  /* 3x3 Q10 signed 13-bit */
    uint16_t reserved_pad;
    uint32_t lut3d[BLOOK_LUT3D_COUNT];      /* 405 pre-scattered 8-bank words */
    uint32_t crc32;                         /* IEEE 802.3 CRC32 of preceding bytes */
};

typedef char blook_size_check[(sizeof(struct blook_v1) == 2108) ? 1 : -1];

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

static inline int blook_validate(const struct blook_v1 *blk) {
    if (blk->magic[0] != BLOOK_MAGIC_0 || blk->magic[1] != BLOOK_MAGIC_1 ||
        blk->magic[2] != BLOOK_MAGIC_2 || blk->magic[3] != BLOOK_MAGIC_3) {
        return -1;
    }
    if (blk->version != BLOOK_VERSION) {
        return -2;
    }
    uint32_t calc = blook_crc32((const uint8_t *)blk, (uint32_t)(sizeof(*blk) - 4));
    if (calc != blk->crc32) {
        return -3;
    }
    return 0;
}

#endif /* BLOOK_FORMAT_H */
