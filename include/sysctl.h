#ifndef _SYSCTL_H
#define _SYSCTL_H

#include <stddef.h>

#define CTL_KERN    1
#define CTL_VM      2
#define CTL_HW      6

#define KERN_OSTYPE     1
#define KERN_OSRELEASE  2
#define KERN_VERSION    4
#define KERN_MAXPROC    8
#define KERN_HOSTNAME   10
#define KERN_NPROCS     100      // live procs

#define VM_TOTALRAM     1
#define VM_FREERAM      2

#define HW_NCPU         3
#define HW_PHYSMEM      5
#define HW_USERMEM      23

#define SYSCTL_MAXNAME  4
#define SYSCTL_MAXVAL   128

bool is_user_addr(void *ptr, size_t len);

long sys_sysctl(const int *name, unsigned namelen,
                void *oldp, size_t *oldlenp,
                const void *newp, size_t newlen);
long sys_sysctl_byname(const char *name,
                       void *oldp, size_t *oldlenp,
                       const void *newp, size_t newlen);

#endif  // _SYSCTL_H
