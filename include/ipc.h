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

/* Kernel-initiated RPC to a named zipc service (used for ELF loader handoff).
 * Called in the requesting process's syscall context:
 *   zipc_loader_call()  sends the request and parks the caller (returns
 *                       ZIPC_BLOCK; the syscall instruction is rewound).
 *   zipc_loader_result() is called on the restarted syscall: 1 = reply ready
 *                       (@word[0..3] filled), 0 = no call pending,
 *                       -EAGAIN = still waiting, -EPIPE = server died.
 * @buf/@cap receive the reply payload (up to cap bytes); @len gets its size. */
long zipc_loader_call(registers_t *regs, const char *name, uint64_t label,
                      uint64_t w0, uint64_t w1,
                      const uint8_t *data, uint32_t data_len);
long zipc_loader_result(uint64_t *word, uint8_t *buf, uint32_t cap, uint32_t *len);

/* Wake tasks parked on a kernel wait channel (used by blocking device reads). */
void wake_chan(void *ch);
#endif
