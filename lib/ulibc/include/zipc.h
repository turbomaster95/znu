/* zipc userspace API: header-only, no libc dependency. See Documentation/ipc.md.
 *
 *   zipc_t svc = zipc_port();                 // new port (send+recv+grant)
 *   zipc_register(svc, "echo");               // publish it
 *   ...
 *   zipc_t c = zipc_lookup("echo");           // client side
 *   struct zipc_msg m = ZIPC_MSG(1);          // label 1
 *   m.w[0] = 21;
 *   zipc_call(c, &m, &m, ZIPC_FOREVER);       // reply overwrites m
 *
 * All functions return >= 0 on success and -errno on failure.
 */
#ifndef _ZIPC_H
#define _ZIPC_H
#include <stdint.h>
#include <sys/zipc.h>

#define ZIPC_MSG(lbl) { .size = sizeof(struct zipc_msg), .label = (lbl) }

static inline long zipc_raw(long op, long a1, long a2, long a3, long a4)
{
    register long r10 __asm__("r10") = a3;
    register long r8  __asm__("r8")  = a4;
    long ret;
    __asm__ volatile ("syscall"
        : "=a"(ret)
        : "a"((long)SYS_zipc), "D"(op), "S"(a1), "d"(a2), "r"(r10), "r"(r8)
        : "rcx", "r11", "memory");
    return ret;
}

static inline long zipc_version(void)                       { return zipc_raw(ZIPC_OP_INFO, 0, 0, 0, 0); }
static inline long zipc_port(void)                          { return zipc_raw(ZIPC_OP_PORT, 0, 0, 0, 0); }
static inline long zipc_close(zipc_t h)                     { return zipc_raw(ZIPC_OP_CLOSE, h, 0, 0, 0); }
static inline long zipc_dup(zipc_t h, uint32_t rights)      { return zipc_raw(ZIPC_OP_DUP, h, rights, 0, 0); }
static inline long zipc_send(zipc_t h, const struct zipc_msg *m, long long timeout_ms)
                                                            { return zipc_raw(ZIPC_OP_SEND, h, (long)m, timeout_ms, 0); }
static inline long zipc_recv(zipc_t h, struct zipc_msg *m, long long timeout_ms)
                                                            { return zipc_raw(ZIPC_OP_RECV, h, (long)m, timeout_ms, 0); }
static inline long zipc_call(zipc_t h, const struct zipc_msg *req, struct zipc_msg *rep, long long timeout_ms)
                                                            { return zipc_raw(ZIPC_OP_CALL, h, (long)req, (long)rep, timeout_ms); }
/* reply to a message received with m->reply != 0 (the reply handle is consumed) */
static inline long zipc_reply(zipc_t reply, const struct zipc_msg *m) { return zipc_send(reply, m, ZIPC_FOREVER); }
static inline long zipc_poll(struct zipc_pollfd *fds, unsigned n, long long timeout_ms)
                                                            { return zipc_raw(ZIPC_OP_POLL, (long)fds, n, timeout_ms, 0); }
static inline long zipc_register(zipc_t h, const char *name){ return zipc_raw(ZIPC_OP_REGISTER, h, (long)name, 0, 0); }
static inline long zipc_unregister(const char *name)        { return zipc_raw(ZIPC_OP_UNREGISTER, (long)name, 0, 0, 0); }
static inline long zipc_lookup(const char *name)            { return zipc_raw(ZIPC_OP_LOOKUP, (long)name, 0, 0, 0); }
static inline long zipc_stat(zipc_t h, struct zipc_stat *s) { return zipc_raw(ZIPC_OP_STAT, h, (long)s, 0, 0); }

/* Wait (up to timeout) for a service to appear in the name registry. */
static inline long zipc_lookup_wait(const char *name, int tries)
{
    long h;
    while ((h = zipc_lookup(name)) < 0 && tries-- > 0)
        for (volatile long i = 0; i < 2000000; i++) { }
    return h;
}

/* ---- server loop -----------------------------------------------------------
 * handler(ctx, req, rep): fill rep (label = status, w[], optional data) and
 * return 0 to reply, or non-zero to stop serving. req->data points at `buf`.
 * Requests without a reply handle (plain sends) are handled and rep is dropped.
 */
typedef int (*zipc_handler_t)(void *ctx, const struct zipc_msg *req, struct zipc_msg *rep);

static inline long zipc_serve(zipc_t port, zipc_handler_t fn, void *ctx, void *buf, uint32_t cap)
{
    for (;;) {
        struct zipc_msg req = ZIPC_MSG(0), rep = ZIPC_MSG(0);
        req.data = (uint64_t)buf; req.data_len = cap;
        long r = zipc_recv(port, &req, ZIPC_FOREVER);
        if (r < 0) return r;
        int stop = fn(ctx, &req, &rep);
        if (req.reply) zipc_reply(req.reply, &rep);
        if (stop) return 0;
    }
}
#endif
