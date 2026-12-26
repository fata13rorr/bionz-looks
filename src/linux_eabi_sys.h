#ifndef LINUX_EABI_SYS_H
#define LINUX_EABI_SYS_H

/*
 * Zero-libc ARM Linux EABI (2.6.29 compatible) raw syscall wrappers.
 * Avoids any dependency on glibc vs libsonyc.so symbol versions.
 */

#include <stdint.h>

#define SYS_O_RDONLY 0
#define SYS_O_WRONLY 1
#define SYS_O_RDWR   2
#define SYS_O_CREAT  0100
#define SYS_O_TRUNC  01000
#define SYS_O_APPEND 02000
#define SYS_O_DIRECTORY 040000
#define SYS_O_SYNC   04010000

struct sys_dirent64 {
    uint64_t d_ino;
    int64_t  d_off;
    uint16_t d_reclen;
    uint8_t  d_type;
    char     d_name[1];
};

#define SYS_PROT_READ  1
#define SYS_PROT_WRITE 2
#define SYS_MAP_SHARED 1
#define SYS_MAP_FAILED ((void *)-1)

struct sys_timespec {
    long tv_sec;
    long tv_nsec;
};

#if defined(__arm__)

static inline long sys_call1(long nr, long a0) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7) : "memory");
    return r0;
}

static inline long sys_call2(long nr, long a0, long a1) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1) : "memory");
    return r0;
}

static inline long sys_call3(long nr, long a0, long a1, long a2) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    register long r2 __asm__("r2") = a2;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory");
    return r0;
}

static inline long sys_call4(long nr, long a0, long a1, long a2, long a3) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    register long r2 __asm__("r2") = a2;
    register long r3 __asm__("r3") = a3;
    __asm__ volatile("svc #0"
                     : "+r"(r0)
                     : "r"(r7), "r"(r1), "r"(r2), "r"(r3)
                     : "memory");
    return r0;
}

static inline long sys_call6(long nr, long a0, long a1, long a2, long a3, long a4, long a5) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    register long r2 __asm__("r2") = a2;
    register long r3 __asm__("r3") = a3;
    register long r4 __asm__("r4") = a4;
    register long r5 __asm__("r5") = a5;
    __asm__ volatile("svc #0"
                     : "+r"(r0)
                     : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5)
                     : "memory");
    return r0;
}

static inline long sys_call0(long nr) {
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = 0;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7) : "memory");
    return r0;
}

/* ARM EABI: fork=2, execve=11, getpid=20, kill=37, pipe=42, dup2=63, setsid=66, wait4=114 */
static inline long sys_fork(void)   { return sys_call0(2); }
static inline long sys_getpid(void) { return sys_call0(20); }
static inline long sys_setsid(void) { return sys_call0(66); }
static inline long sys_kill(int pid, int sig) { return sys_call2(37, pid, sig); }
static inline long sys_pipe(int pfd[2]) { return sys_call1(42, (long)pfd); }
static inline long sys_dup2(int oldfd, int newfd) { return sys_call2(63, oldfd, newfd); }
static inline long sys_execve(const char *path, char *const argv[], char *const envp[]) {
    return sys_call3(11, (long)path, (long)argv, (long)envp);
}
static inline long sys_wait4(int pid, int *status, int options, void *rusage) {
    return sys_call4(114, pid, (long)status, options, (long)rusage);
}

static inline long sys_read(int fd, void *buf, uint32_t len) {
    return sys_call3(3, fd, (long)buf, (long)len);
}

static inline long sys_write(int fd, const void *buf, uint32_t len) {
    return sys_call3(4, fd, (long)buf, (long)len);
}

static inline long sys_open(const char *path, int flags, int mode) {
    return sys_call3(5, (long)path, flags, mode);
}

static inline long sys_close(int fd) {
    return sys_call1(6, fd);
}

static inline long sys_getdents64(int fd, void *buf, uint32_t len) {
    return sys_call3(217, fd, (long)buf, (long)len);
}

static inline void *sys_mmap2(void *addr, uint32_t len, int prot, int flags, int fd, uint32_t pgoff) {
    long r = sys_call6(192, (long)addr, (long)len, prot, flags, fd, (long)pgoff);
    if ((unsigned long)r > (unsigned long)-4096L) {
        return SYS_MAP_FAILED;
    }
    return (void *)r;
}

static inline long sys_munmap(void *addr, uint32_t len) {
    return sys_call2(91, (long)addr, (long)len);
}

static inline long sys_nanosleep(const struct sys_timespec *req, struct sys_timespec *rem) {
    return sys_call2(162, (long)req, (long)rem);
}

static inline long sys_sched_setaffinity(int pid, uint32_t cpusetsize, const uint32_t *mask) {
    return sys_call3(241, pid, (long)cpusetsize, (long)mask);
}

static inline long sys_sched_getaffinity(int pid, uint32_t cpusetsize, uint32_t *mask) {
    return sys_call3(242, pid, (long)cpusetsize, (long)mask);
}

static inline void sys_cacheflush(void *start, void *end) {
    (void)sys_call3(0x0f0002L, (long)start, (long)end, 0);
}

/* ARMv6 Data Synchronization Barrier & Data Memory Barrier (CP15) */
static inline void armv6_dsb(void) {
    uint32_t zero = 0;
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" :: "r"(zero) : "memory");
}

static inline void armv6_dmb(void) {
    uint32_t zero = 0;
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 5" :: "r"(zero) : "memory");
}

static inline void sys_exit_group(int code) {
    sys_call1(248, code);
    for (;;) {}
}

#else
/* Host fallback stubs so headers stay syntax-checkable on x86_64/arm64 hosts */
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
static inline long sys_fork(void)   { return fork(); }
static inline long sys_getpid(void) { return getpid(); }
static inline long sys_setsid(void) { return setsid(); }
static inline long sys_kill(int pid, int sig) { return kill(pid, sig); }
static inline long sys_pipe(int pfd[2]) { return pipe(pfd); }
static inline long sys_dup2(int oldfd, int newfd) { return dup2(oldfd, newfd); }
static inline long sys_execve(const char *p, char *const argv[], char *const envp[]) {
    return execve(p, argv, envp);
}
static inline long sys_wait4(int pid, int *st, int opt, void *ru) {
    (void)ru; return waitpid(pid, st, opt);
}
static inline long sys_read(int fd, void *buf, uint32_t len) { return read(fd, buf, len); }
static inline long sys_write(int fd, const void *buf, uint32_t len) { return write(fd, buf, len); }
static inline long sys_open(const char *path, int flags, int mode) { return open(path, flags, mode); }
static inline long sys_close(int fd) { return close(fd); }
static inline long sys_getdents64(int fd, void *buf, uint32_t len) {
    (void)fd; (void)buf; (void)len; return 0;
}
static inline void *sys_mmap2(void *a, uint32_t l, int p, int f, int fd, uint32_t pg) {
    return mmap(a, l, p, f, fd, (off_t)pg << 12);
}
static inline long sys_munmap(void *a, uint32_t l) { return munmap(a, l); }
static inline long sys_nanosleep(const struct sys_timespec *req, struct sys_timespec *rem) {
    (void)req; (void)rem; return 0;
}
static inline long sys_sched_setaffinity(int p, uint32_t s, const uint32_t *m) { (void)p;(void)s;(void)m; return 0; }
static inline long sys_sched_getaffinity(int p, uint32_t s, uint32_t *m) { (void)p;(void)s; if (m) *m = 1; return 0; }
static inline void sys_cacheflush(void *s, void *e) { (void)s; (void)e; }
static inline void armv6_dsb(void) { __asm__ volatile("" ::: "memory"); }
static inline void armv6_dmb(void) { __asm__ volatile("" ::: "memory"); }
static inline void sys_exit_group(int code) { _exit(code); }
#endif

static inline void sys_sleep_ms(uint32_t ms) {
    struct sys_timespec ts;
    ts.tv_sec  = (long)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    (void)sys_nanosleep(&ts, 0);
}

static inline uint32_t tiny_strlen(const char *s) {
    uint32_t n = 0;
    while (s[n]) n++;
    return n;
}

static inline void tiny_puts_fd(int fd, const char *s) {
    (void)sys_write(fd, s, tiny_strlen(s));
}

static inline void tiny_puthex_fd(int fd, uint32_t v) {
    static const char hex[] = "0123456789abcdef";
    char buf[10];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 8; i++) {
        buf[2 + i] = hex[(v >> (28 - i * 4)) & 0xFu];
    }
    (void)sys_write(fd, buf, 10);
}

static inline void tiny_putdec_fd(int fd, uint32_t v) {
    char buf[10];
    int i = 10;
    do {
        buf[--i] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    (void)sys_write(fd, buf + i, (uint32_t)(10 - i));
}

#endif /* LINUX_EABI_SYS_H */
