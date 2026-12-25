#ifndef _SYSCALL_H
#define _SYSCALL_H

#include <stdint.h>
#ifdef __KERNEL__
#include <arch/syscall.h>
#endif

#define DT_UNKNOWN 0
#define DT_FIFO    1
#define DT_CHR     2
#define DT_DIR     4
#define DT_BLK     6
#define DT_REG     8
#define DT_LNK    10
#define DT_SOCK   12

struct linux_dirent64 {
    uint64_t       d_ino;
    int64_t        d_off;
    unsigned short d_reclen;
    unsigned char  d_type;
    char           d_name[];
};

void syscall_init(void);
void enable_syscalls(void);
void gs_init(uintptr_t stack_top);

#endif
