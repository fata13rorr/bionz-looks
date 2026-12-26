/*
 * rx100_isp_test — Standalone, zero-libc ARMv6 RAM-only ISP probe & tester
 * for Sony DSC-RX100M2 (v1.10) over pmca-console serviceshell.
 *
 * Usage:
 *   rx100_isp_test probe   [avcam_pa_hex]   (100% read-only: checks sigs & dumps live SRAM)
 *   rx100_isp_test apply   <file.blook> [avcam_pa_hex]
 *   rx100_isp_test restore [avcam_pa_hex]
 */

#include <stdint.h>
#include "isp_engine.h"

static int str_eq(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (*a == 0 && *b == 0);
}

static uint32_t parse_hex(const char *s) {
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    uint32_t v = 0;
    while (*s) {
        char c = *s++;
        uint32_t d = 0;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else break;
        v = (v << 4) | d;
    }
    return v;
}

static int do_probe(uint32_t avcam_pa) {
    tiny_puts_fd(1, "[rx100_isp_test] READ-ONLY PROBE avcam_pa=");
    tiny_puthex_fd(1, avcam_pa);
    tiny_puts_fd(1, "\n");

    int fd = (int)sys_open("/dev/mem", SYS_O_RDONLY | SYS_O_SYNC, 0);
    if (fd < 0) {
        tiny_puts_fd(2, "ERROR: failed to open /dev/mem (need root)\n");
        return 1;
    }

    int states[4];
    int ok = isp_verify_all_writers(fd, avcam_pa, states);
    const char *names[4] = { "gamma_writer", "mat_main_writer", "mat_lv_writer", "lut3d_writer" };
    for (int i = 0; i < 4; i++) {
        tiny_puts_fd(1, "  ");
        tiny_puts_fd(1, names[i]);
        tiny_puts_fd(1, ": ");
        if (states[i] == 0) tiny_puts_fd(1, "OK (stock v1.10)\n");
        else if (states[i] == 1) tiny_puts_fd(1, "OK (patched bx lr)\n");
        else tiny_puts_fd(1, "MISMATCH\n");
    }

    /* Read first 8 words of live Gamma SRAM (0xF4015300) */
    void *base = 0; uint32_t mlen = 0;
    volatile uint32_t *gam = (volatile uint32_t *)devmem_map(fd, CXD4132_GAMMA_PA, 32u, 0, &base, &mlen);
    if (gam) {
        tiny_puts_fd(1, "  Gamma[0..7] @ 0xF4015300:");
        for (int i = 0; i < 8; i++) {
            tiny_puts_fd(1, " ");
            tiny_puthex_fd(1, gam[i]);
        }
        tiny_puts_fd(1, "\n");
        sys_munmap(base, mlen);
    }

    /* Read Main 3x3 Matrix (0xF401550C) */
    volatile uint32_t *mat = (volatile uint32_t *)devmem_map(fd, CXD4132_MAT_MAIN_PA, 36u, 0, &base, &mlen);
    if (mat) {
        tiny_puts_fd(1, "  MainMatrix[0..8] @ 0xF401550C:");
        for (int i = 0; i < 9; i++) {
            tiny_puts_fd(1, " ");
            tiny_puthex_fd(1, mat[i]);
        }
        tiny_puts_fd(1, "\n");
        sys_munmap(base, mlen);
    }

    sys_close(fd);
    return (ok == 0) ? 0 : 2;
}

int main_c(int argc, char **argv) {
    if (argc < 2) {
        tiny_puts_fd(1,
            "Usage:\n"
            "  rx100_isp_test probe   [avcam_pa_hex]\n"
            "  rx100_isp_test apply   <file.blook> [avcam_pa_hex]\n"
            "  rx100_isp_test restore [avcam_pa_hex]\n");
        return 1;
    }

    uint32_t pa = RX100M2_AVCAM_DEFAULT_PA;
    if (str_eq(argv[1], "probe")) {
        if (argc >= 3) pa = parse_hex(argv[2]);
        return do_probe(pa);
    }
    if (str_eq(argv[1], "apply")) {
        if (argc < 3) {
            tiny_puts_fd(2, "ERROR: missing .blook file path\n");
            return 1;
        }
        if (argc >= 4) pa = parse_hex(argv[3]);
        struct blook_v1 blk;
        int rc = load_blook_file(argv[2], &blk);
        if (rc != 0) {
            tiny_puts_fd(2, "ERROR: invalid .blook file\n");
            return 2;
        }
        tiny_puts_fd(1, "[rx100_isp_test] Applying look: ");
        tiny_puts_fd(1, blk.name);
        tiny_puts_fd(1, "\n");
        rc = isp_apply_blook(pa, &blk);
        if (rc != 0) {
            tiny_puts_fd(2, "ERROR: isp_apply_blook refused (check probe output)\n");
            return 3;
        }
        tiny_puts_fd(1, "OK (RAM-only; run restore or power-off to revert)\n");
        return 0;
    }
    if (str_eq(argv[1], "restore")) {
        if (argc >= 3) pa = parse_hex(argv[2]);
        int rc = isp_restore_stock(pa);
        tiny_puts_fd(1, (rc == 0) ? "Restored stock av-cam writer prologues.\n"
                                  : "ERROR: failed to open /dev/mem\n");
        return (rc == 0) ? 0 : 3;
    }
    tiny_puts_fd(2, "ERROR: unknown subcommand\n");
    return 1;
}

#if defined(__arm__)
__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "ldr r0, [sp]\n"
        "add r1, sp, #4\n"
        "bl main_c\n"
        "mov r7, #248\n"
        "svc #0\n"
    );
}
#else
int main(int argc, char **argv) { return main_c(argc, argv); }
#endif
