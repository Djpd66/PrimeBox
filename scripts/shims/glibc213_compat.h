#ifndef DUALBOOT_GLIBC213_COMPAT_H
#define DUALBOOT_GLIBC213_COMPAT_H

/*
 * Ubuntu 24.04+ (glibc 2.38+) headers redirect atoi()/strtol()/sscanf() to
 * __isoc23_* symbols under _GNU_SOURCE, which do not exist in the Pioneer
 * XDJ-RX3/XDJ-XZ chroot's glibc 2.13. Provide a tiny libc-free decimal atoi
 * helper so LD_PRELOAD shims never emit __isoc23_strtol references.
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

#endif
