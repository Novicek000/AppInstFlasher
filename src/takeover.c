/*
 * Borrow the screen from a running recovery.
 *
 * Recovery is paused with SIGSTOP so it stops drawing. On DRM devices it is
 * also "DRM master", and only the master may refresh the panel, so it has to
 * give that role up: we run DROP_MASTER on *its* file descriptor, either
 * through pidfd_getfd (kernel 5.6+) or by a one-instruction ptrace call.
 */
#include "aif.h"
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#define DRM_SET_MASTER  _IO('d', 0x1e)
#define DRM_DROP_MASTER _IO('d', 0x1f)

static int rec_pid, rec_fds[8], rec_nfd;

#if defined(__aarch64__)
typedef struct { uint64_t r[31], sp, pc, pstate; } Regs;
#define PC(x) (x).pc
#define RET(x) (long)(x).r[0]
static void set_call(Regs *r, long nr, long a, long b) { r->r[8] = nr; r->r[0] = a; r->r[1] = b; r->r[2] = 0; }
static size_t stub(const Regs *r, uint8_t *b) { (void)r; memcpy(b, "\x01\x00\x00\xd4\x00\x00\x20\xd4", 8); return 8; }
#elif defined(__arm__)
typedef struct { uint32_t r[18]; } Regs;
#define PC(x) (x).r[15]
#define RET(x) (long)(int32_t)(x).r[0]
static void set_call(Regs *r, long nr, long a, long b) { r->r[7] = nr; r->r[0] = a; r->r[1] = b; r->r[2] = 0; r->r[17] = -1; }
static size_t stub(const Regs *r, uint8_t *b) {
    if (r->r[16] & 0x20) { memcpy(b, "\x00\xdf\x01\xde", 4); return 4; }
    memcpy(b, "\x00\x00\x00\xef\xf0\x01\xf0\xe7", 8); return 8;
}
#elif defined(__x86_64__)
#include <sys/user.h>
typedef struct user_regs_struct Regs;
#define PC(x) (x).rip
#define RET(x) (long)(x).rax
static void set_call(Regs *r, long nr, long a, long b) { r->rax = nr; r->orig_rax = -1; r->rdi = a; r->rsi = b; r->rdx = 0; }
static size_t stub(const Regs *r, uint8_t *b) { (void)r; memcpy(b, "\x0f\x05\xcc", 3); return 3; }
#else
#define NO_PTRACE
#endif

#ifndef NO_PTRACE
static int regs_io(int req, int pid, Regs *r) {
    struct iovec io = { r, sizeof *r };
    if (ptrace(req, pid, (void *)NT_PRSTATUS, &io)) return -1;
    return io.iov_len == sizeof *r ? 0 : -1;               /* mismatch: other bitness */
}

/* text is patched copy-on-write inside the paused process and then restored */
static int poke(int pid, uintptr_t at, const uint8_t *src, uint8_t *old, size_t n) {
    char p[40];
    snprintf(p, sizeof p, "/proc/%d/mem", pid);
    int fd = open(p, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    int ok = (!old || pread(fd, old, n, at) == (ssize_t)n) && pwrite(fd, src, n, at) == (ssize_t)n;
    close(fd);
    return ok ? 0 : -1;
}

static int remote_ioctl(int pid, int fd, unsigned long cmd) {
    int st, rc = -1;
    Regs save, r;
    uint8_t code[8], old[8];
    if (ptrace(PTRACE_ATTACH, pid, 0, 0)) return -1;
    if (waitpid(pid, &st, __WALL) != pid || !WIFSTOPPED(st)) goto out;
    if (regs_io(PTRACE_GETREGSET, pid, &save)) goto out;
    size_t n = stub(&save, code);
    if (poke(pid, PC(save), code, old, n)) goto out;
    r = save;
    set_call(&r, SYS_ioctl, fd, cmd);
    if (!regs_io(PTRACE_SETREGSET, pid, &r)) {
        for (int i = 0; i < 8; i++) {                      /* skip unrelated stops */
            if (ptrace(PTRACE_CONT, pid, 0, 0) || waitpid(pid, &st, __WALL) != pid || !WIFSTOPPED(st)) break;
            if (WSTOPSIG(st) != SIGTRAP) continue;
            if (!regs_io(PTRACE_GETREGSET, pid, &r)) rc = RET(r) == 0 ? 0 : -1;
            break;
        }
    }
    poke(pid, PC(save), old, NULL, n);
    regs_io(PTRACE_SETREGSET, pid, &save);
out:
    ptrace(PTRACE_DETACH, pid, 0, (void *)(long)SIGSTOP);  /* stay paused */
    return rc;
}
#else
static int remote_ioctl(int pid, int fd, unsigned long cmd) { (void)pid; (void)fd; (void)cmd; return -1; }
#endif

static int their_ioctl(int pid, int fd, unsigned long cmd) {
    if (!getenv("AIF_NO_PIDFD")) {
        int p = syscall(434 /* pidfd_open */, pid, 0);
        if (p >= 0) {
            int d = syscall(438 /* pidfd_getfd */, p, fd, 0);
            close(p);
            if (d >= 0) { int r = ioctl(d, cmd, 0); close(d); return r; }
        }
    }
    return remote_ioctl(pid, fd, cmd);
}

int recovery_takeover(int pid) {
    char p[64], l[128];
    if (pid <= 1) return -1;
    if (kill(pid, SIGSTOP)) return -1;
    rec_pid = pid;
    usleep(60000);
    snprintf(p, sizeof p, "/proc/%d/fd", pid);
    DIR *d = opendir(p);
    if (!d) return 0;
    for (struct dirent *e; (e = readdir(d)) && rec_nfd < 8;) {
        snprintf(p, sizeof p, "/proc/%d/fd/%s", pid, e->d_name);
        ssize_t n = readlink(p, l, sizeof l - 1);
        if (n <= 0) continue;
        l[n] = 0;
        if (strncmp(l, "/dev/dri/card", 13)) continue;
        int fd = atoi(e->d_name), r = their_ioctl(pid, fd, DRM_DROP_MASTER);
        fprintf(stderr, "drop master on fd %d: %s\n", fd, r ? "failed" : "ok");
        if (!r) rec_fds[rec_nfd++] = fd;
    }
    closedir(d);
    return 0;
}

void recovery_release(void) {
    if (!rec_pid) return;
    while (rec_nfd) {
        int fd = rec_fds[--rec_nfd], r = their_ioctl(rec_pid, fd, DRM_SET_MASTER);
        fprintf(stderr, "restore master on fd %d: %s\n", fd, r ? "failed" : "ok");
    }
    kill(rec_pid, SIGCONT);
    rec_pid = 0;
}
