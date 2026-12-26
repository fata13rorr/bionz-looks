/*
 * rx100_isp_test — Standalone, zero-libc ARMv6 RAM-only ISP probe & tester
 * for Sony DSC-RX100M2 (v1.10) over pmca-console serviceshell.
 *
 * Usage:
 *   rx100_isp_test probe-ddr    [avcam_pa_hex]              (read-only, DDR only: safe in USB mode)
 *   rx100_isp_test probe-mmio   [avcam_pa_hex]              (read-only; saves stock snapshot)
 *   rx100_isp_test apply        <file.blook> [avcam_pa_hex] (RAM-only; full readback check)
 *   rx100_isp_test restore      [avcam_pa_hex]              (un-patches writers & restores SRAM)
 *   rx100_isp_test run-detached-noop <delay_s> <duration_s> (does a detached child survive?)
 *   rx100_isp_test run-detached <file.blook> <delay_s> <duration_s> [avcam_pa_hex]
 *
 * Exit codes: 0 ok, 1 usage/environment, 2 DDR verification or .blook invalid,
 *             3 apply/restore refused, 4 applied but readback differed,
 *             5 MMIO read ok but stock snapshot rejected (not saved).
 */

#include <stdint.h>
#include "isp_engine.h"

#define STOCK_SNAP_PATH   "/tmp/rx100_stock_isp.bin"
#define DETACHED_LOG_PATH "/tmp/rx100_detached.log"
#define MAX_DETACHED_S    3600u

static const char *const BLOCK_NAMES[ISP_BLK_COUNT] = {
    "gamma", "mat_main", "mat_lv", "lut3d"
};

static int str_eq(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (*a == 0 && *b == 0);
}

/* Strict: rejects empty, trailing garbage and overflow */
static int parse_uint(const char *s, uint32_t base, uint32_t *out) {
    if (base == 16u && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    if (*s == 0) return -1;
    const uint32_t limit = (base == 16u) ? 0x0FFFFFFFu : 99999999u; /* no libgcc division */
    uint32_t v = 0;
    for (; *s; s++) {
        uint32_t d;
        if (*s >= '0' && *s <= '9') d = (uint32_t)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') d = (uint32_t)(*s - 'a' + 10);
        else if (*s >= 'A' && *s <= 'F') d = (uint32_t)(*s - 'A' + 10);
        else return -1;
        if (d >= base || v > limit) return -1;
        v = v * base + d;
    }
    *out = v;
    return 0;
}

static void put_words(int fd, const char *label, const uint32_t *w, uint32_t n) {
    tiny_puts_fd(fd, label);
    for (uint32_t i = 0; i < n; i++) {
        tiny_puts_fd(fd, " ");
        tiny_puthex_fd(fd, w[i]);
    }
    tiny_puts_fd(fd, "\n");
}

static void put_blocks(int fd, uint32_t mask) {
    for (int i = 0; i < ISP_BLK_COUNT; i++) {
        if (mask & (1u << i)) {
            tiny_puts_fd(fd, " ");
            tiny_puts_fd(fd, BLOCK_NAMES[i]);
        }
    }
}

/* "<what>: rc=0 (ok)" / "<what>: rc=-12 (...)" */
static void put_result(int fd, const char *what, int rc) {
    tiny_puts_fd(fd, what);
    tiny_puts_fd(fd, ": rc=");
    if (rc < 0) tiny_puts_fd(fd, "-");
    tiny_putdec_fd(fd, (uint32_t)(rc < 0 ? -rc : rc));
    tiny_puts_fd(fd, " (");
    tiny_puts_fd(fd, isp_strerror(rc));
    tiny_puts_fd(fd, ")\n");
}

static void put_readback(int fd, const struct isp_readback *rb) {
    tiny_puts_fd(fd, "  readback mismatch in:");
    put_blocks(fd, rb->bad_blocks);
    tiny_puts_fd(fd, "; words=");
    tiny_putdec_fd(fd, rb->bad_words);
    tiny_puts_fd(fd, "; first: ");
    tiny_puts_fd(fd, BLOCK_NAMES[rb->first_block]);
    tiny_puts_fd(fd, "[");
    tiny_putdec_fd(fd, rb->first_index);
    tiny_puts_fd(fd, "] want ");
    tiny_puthex_fd(fd, rb->first_want);
    tiny_puts_fd(fd, " got ");
    tiny_puthex_fd(fd, rb->first_got);
    tiny_puts_fd(fd, "\n");
}

/* RAM-only verification. Never maps 0xF4xxxxxx. Returns exit code; states valid if 0. */
static int do_probe_ddr(int out, uint32_t avcam_pa, int states[ISP_BLK_COUNT]) {
    static const char *const names[ISP_BLK_COUNT] = {
        "gamma_writer", "mat_main_writer", "mat_lv_writer", "lut3d_writer"
    };
    tiny_puts_fd(out, "[rx100_isp_test] DDR PROBE (read-only, no MMIO) avcam_pa=");
    tiny_puthex_fd(out, avcam_pa);
    tiny_puts_fd(out, "\n");
    if (!avcam_pa_in_bounds(avcam_pa)) {
        tiny_puts_fd(out, "ERROR: avcam_pa must be 4KB-aligned with the image inside memrsv "
                          "[0x82D90000..0x83D84000]\n");
        return 2;
    }
    int fd = (int)sys_open("/dev/mem", SYS_O_RDONLY | SYS_O_SYNC, 0);
    if (fd < 0) {
        tiny_puts_fd(out, "ERROR: failed to open /dev/mem (need root)\n");
        return 1;
    }
    int oril_rc = isp_verify_oril(fd, avcam_pa);
    tiny_puts_fd(out, "  ORIL header @ +0x04: ");
    tiny_puts_fd(out, (oril_rc == 0) ? "OK (ORIL)\n" : (oril_rc == -2) ? "MMAP FAILED\n" : "MISMATCH\n");
    int ok = isp_verify_all_writers(fd, avcam_pa, states);
    sys_close(fd);
    for (int i = 0; i < ISP_BLK_COUNT; i++) {
        tiny_puts_fd(out, "  ");
        tiny_puts_fd(out, names[i]);
        tiny_puts_fd(out, states[i] == 0   ? ": OK (stock v1.10 32B sig)\n"
                        : states[i] == 1   ? ": OK (patched bx lr)\n"
                        : states[i] == -10 ? ": MMAP FAILED\n"
                        : states[i] == -20 ? ": SKIPPED (no ORIL)\n"
                                           : ": MISMATCH\n");
    }
    tiny_puts_fd(out, ok == 0 ? "DDR OK\n" : "ERROR: DDR verification failed; do not touch the ISP\n");
    return ok == 0 ? 0 : 2;
}

static int do_probe_mmio(uint32_t avcam_pa) {
    int states[ISP_BLK_COUNT];
    int rc = do_probe_ddr(1, avcam_pa, states);
    if (rc != 0) return rc;

    int fd = (int)sys_open("/dev/mem", SYS_O_RDONLY | SYS_O_SYNC, 0);
    if (fd < 0) {
        tiny_puts_fd(2, "ERROR: failed to open /dev/mem (need root)\n");
        return 1;
    }
    /* Printed first: if the ISP is clock-gated the next access may kill us with SIGBUS */
    tiny_puts_fd(1, "[rx100_isp_test] MMIO PROBE (read-only); dying here = ISP clock-gated\n");
    struct isp_snapshot snap, scratch;
    int settled = isp_read_settled(fd, &snap, &scratch);
    if (settled == ISP_ERR_MAP_MMIO) {
        sys_close(fd);
        put_result(2, "ERROR: MMIO read", settled);
        return 1;
    }

    put_words(1, "  GammaSegs[0..8] @ 0xF4015494:", snap.gamma_segs, BLOOK_GAMMA_SEG_COUNT);
    static const uint8_t gidx[10] = {0, 4, 8, 16, 32, 48, 64, 80, 88, 95};
    uint32_t smp[10];
    for (int i = 0; i < 10; i++) smp[i] = snap.gamma[gidx[i]];
    put_words(1, "  Gamma samples (0,4,8,16,32,48,64,80,88,95):", smp, 10);

    struct devmem_region r;
    if (devmem_open_region(fd, CXD4132_GAMMA_CTRL_PA, 0x40u, 0, &r) == 0) {
        const volatile uint32_t *c = (const volatile uint32_t *)r.ptr;
        smp[0] = c[0]; smp[1] = c[1]; smp[2] = c[2]; smp[3] = c[14];
        put_words(1, "  GammaCtrl (0xF4015480 +0,+4,+8,+38):", smp, 4);
        devmem_close_region(&r);
    }
    put_words(1, "  MainMatrix[0..8] @ 0xF401550C:", (const uint32_t *)snap.matrix_main, 9);
    put_words(1, "  LVMatrixRaw[0..5] @ 0xF401C308:", snap.matrix_lv_raw, 6);
    if (devmem_open_region(fd, CXD4132_LUT3D_STAT_PA, 0x44u, 0, &r) == 0) {
        const volatile uint32_t *ls = (const volatile uint32_t *)r.ptr;
        smp[0] = ls[0]; smp[1] = ls[10]; smp[2] = ls[16];
        put_words(1, "  LUT3DStat (0xF4015D00,+0x28,WEN+0x40):", smp, 3);
        devmem_close_region(&r);
    }
    sys_close(fd);
    put_words(1, "  LUT3D[0..7]:", snap.lut3d, 8);

    int stock = 1;
    for (int i = 0; i < ISP_BLK_COUNT; i++) if (states[i] != 0) stock = 0;
    uint32_t bad = isp_snapshot_implausible(&snap);
    if (bad & (1u << ISP_BLK_LV)) {
        tiny_puts_fd(1, "  NOTE: live-view matrix idle/implausible (expected outside mode 9)\n");
    }
    if (settled != ISP_OK || !isp_snapshot_usable(&snap) || !stock) {
        tiny_puts_fd(1, "SNAPSHOT NOT SAVED:");
        if (settled != ISP_OK) tiny_puts_fd(1, " registers still changing;");
        if (!stock) tiny_puts_fd(1, " a writer is patched (run restore);");
        if (bad & ISP_REQUIRED_BLOCKS) {
            tiny_puts_fd(1, " implausible (idle ISP?):");
            put_blocks(1, bad & ISP_REQUIRED_BLOCKS);
        }
        tiny_puts_fd(1, "\n");
        return 5;
    }
    if (save_snapshot_file(STOCK_SNAP_PATH, &snap) != 0) {
        tiny_puts_fd(2, "ERROR: could not write " STOCK_SNAP_PATH "\n");
        return 1;
    }
    tiny_puts_fd(1, "  Saved stock ISP snapshot -> " STOCK_SNAP_PATH "\n");
    return 0;
}

/*
 * Fresh stock snapshot -> persist it -> apply. The snapshot file is written before the first
 * register write so `restore` keeps working even if this process dies half way.
 */
static int apply_look(int out, uint32_t pa, const struct blook_v2 *blk,
                      struct isp_snapshot *snap, struct isp_readback *rb) {
    struct isp_snapshot scratch;
    if (load_snapshot_file(STOCK_SNAP_PATH, snap) != 0) { snap->magic = 0; snap->valid = 0; }
    tiny_puts_fd(out, "  taking stock snapshot (touches MMIO)...\n");
    int rc = isp_take_stock_snapshot(pa, snap, &scratch, 0u);
    put_result(out, "  stock snapshot", rc);
    if (rc != ISP_OK) return 3;
    if (save_snapshot_file(STOCK_SNAP_PATH, snap) != 0) {
        tiny_puts_fd(out, "ERROR: could not write " STOCK_SNAP_PATH "; nothing applied\n");
        return 3;
    }
    rc = isp_apply_blook(pa, blk, snap, rb);
    put_result(out, "  apply", rc);
    if (rc != ISP_OK) return 3;
    if (rb->bad_words != 0u) {
        put_readback(out, rb);
        tiny_puts_fd(out, "WARN: applied, but MMIO readback differed (another writer may be active)\n");
        return 4;
    }
    tiny_puts_fd(out, "OK (all words read back; RAM-only)\n");
    return 0;
}

static int load_look(const char *path, struct blook_v2 *blk) {
    if (load_blook_file(path, blk) != 0) {
        tiny_puts_fd(2, "ERROR: missing or invalid .blook v2 file\n");
        return 2;
    }
    return 0;
}

static int do_apply(const char *path, uint32_t pa) {
    struct blook_v2 blk;
    if (load_look(path, &blk) != 0) return 2;
    tiny_puts_fd(1, "[rx100_isp_test] Applying look: ");
    tiny_puts_fd(1, blk.name);
    tiny_puts_fd(1, "\n");
    struct isp_snapshot snap;
    struct isp_readback rb;
    return apply_look(1, pa, &blk, &snap, &rb);
}

static int do_restore(uint32_t pa) {
    struct isp_snapshot snap;
    const struct isp_snapshot *sp = (load_snapshot_file(STOCK_SNAP_PATH, &snap) == 0) ? &snap : 0;
    int rc = isp_restore_stock(pa, sp);
    if (rc != ISP_OK) {
        put_result(2, "ERROR: restore", rc);
        return 3;
    }
    tiny_puts_fd(1, sp ? "Restored stock writers + stock ISP SRAM for the blocks that were patched.\n"
                       : "Restored stock writers (no snapshot file found; switch Creative Style to refresh SRAM).\n");
    return 0;
}

/* Every line is its own O_APPEND write, so the log shows the last step reached if we are killed */
static int open_log(void) {
    return (int)sys_open(DETACHED_LOG_PATH, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_APPEND, 0644);
}

static void log_ticks(int log, uint32_t secs, const char *what) {
    for (uint32_t t = 1; t <= secs; t++) {
        sys_sleep_ms(1000u);
        tiny_puts_fd(log, what);
        tiny_puts_fd(log, " ");
        tiny_putdec_fd(log, t);
        tiny_puts_fd(log, "/");
        tiny_putdec_fd(log, secs);
        tiny_puts_fd(log, "\n");
    }
}

/*
 * fork + setsid. In the parent: prints the child PID and returns -1 with *exit_code set.
 * In the child: returns the log fd; stdio is closed so the USB shell is not held open.
 */
static int detach(const char *title, int *exit_code) {
    int log = (int)sys_open(DETACHED_LOG_PATH, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, 0644);
    if (log < 0) {
        tiny_puts_fd(2, "ERROR: cannot create " DETACHED_LOG_PATH "\n");
        *exit_code = 1;
        return -1;
    }
    sys_close(log);

    long pid = sys_fork();
    if (pid < 0) {
        tiny_puts_fd(2, "ERROR: fork failed\n");
        *exit_code = 1;
        return -1;
    }
    if (pid > 0) {
        tiny_puts_fd(1, "Detached child PID ");
        tiny_putdec_fd(1, (uint32_t)pid);
        tiny_puts_fd(1, "; log: " DETACHED_LOG_PATH "\n");
        *exit_code = 0;
        return -1;
    }
    long sid = sys_setsid();
    log = open_log();
    if (log < 0) sys_exit_group(1);
    sys_close(0);
    sys_close(1);
    sys_close(2);
    tiny_puts_fd(log, title);
    tiny_puts_fd(log, " start pid=");
    tiny_putdec_fd(log, (uint32_t)sys_getpid());
    tiny_puts_fd(log, sid < 0 ? " setsid=FAILED\n" : " setsid=ok\n");
    return log;
}

static int do_detached_noop(uint32_t delay, uint32_t duration) {
    int code = 0;
    int log = detach("run-detached-noop", &code);
    if (log < 0) return code;
    log_ticks(log, delay, "delay");
    log_ticks(log, duration, "tick");
    tiny_puts_fd(log, "clean exit\n");
    sys_close(log);
    return 0;
}

static int do_detached(const char *path, uint32_t delay, uint32_t duration, uint32_t pa) {
    /* Everything that can fail without the ISP fails here, while the user is still connected */
    struct blook_v2 blk;
    int states[ISP_BLK_COUNT];
    int code = load_look(path, &blk);
    if (code != 0) return code;
    code = do_probe_ddr(1, pa, states);
    if (code != 0) return code;

    int log = detach("run-detached", &code);
    if (log < 0) return code;
    tiny_puts_fd(log, "look: ");
    tiny_puts_fd(log, blk.name);
    tiny_puts_fd(log, "\n");
    log_ticks(log, delay, "delay");

    code = do_probe_ddr(log, pa, states);
    if (code == 0) {
        struct isp_snapshot snap;
        struct isp_readback rb;
        code = apply_look(log, pa, &blk, &snap, &rb);
        if (code == 0 || code == 4) {
            log_ticks(log, duration, "hold");
            int rc = ISP_ERR_PATCH;
            for (int attempt = 0; attempt < 3 && rc != ISP_OK; attempt++) {
                if (attempt) sys_sleep_ms(200u);
                rc = isp_restore_stock(pa, &snap);
                put_result(log, "  auto-restore", rc);
            }
            if (rc != ISP_OK) code = 3;
        }
        (void)do_probe_ddr(log, pa, states); /* records that all writers are stock again */
    }
    tiny_puts_fd(log, "exit code ");
    tiny_putdec_fd(log, (uint32_t)code);
    tiny_puts_fd(log, "\n");
    sys_close(log);
    return code;
}

static int usage(const char *err) {
    if (err) {
        tiny_puts_fd(2, "ERROR: ");
        tiny_puts_fd(2, err);
        tiny_puts_fd(2, "\n");
    }
    tiny_puts_fd(1,
        "Usage:\n"
        "  rx100_isp_test probe-ddr  [avcam_pa_hex]\n"
        "  rx100_isp_test probe-mmio [avcam_pa_hex]\n"
        "  rx100_isp_test apply      <file.blook> [avcam_pa_hex]\n"
        "  rx100_isp_test restore    [avcam_pa_hex]\n"
        "  rx100_isp_test run-detached-noop <delay_s> <duration_s>\n"
        "  rx100_isp_test run-detached <file.blook> <delay_s> <duration_s> [avcam_pa_hex]\n");
    return 1;
}

static int parse_times(char **argv, uint32_t *delay, uint32_t *duration) {
    return parse_uint(argv[0], 10u, delay) == 0 && parse_uint(argv[1], 10u, duration) == 0 &&
           *delay <= MAX_DETACHED_S && *duration >= 1u && *duration <= MAX_DETACHED_S;
}

int main_c(int argc, char **argv) {
    if (argc < 2) return usage(0);
    const char *cmd = argv[1];
    uint32_t pa = RX100M2_AVCAM_DEFAULT_PA;
    uint32_t delay = 0, duration = 0;

    /* Index of the optional trailing [avcam_pa_hex]; 0 = command does not take one */
    int pa_idx = (str_eq(cmd, "probe-ddr") || str_eq(cmd, "probe-mmio") || str_eq(cmd, "restore")) ? 2
               : str_eq(cmd, "apply") ? 3
               : str_eq(cmd, "run-detached") ? 5 : 0;
    if (pa_idx != 0) {
        if (argc < pa_idx) return usage("missing argument");
        if (argc > pa_idx + 1) return usage("too many arguments");
        if (argc > pa_idx && parse_uint(argv[pa_idx], 16u, &pa) != 0) return usage("bad avcam_pa_hex");
    }

    if (str_eq(cmd, "probe-ddr")) {
        int states[ISP_BLK_COUNT];
        return do_probe_ddr(1, pa, states);
    }
    if (str_eq(cmd, "probe-mmio")) return do_probe_mmio(pa);
    if (str_eq(cmd, "apply"))      return do_apply(argv[2], pa);
    if (str_eq(cmd, "restore"))    return do_restore(pa);
    if (str_eq(cmd, "run-detached-noop")) {
        if (argc != 4 || !parse_times(&argv[2], &delay, &duration)) {
            return usage("need <delay_s 0..3600> <duration_s 1..3600>");
        }
        return do_detached_noop(delay, duration);
    }
    if (str_eq(cmd, "run-detached")) {
        if (!parse_times(&argv[3], &delay, &duration)) {
            return usage("need <delay_s 0..3600> <duration_s 1..3600>");
        }
        return do_detached(argv[2], delay, duration, pa);
    }
    if (str_eq(cmd, "probe")) return usage("`probe` was split: run probe-ddr first, then probe-mmio");
    return usage("unknown subcommand");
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
