/* crashcatch.c — Lightweight async-signal-safe crash logger for ARM32 soft-float chroot.
 * Captures SIGSEGV / SIGBUS / SIGILL / SIGABRT with PC, LR, SP, fault addr, registers,
 * and matching /proc/self/maps lines into /tmp/crash.log, then re-raises the original
 * signal so exit status (e.g. 139 for SIGSEGV) is preserved for launch.sh.
 */
#define _GNU_SOURCE
#include <signal.h>
#include <unistd.h>
#include <ucontext.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <stdint.h>

static int put_str(char *b, int i, int cap, const char *s)
{
    while (*s && i < cap) b[i++] = *s++;
    return i;
}

static int put_hex(char *b, int i, int cap, unsigned int v)
{
    static const char hex[] = "0123456789abcdef";
    i = put_str(b, i, cap, "0x");
    for (int s = 28; s >= 0 && i < cap; s -= 4)
        b[i++] = hex[(v >> s) & 15U];
    return i;
}

static int put_dec(char *b, int i, int cap, int v)
{
    char tmp[16];
    int n = 0;
    if (v < 0 && i < cap) { b[i++] = '-'; v = -v; }
    if (v == 0) { if (i < cap) b[i++] = '0'; return i; }
    while (v > 0 && n < 15) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n > 0 && i < cap) b[i++] = tmp[--n];
    return i;
}

static int parse_hex_u32(const char *s, unsigned int *out, const char **endp)
{
    unsigned int v = 0;
    int any = 0;
    while (*s) {
        char c = *s;
        unsigned int d;
        if (c >= '0' && c <= '9') d = (unsigned int)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned int)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned int)(c - 'A' + 10);
        else break;
        v = (v << 4) | d;
        any = 1;
        s++;
    }
    if (out) *out = v;
    if (endp) *endp = s;
    return any;
}

static void log_maps_match(int out_fd, unsigned int pc, unsigned int lr)
{
    int mfd = (int)syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY, 0);
    if (mfd < 0) return;
    char rbuf[512];
    char line[256];
    int ll = 0;
    ssize_t n;
    while ((n = syscall(SYS_read, mfd, rbuf, sizeof(rbuf))) > 0) {
        for (ssize_t k = 0; k < n; k++) {
            char ch = rbuf[k];
            if (ch == '\n' || ll >= (int)sizeof(line) - 2) {
                line[ll] = '\0';
                unsigned int lo = 0, hi = 0;
                const char *p = line;
                if (parse_hex_u32(p, &lo, &p) && *p == '-' &&
                    parse_hex_u32(p + 1, &hi, &p)) {
                    int match_pc = (pc >= lo && pc < hi);
                    int match_lr = (lr >= lo && lr < hi);
                    if (match_pc || match_lr) {
                        char out[320];
                        int o = 0;
                        o = put_str(out, o, (int)sizeof(out) - 2,
                                    match_pc && match_lr ? "  map[pc+lr]: " :
                                    (match_pc ? "  map[pc]: " : "  map[lr]: "));
                        o = put_str(out, o, (int)sizeof(out) - 2, line);
                        out[o++] = '\n';
                        (void)syscall(SYS_write, out_fd, out, (size_t)o);
                    }
                }
                ll = 0;
            } else {
                line[ll++] = ch;
            }
        }
    }
    syscall(SYS_close, mfd);
}

static void h(int sig, siginfo_t *si, void *uc)
{
    ucontext_t *u = (ucontext_t *)uc;
    char b[384];
    int i = 0;
    int cap = (int)sizeof(b) - 2;
#if defined(__arm__)
    unsigned int pc = (unsigned int)u->uc_mcontext.arm_pc;
    unsigned int lr = (unsigned int)u->uc_mcontext.arm_lr;
    unsigned int sp = (unsigned int)u->uc_mcontext.arm_sp;
    unsigned int regs[13] = {
        (unsigned int)u->uc_mcontext.arm_r0,  (unsigned int)u->uc_mcontext.arm_r1,
        (unsigned int)u->uc_mcontext.arm_r2,  (unsigned int)u->uc_mcontext.arm_r3,
        (unsigned int)u->uc_mcontext.arm_r4,  (unsigned int)u->uc_mcontext.arm_r5,
        (unsigned int)u->uc_mcontext.arm_r6,  (unsigned int)u->uc_mcontext.arm_r7,
        (unsigned int)u->uc_mcontext.arm_r8,  (unsigned int)u->uc_mcontext.arm_r9,
        (unsigned int)u->uc_mcontext.arm_r10, (unsigned int)u->uc_mcontext.arm_fp,
        (unsigned int)u->uc_mcontext.arm_ip
    };
#else
    (void)u;
    unsigned int pc = 0, lr = 0, sp = 0;
    unsigned int regs[13] = {0};
#endif
    unsigned int ad = si ? (unsigned int)(uintptr_t)si->si_addr : 0U;

    i = put_str(b, i, cap, "CRASH sig=");
    i = put_dec(b, i, cap, sig);
    i = put_str(b, i, cap, " pc=");  i = put_hex(b, i, cap, pc);
    i = put_str(b, i, cap, " addr="); i = put_hex(b, i, cap, ad);
    i = put_str(b, i, cap, " lr=");  i = put_hex(b, i, cap, lr);
    i = put_str(b, i, cap, " sp=");  i = put_hex(b, i, cap, sp);
    for (int r = 0; r < 13 && i < cap - 16; r++) {
        b[i++] = ' '; b[i++] = 'r';
        b[i++] = (char)('0' + r / 10);
        b[i++] = (char)('0' + r % 10);
        b[i++] = '=';
        i = put_hex(b, i, cap, regs[r]);
    }
    b[i++] = '\n';

    int fd = (int)syscall(SYS_openat, AT_FDCWD, "/tmp/crash.log",
                          O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        (void)syscall(SYS_write, fd, b, (size_t)i);
        log_maps_match(fd, pc, lr);
        syscall(SYS_close, fd);
    }

    struct sigaction dfl;
    sigemptyset(&dfl.sa_mask);
    dfl.sa_handler = SIG_DFL;
    dfl.sa_flags = 0;
    sigaction(sig, &dfl, NULL);
    raise(sig);
    _exit(128 + sig);
}

__attribute__((constructor))
static void init(void)
{
    struct sigaction sa;
    sa.sa_sigaction = h;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS,  &sa, NULL);
    sigaction(SIGILL,  &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
}
