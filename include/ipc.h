#ifndef _KERNEL_IPC_H
#define _KERNEL_IPC_H
#include <stdint.h>
#include <regs.h>
#include <sys/zipc.h>

struct process;

#define ZIPC_BLOCK  ((long)0x8000000000000000L)   /* "task was put to sleep, restart syscall on wake" */

/* syscall entry: returns -errno / value, or ZIPC_BLOCK (caller must then return 1 to the entry stub) */
long zipc_syscall(registers_t *regs, uint64_t op, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4);

/* close every handle of a dying process; frees its IPC state. Safe to call twice. */
void zipc_process_exit(struct process *p);
#endif
