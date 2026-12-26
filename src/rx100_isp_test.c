/*
 * rx100_isp_test — Standalone, zero-libc ARMv6 RAM-only ISP probe & tester
 * for Sony DSC-RX100M2 (v1.10) over pmca-console serviceshell.
 *
 * Usage:
 *   rx100_isp_test probe   [avcam_pa_hex]              (100% read-only; saves stock snapshot)
 *   rx100_isp_test apply   <file.blook> [avcam_pa_hex] (RAM-only; verifies 32B sigs + readback)
 *   rx100_isp_test restore [avcam_pa_hex]              (un-patches writers & restores stock SRAM)
 */

#include <stdint.h>
#include "isp_engine.h"

#define STOCK_SNAP_PATH "/tmp/rx100_stock_isp.bin"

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

    if (!avcam_pa_in_bounds(avcam_pa)) {
        tiny_puts_fd(2, "ERROR: avcam_pa must be 4KB-aligned inside memrsv [0x82D90000..0x83D84000]\n");
        return 1;
    }

    int fd = (int)sys_open("/dev/mem", SYS_O_RDONLY | SYS_O_SYNC, 0);
    if (fd < 0) {
        tiny_puts_fd(2, "ERROR: failed to open /dev/mem (need root)\n");
        return 1;
    }

    int oril_rc = isp_verify_oril(fd, avcam_pa);
    tiny_puts_fd(1, "  ORIL header @ +0x04: ");
    tiny_puts_fd(1, (oril_rc == 0) ? "OK (ORIL)\n" : "MISMATCH\n");

    int states[4];
    int ok = isp_verify_all_writers(fd, avcam_pa, states);
    const char *names[4] = { "gamma_writer", "mat_main_writer", "mat_lv_writer", "lut3d_writer" };
    for (int i = 0; i < 4; i++) {
        tiny_puts_fd(1, "  ");
        tiny_puts_fd(1, names[i]);
        tiny_puts_fd(1, ": ");
        if (states[i] == 0) tiny_puts_fd(1, "OK (stock v1.10 32B sig)\n");
        else if (states[i] == 1) tiny_puts_fd(1, "OK (patched bx lr)\n");
        else tiny_puts_fd(1, "MISMATCH\n");
    }

    /* Dump full live ISP registers (M4 calibration capture) */
    struct isp_snapshot snap;
    if (isp_capture_snapshot(fd, &snap) == 0) {
        tiny_puts_fd(1, "  GammaSegs[0..8] @ 0xF4015494:");
        for (int i = 0; i < 9; i++) {
            tiny_puts_fd(1, " ");
            tiny_puthex_fd(1, snap.gamma_segs[i]);
        }
        tiny_puts_fd(1, "\n");

        /* Sample gamma knots at segment boundaries (0,4,8,16,32,48,64,80,88,95) */
        const uint32_t gidx[10] = {0, 4, 8, 16, 32, 48, 64, 80, 88, 95};
        tiny_puts_fd(1, "  Gamma samples (0,4,8,16,32,48,64,80,88,95):");
        for (int i = 0; i < 10; i++) {
            tiny_puts_fd(1, " ");
            tiny_puthex_fd(1, snap.gamma[gidx[i]]);
        }
        tiny_puts_fd(1, "\n");

        tiny_puts_fd(1, "  MainMatrix[0..8] @ 0xF401550C:");
        for (int i = 0; i < 9; i++) {
            tiny_puts_fd(1, " ");
            tiny_puthex_fd(1, (uint32_t)snap.matrix_main[i]);
        }
        tiny_puts_fd(1, "\n");

        tiny_puts_fd(1, "  LVMatrixRaw[0..5] @ 0xF401C308:");
        for (int i = 0; i < 6; i++) {
            tiny_puts_fd(1, " ");
            tiny_puthex_fd(1, snap.matrix_lv_raw[i]);
        }
        tiny_puts_fd(1, "\n");

        tiny_puts_fd(1, "  LUT3D[0..7]:");
        for (int i = 0; i < 8; i++) {
            tiny_puts_fd(1, " ");
            tiny_puthex_fd(1, snap.lut3d[i]);
        }
        tiny_puts_fd(1, "\n");

        /* Save stock snapshot only if all writers are currently stock */
        if (ok == 0 && states[0] == 0 && states[1] == 0 && states[2] == 0 && states[3] == 0) {
            if (save_snapshot_file(STOCK_SNAP_PATH, &snap) == 0) {
                tiny_puts_fd(1, "  Saved stock ISP snapshot -> " STOCK_SNAP_PATH "\n");
            }
        }
    }

    /* Dump Gamma control (0xF4015480) and LUT3D status/WEN (0xF4015D00..40) */
    struct devmem_region r_ctrl = {0}, r_lstat = {0};
    if (devmem_open_region(fd, CXD4132_GAMMA_CTRL_PA, 0x40u, 0, &r_ctrl) == 0) {
        const volatile uint32_t *c = (const volatile uint32_t *)r_ctrl.ptr;
        tiny_puts_fd(1, "  GammaCtrl (0xF4015480 +0,+4,+8,+38):");
        tiny_puts_fd(1, " "); tiny_puthex_fd(1, c[0]);
        tiny_puts_fd(1, " "); tiny_puthex_fd(1, c[1]);
        tiny_puts_fd(1, " "); tiny_puthex_fd(1, c[2]);
        tiny_puts_fd(1, " "); tiny_puthex_fd(1, c[14]);
        tiny_puts_fd(1, "\n");
        devmem_close_region(&r_ctrl);
    }
    if (devmem_open_region(fd, CXD4132_LUT3D_STAT_PA, 0x48u, 0, &r_lstat) == 0) {
        const volatile uint32_t *ls = (const volatile uint32_t *)r_lstat.ptr;
        tiny_puts_fd(1, "  LUT3DStat (0xF4015D00,+0x28,WEN+0x40):");
        tiny_puts_fd(1, " "); tiny_puthex_fd(1, ls[0]);
        tiny_puts_fd(1, " "); tiny_puthex_fd(1, ls[10]);
        tiny_puts_fd(1, " "); tiny_puthex_fd(1, ls[16]);
        tiny_puts_fd(1, "\n");
        devmem_close_region(&r_lstat);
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
        struct blook_v2 blk;
        int rc = load_blook_file(argv[2], &blk);
        if (rc != 0) {
            tiny_puts_fd(2, "ERROR: invalid .blook v2 file\n");
            return 2;
        }
        blk.name[31] = '\0';

        struct isp_snapshot snap;
        snap.magic = 0; snap.valid = 0;
        int had_snap = (load_snapshot_file(STOCK_SNAP_PATH, &snap) == 0);

        tiny_puts_fd(1, "[rx100_isp_test] Applying look: ");
        tiny_puts_fd(1, blk.name);
        tiny_puts_fd(1, "\n");

        int rb_ok = 0;
        rc = isp_apply_blook(pa, &blk, &snap, &rb_ok);
        if (rc != 0) {
            tiny_puts_fd(2, "ERROR: isp_apply_blook refused (run probe first)\n");
            return 3;
        }
        if (!had_snap && snap.magic == SNAP_MAGIC && snap.valid) {
            (void)save_snapshot_file(STOCK_SNAP_PATH, &snap);
        }
        tiny_puts_fd(1, rb_ok ? "OK (readback verified; RAM-only)\n"
                              : "WARN: applied, but MMIO readback differed (writer may still be active)\n");
        return rb_ok ? 0 : 4;
    }
    if (str_eq(argv[1], "restore")) {
        if (argc >= 3) pa = parse_hex(argv[2]);
        struct isp_snapshot snap;
        snap.magic = 0; snap.valid = 0;
        const struct isp_snapshot *sp = (load_snapshot_file(STOCK_SNAP_PATH, &snap) == 0) ? &snap : 0;
        int rc = isp_restore_stock(pa, sp);
        if (rc == 0) {
            tiny_puts_fd(1, sp ? "Restored stock writers + stock ISP SRAM snapshot.\n"
                               : "Restored stock writers (no snapshot file found; switch Creative Style to refresh SRAM).\n");
            return 0;
        }
        tiny_puts_fd(2, "ERROR: isp_restore_stock failed\n");
        return 3;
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
