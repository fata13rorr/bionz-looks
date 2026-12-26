#ifndef CXD4132_ISP_H
#define CXD4132_ISP_H

#include <stdint.h>

/*
 * Sony DSC-RX100M2 (v1.10) — CXD4132 CamCore Color Correction Hardware Map
 *
 * Verified from static disassembly of av-cam.bin (ORIL VA 0xC3441000).
 * Default physical base PA 0x83441000 (VA - 0x40000000); verify via /proc/iomem
 * or `rx100_isp_test probe` before patching.
 */

#define RX100M2_AVCAM_DEFAULT_PA  0x83441000u
#define RX100M2_AVCAM_VA_BASE     0xC3441000u

/* CamCore CC MMIO Base (physical) */
#define CXD4132_CC_BASE           0xF4000000u

/* Gamma SRAM: 96 x u32 (0x180 bytes) + 9 x u32 tail at +0x15494 */
#define CXD4132_GAMMA_PA          0xF4015300u
#define CXD4132_GAMMA_WORDS       96u

/* Main / Still 3x3 Color Matrix: 3 ctrl words at +0x15500, 9 x s16(u32) at +0x1550C */
#define CXD4132_MAT_MAIN_PA       0xF401550Cu
#define CXD4132_MAT_MAIN_WORDS    9u

/* Live View / Monitor 3x3 Color Matrix: packed 13-bit signed across +0x1C308..+0x1C31C */
#define CXD4132_MAT_LV_BASE_PA    0xF401C300u

/* 3D LUT write enable register (1 before bank writes, 0 after) */
#define CXD4132_LUT3D_WEN_PA      0xF4015D40u

/* 8 Hardware 3D LUT SRAM banks (total 405 words = 0x654 bytes) */
struct cxd4132_lut_bank {
    uint32_t phys_addr;
    uint32_t word_offset;
    uint32_t word_count;
};

static const struct cxd4132_lut_bank CXD4132_LUT3D_BANKS[8] = {
    { 0xF4017000u,   0u, 75u }, /* 0x12C bytes */
    { 0xF4017200u,  75u, 60u }, /* 0x0F0 bytes */
    { 0xF4017300u, 135u, 60u }, /* 0x0F0 bytes */
    { 0xF4017400u, 195u, 48u }, /* 0x0C0 bytes */
    { 0xF4017500u, 243u, 50u }, /* 0x0C8 bytes */
    { 0xF4017600u, 293u, 40u }, /* 0x0A0 bytes */
    { 0xF4017700u, 333u, 40u }, /* 0x0A0 bytes */
    { 0xF4017800u, 373u, 32u }, /* 0x080 bytes */
};

/* Offsets of av-cam.bin hardware writer functions from av-cam base */
#define RX100M2_OFF_GAMMA_WRITER       0x00344F94u /* VA 0xC3785F94 */
#define RX100M2_OFF_MAT_MAIN_WRITER    0x001385F4u /* VA 0xC35795F4 */
#define RX100M2_OFF_MAT_LV_WRITER      0x00137388u /* VA 0xC3578388 */
#define RX100M2_OFF_LUT3D_WRITER       0x00061DF8u /* VA 0xC34A2DF8 */

/* Thumb `bx lr` (2 bytes, little-endian) */
#define THUMB_BX_LR_B0 0x70u
#define THUMB_BX_LR_B1 0x47u

/* Exact 16-byte safety signatures from DSC-RX100M2 v1.10 av-cam.bin */
static const uint8_t SIG_GAMMA_WRITER[16] = {
    0x10, 0xb5, 0x01, 0x68, 0xff, 0x22, 0x04, 0x46,
    0x07, 0x48, 0x81, 0x32, 0xce, 0xf6, 0x50, 0xf8
};

static const uint8_t SIG_MAT_MAIN_WRITER[16] = {
    0x11, 0x49, 0x02, 0x78, 0x0a, 0x60, 0x42, 0x78,
    0x4a, 0x60, 0x82, 0x78, 0x8a, 0x60, 0x04, 0x22
};

static const uint8_t SIG_MAT_LV_WRITER[16] = {
    0x9f, 0x49, 0x10, 0xb4, 0x8b, 0x68, 0x04, 0x88,
    0x9e, 0x4a, 0xe4, 0x04, 0x13, 0x40, 0xe4, 0x08
};

static const uint8_t SIG_LUT3D_WRITER[16] = {
    0x70, 0xb5, 0x04, 0x46, 0x2a, 0x4d, 0x01, 0x20,
    0x28, 0x60, 0xff, 0x22, 0x29, 0x48, 0x61, 0x68
};

#endif /* CXD4132_ISP_H */
