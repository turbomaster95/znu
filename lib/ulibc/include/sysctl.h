#ifndef _SYSCTL_H
#define _SYSCTL_H

#include <stddef.h>
#include <znu_syscalls.h>

#define CTL_KERN    1
#define CTL_VM      2
#define CTL_HW      6

#define KERN_OSTYPE     1
#define KERN_OSRELEASE  2
#define KERN_VERSION    4
#define KERN_MAXPROC    8
#define KERN_HOSTNAME   10
#define KERN_NPROCS     100

#define VM_TOTALRAM     1
#define VM_FREERAM      2

#define HW_NCPU         3
#define HW_PHYSMEM      5
#define HW_USERMEM      23

// mib call
static inline long sysctl(const int *name, unsigned namelen,
                          void *oldp, size_t *oldlenp,
                          const void *newp, size_t newlen)
{
    long ret;
    register size_t *oldlenp_r __asm__("r10") = oldlenp;
    register const void *newp_r __asm__("r8") = newp;
    register size_t newlen_r __asm__("r9") = newlen;
    __asm__ volatile("syscall" : "=a"(ret)
                     : "a"(ZNU_SYS_sysctl), "D"(name), "S"(namelen),
                       "d"(oldp), "r"(oldlenp_r), "r"(newp_r), "r"(newlen_r)
                     : "rcx", "r11", "memory");
    return ret;
}


static inline long sysctlbyname(const char *name,
                                void *oldp, size_t *oldlenp,
                                const void *newp, size_t newlen)
{
    long ret;
    register size_t *oldlenp_r __asm__("r10") = oldlenp;
    register const void *newp_r __asm__("r8") = newp;
    register size_t newlen_r __asm__("r9") = newlen;
    __asm__ volatile("syscall" : "=a"(ret)
                     : "a"(ZNU_SYS_sysctl_byname), "D"(name), "S"(0),
                       "d"(oldp), "r"(oldlenp_r), "r"(newp_r), "r"(newlen_r)
                     : "rcx", "r11", "memory");
    return ret;
}

#endif  // _SYSCTL_H
