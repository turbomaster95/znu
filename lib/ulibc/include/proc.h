#ifndef _ULIBC_PROC_H
#define _ULIBC_PROC_H

//
// * proc_* syscalls: let a privileged userspace server (elfd) construct a
// * process image page-by-page and either start it or hand it back for exec.
// *
// * Only pid 1 or a JO_F_SERVER image may use these (kernel enforces this).
// * Negative return values are -errno.  Numbers are negative (Mach-style) so
// * they never clash with Linux syscalls.
//

#include <stdint.h>
#include <znu_syscalls.h>

// Memory protection bits (matches kernel prot_to_pte).
#define PROC_PROT_READ  0x1
#define PROC_PROT_WRITE 0x2
#define PROC_PROT_EXEC  0x4

static inline long proc_new(void)
{
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(ZNU_SYS_proc_new)
                     : "rcx", "r11", "memory");
    return ret;
}

// Map [uva,uva+len) into the staged process with @prot protections, then copy
// * @src_len bytes from @src into it (both 0 => leave freshly zeroed).
static inline long proc_map(int handle, uint64_t uva, uint64_t len,
                            uint64_t prot, const void *src, uint64_t src_len)
{
    long ret;
    register uint64_t r10 __asm__("r10") = prot;
    register uint64_t r8  __asm__("r8")  = (uint64_t)src;
    register uint64_t r9  __asm__("r9")  = src_len;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(ZNU_SYS_proc_map), "D"(handle), "S"(uva), "d"(len),
                       "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}

static inline long proc_protect(int handle, uint64_t uva, uint64_t len,
                                uint64_t prot)
{
    long ret;
    register uint64_t r10 __asm__("r10") = prot;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(ZNU_SYS_proc_protect), "D"(handle), "S"(uva), "d"(len),
                       "r"(r10)
                     : "rcx", "r11", "memory");
    return ret;
}

static inline long proc_set_tls(int handle, uint64_t base)
{
    long ret;
    __asm__ volatile("syscall" : "=a"(ret)
                     : "a"(ZNU_SYS_proc_set_tls), "D"(handle), "S"(base)
                     : "rcx", "r11", "memory");
    return ret;
}

static inline long proc_set_meta(int handle, uint64_t entry, uint64_t rsp,
                                 uint64_t brk_start, const char *name)
{
    long ret;
    register uint64_t r10 __asm__("r10") = brk_start;
    register const char *r8 __asm__("r8") = name;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(ZNU_SYS_proc_set_meta), "D"(handle), "S"(entry),
                       "d"(rsp), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    return ret;
}

// Make the staged process schedulable; returns its new pid.
static inline long proc_start(int handle)
{
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(ZNU_SYS_proc_start), "D"(handle)
                     : "rcx", "r11", "memory");
    return ret;
}

// Replace the current process image with the staged one (exec handoff).
// * On success control transfers to the new entry point.
static inline long proc_exec_commit(int handle)
{
    long ret;
    __asm__ volatile("syscall" : "=a"(ret)
                     : "a"(ZNU_SYS_proc_exec_commit), "D"(handle)
                     : "rcx", "r11", "memory");
    return ret;
}

static inline long proc_destroy(int handle)
{
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(ZNU_SYS_proc_destroy), "D"(handle)
                     : "rcx", "r11", "memory");
    return ret;
}

#endif  // _ULIBC_PROC_H
