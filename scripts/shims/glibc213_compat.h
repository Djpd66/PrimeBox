#ifndef DUALBOOT_GLIBC213_COMPAT_H
#define DUALBOOT_GLIBC213_COMPAT_H

#include <stdint.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/*
 * Ubuntu 24.04+ (glibc 2.38+/t64) headers redirect:
 *   - atoi()/strtol()/sscanf()  -> __isoc23_*
 *   - clock_gettime()/nanosleep -> __clock_gettime64 / __nanosleep64
 * None of these symbols exist in the Pioneer XDJ-RX3/XDJ-XZ chroot's glibc 2.13.
 * Provide tiny libc-free helpers using raw 32-bit Linux syscalls on ARM32 so
 * LD_PRELOAD shims never depend on glibc 2.34+/2.38+ symbols or t64 struct layouts.
 */
static inline int db_atoi(const char *s)
{
    if (!s) return 0;
    while (*s == ' ' || *s == '\t' || *s == '\n' ||
           *s == '\v' || *s == '\f' || *s == '\r') {
        s++;
    }
    int neg = 0;
    if (*s == '-') {
        neg = 1;
        s++;
    } else if (*s == '+') {
        s++;
    }
    unsigned int val = 0;
    while (*s >= '0' && *s <= '9') {
        val = val * 10u + (unsigned int)(*s - '0');
        s++;
    }
    return neg ? -(int)val : (int)val;
}

#if defined(__arm__) && !defined(__aarch64__) && defined(SYS_clock_gettime)
struct db_timespec32 {
    int32_t tv_sec;
    int32_t tv_nsec;
};

static inline unsigned long long db_monotonic_ns(void)
{
    struct db_timespec32 ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 0;
    (void)syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    return (unsigned long long)(uint32_t)ts.tv_sec * 1000000000ULL +
           (unsigned long long)(uint32_t)ts.tv_nsec;
}

static inline void db_sleep_ns(long ns)
{
    if (ns <= 0) return;
    struct db_timespec32 req;
    req.tv_sec = (int32_t)(ns / 1000000000L);
    req.tv_nsec = (int32_t)(ns % 1000000000L);
    (void)syscall(SYS_nanosleep, &req, NULL);
}
#else
static inline unsigned long long db_monotonic_ns(void)
{
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 0;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000000000ULL +
           (unsigned long long)ts.tv_nsec;
}

static inline void db_sleep_ns(long ns)
{
    if (ns <= 0) return;
    struct timespec req;
    req.tv_sec = ns / 1000000000L;
    req.tv_nsec = ns % 1000000000L;
    (void)nanosleep(&req, NULL);
}
#endif

static inline unsigned long long db_monotonic_ms(void)
{
    return db_monotonic_ns() / 1000000ULL;
}

#endif
