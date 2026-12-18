/* zipc: znu's native IPC. Shared kernel/userspace ABI (keep byte-identical to
 * lib/ulibc/include/sys/zipc.h).
 *
 * Model
 *   port     kernel object: bounded FIFO of messages.
 *   handle   per-process capability for a port, with rights. Unforgeable ints.
 *   message  label + 6 words + <=4 KiB payload + <=4 handles (capability passing).
 *   call     send + one-shot reply capability + wait for reply (RPC in one syscall).
 *   name     a tiny registry to bootstrap: register("fs"), lookup("fs").
 *
 * One syscall (ZNU_SYS_zipc = -1) with an op code, so new ops never cost a syscall number.
 * Negative return = -errno.  Timeouts: ZIPC_FOREVER (-1), ZIPC_NOWAIT (0), or ms.
 */
#ifndef _SYS_ZIPC_H
#define _SYS_ZIPC_H
#include <stdint.h>
#include <znu_syscalls.h>

#define SYS_zipc            ZNU_SYS_zipc
#define ZIPC_ABI_VERSION    1

enum zipc_op {
    ZIPC_OP_INFO       = 0,   /* () -> abi version                                   */
    ZIPC_OP_PORT       = 1,   /* (flags) -> handle {SEND|RECV|GRANT}                 */
    ZIPC_OP_CLOSE      = 2,   /* (h)                                                 */
    ZIPC_OP_DUP        = 3,   /* (h, rights) -> handle with subset of rights         */
    ZIPC_OP_SEND       = 4,   /* (h, msg*, timeout)                                  */
    ZIPC_OP_RECV       = 5,   /* (h, msg*, timeout)                                  */
    ZIPC_OP_CALL       = 6,   /* (h, req*, rep*, timeout)  req and rep may alias     */
    ZIPC_OP_POLL       = 7,   /* (zipc_pollfd*, n, timeout) -> #ready                */
    ZIPC_OP_REGISTER   = 8,   /* (h, name*)   h needs RECV                           */
    ZIPC_OP_UNREGISTER = 9,   /* (name*)                                             */
    ZIPC_OP_LOOKUP     = 10,  /* (name*) -> handle {SEND|GRANT}                      */
    ZIPC_OP_STAT       = 11   /* (h, zipc_stat*)                                     */
};

/* rights */
#define ZIPC_R_SEND   (1u << 0)
#define ZIPC_R_RECV   (1u << 1)
#define ZIPC_R_GRANT  (1u << 2)  /* may be dup'd or sent inside a message */
#define ZIPC_R_REPLY  (1u << 3)  /* one-shot: closed automatically after one send */
#define ZIPC_R_ALL    (ZIPC_R_SEND | ZIPC_R_RECV | ZIPC_R_GRANT)

/* message flags (zipc_msg.flags) */
#define ZIPC_MSG_MOVE 0x1u       /* handles in msg are moved, not copied */

#define ZIPC_FOREVER  (-1LL)
#define ZIPC_NOWAIT   (0LL)

#define ZIPC_MAX_DATA     4096
#define ZIPC_MAX_HANDLES  4      /* handles per message */
#define ZIPC_NAME_MAX     32     /* including NUL */
#define ZIPC_MAX_POLL     32

typedef uint32_t zipc_t;         /* handle id; 0 is never valid */

struct zipc_msg {
    uint32_t size;               /* IN: sizeof(struct zipc_msg) as the caller knows it (versioning) */
    uint32_t flags;              /* IN: ZIPC_MSG_* */
    uint64_t label;              /* protocol-defined: opcode / status */
    uint64_t w[6];               /* inline words */
    uint64_t sender;             /* OUT on recv: sender pid (kernel-filled, unforgeable) */
    zipc_t   reply;              /* OUT on recv: reply handle if sender used CALL, else 0 */
    uint32_t nhandles;           /* IN: handles to send / OUT: handles received */
    zipc_t   handles[ZIPC_MAX_HANDLES];
    uint64_t data;               /* IN: user ptr (send: payload; recv: buffer) */
    uint32_t data_len;           /* IN: payload bytes (send) / buffer capacity (recv); OUT on recv: bytes */
    uint32_t _rsv;
};
#define ZIPC_MSG_SIZE_V1 112

/* poll */
#define ZIPC_POLL_IN   0x1       /* recv would not block (message or hangup) */
#define ZIPC_POLL_OUT  0x2       /* send would not block */
#define ZIPC_POLL_HUP  0x4       /* peer side fully gone */
#define ZIPC_POLL_ERR  0x8       /* bad handle */
struct zipc_pollfd { zipc_t handle; uint16_t events; uint16_t revents; };

struct zipc_stat {
    uint32_t rights, queued, senders, receivers;  /* senders/receivers = live handle counts */
};
#endif
