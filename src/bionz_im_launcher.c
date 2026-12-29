/*
 * bionz_im_launcher — Tiny (~2 KB), zero-libc static ARMv6 wrapper for Sony's im.elf.
 *
 * Installed at /tmp/bionz_bin/im.elf with PATH=/tmp/bionz_bin:/sbin:/bin:/usr/sbin:/usr/bin
 * in /setting/env.txt (warm.mode=0).
 *
 * Safety guarantees:
 *   1. Zero dynamic libraries, zero LD_PRELOAD — cannot crash libsonyld.so.
 *   2. /sbin/init starts /usr/bin/sen.elf (USB recovery) and /usr/bin/bootin.elf by
 *      absolute path, so USB recovery is NEVER affected by PATH.
 *   3. Parent ALWAYS unconditionally execve()'s stock /usr/bin/im.elf with exact argv/envp.
 *   4. Detached grandchild checks SD-card kill switches (/mnt/LOOKS/DISABLE,
 *      /mnt/BIONZ_DISABLE) and /tmp/bionz_disable before starting /tmp/rx100_isp_test hud-boot.
 */

#include <stdint.h>
#include "linux_eabi_sys.h"

static int file_exists(const char *path) {
    int fd = (int)sys_open(path, SYS_O_RDONLY, 0);
    if (fd >= 0) {
        sys_close(fd);
        return 1;
    }
    return 0;
}

static void spawn_bionz_hud_detached(char **envp) {
    if (file_exists("/tmp/bionz_disable")) return;
    if (!file_exists("/tmp/rx100_isp_test")) return;

    long p1 = sys_fork();
    if (p1 < 0) return;
    if (p1 > 0) {
        /* Reap immediate child so im.elf never inherits a zombie */
        int st = 0;
        (void)sys_wait4((int)p1, &st, 0, 0);
        return;
    }

    (void)sys_setsid();
    long p2 = sys_fork();
    if (p2 != 0) {
        sys_exit_group(0);
    }

    /* Detached grandchild: never hold bootin.elf/im.elf stdio */
    int devnull = (int)sys_open("/dev/null", SYS_O_RDWR, 0);
    if (devnull >= 0) {
        (void)sys_dup2(devnull, 0);
        (void)sys_dup2(devnull, 1);
        (void)sys_dup2(devnull, 2);
        if (devnull > 2) sys_close(devnull);
    } else {
        sys_close(0);
        sys_close(1);
        sys_close(2);
    }

    /* Wait 3.5s for im.elf to start up and mount the SD card (/mnt) */
    sys_sleep_ms(3500u);

    /* Physical SD-card & internal kill switches */
    if (file_exists("/tmp/bionz_disable") ||
        file_exists("/mnt/LOOKS/DISABLE") ||
        file_exists("/mnt/looks/disable") ||
        file_exists("/mnt/BIONZ_DISABLE")) {
        sys_exit_group(0);
    }

    char *hud_argv[3] = {
        (char *)"/tmp/rx100_isp_test",
        (char *)"hud-boot",
        0
    };
    (void)sys_execve("/tmp/rx100_isp_test", hud_argv, envp);
    sys_exit_group(1);
}

int launcher_main(int argc, char **argv, char **envp) {
    (void)argc;
    spawn_bionz_hud_detached(envp);
    (void)sys_execve("/usr/bin/im.elf", argv, envp);
    return 127;
}

#if defined(__arm__)
__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "ldr r0, [sp]\n"
        "add r1, sp, #4\n"
        "add r2, r0, #1\n"
        "add r2, r1, r2, lsl #2\n"
        "bl launcher_main\n"
        "mov r7, #248\n"
        "svc #0\n"
    );
}
#else
int main(int argc, char **argv, char **envp) {
    return launcher_main(argc, argv, envp);
}
#endif
