/*
 * zipc - znu native IPC. See Documentation/ipc.md.
 *
 * Locking: one global irq-safe spinlock (ipc_lock) protects every port, handle
 * table, name entry and pending-op record. User memory is validated (mapped) before
 * the lock is taken, then copied with stac/clac inside it, so no page fault can
 * happen under the lock. Sizes are small and bounded, so hold times are short.
 *
 * Blocking: a task that must wait is parked (TASK_WAITING/SLEEPING, WAIT_IPC) and
 * the syscall is *restarted* on wake (rip -= 2 re-executes `syscall`). All copying
 * therefore happens in the caller's own address space, never cross-process, and
 * wakeups are just "mark runnable; the retry decides". Spurious wakeups are harmless.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <proc.h>
#include <page.h>
#include <sync.h>
#include <prelude.h>
#include <ipc.h>

extern uintptr_t vmm_virt_to_phys(uint64_t *pml4, uintptr_t virt);

#define MAX_HANDLES   64
#define QUEUE_DEPTH   64
#define MAX_NAMES     32

/* ---- objects ---------------------------------------------------------- */

typedef struct zport zport_t;

typedef struct kmsg {
    struct kmsg *next;
    uint32_t flags, nh, want, data_len;
    uint64_t label, w[6], sender;
    struct { zport_t *p; uint32_t rights; } h[ZIPC_MAX_HANDLES];
    zport_t *reply;              /* send-ref on a one-shot reply port */
    uint8_t *data;
    uint32_t ids[ZIPC_MAX_HANDLES];  /* sender-side handle ids, resolved at enqueue */
} kmsg_t;

struct zport {
    uint32_t refs;               /* every reference: handles, in-flight, name table */
    uint32_t send_refs, recv_refs;
    kmsg_t *head, *tail;
    uint32_t qlen, qmax;
    int name_idx;                /* 1-based index into names[], 0 = unnamed */
    bool loader_waiting;         /* kernel zipc_loader_call() is parked on us */
};

typedef struct { zport_t *port; uint32_t rights; uint16_t gen; } zh_t;

typedef struct zipc_proc {
    zh_t h[MAX_HANDLES];
    struct {                     /* state carried across a syscall restart */
        uint8_t  stage;          /* CALL: 0 none, 1 reply port made, 2 request sent */
        zipc_t   rh;             /* CALL: our recv handle on the reply port */
        bool     dl_set;
        uint64_t deadline;       /* ticks (ms); 0 = forever */
    } pend;
    struct {                     /* kernel-initiated call to a named service */
        zport_t *rp;             /* our reply port; non-NULL => call in flight */
    } loader;
} zipc_proc_t;

static spinlock_t ipc_lock = SPINLOCK_INIT;
static char poll_chan;           /* address used as the wait channel for poll() */
static struct { char name[ZIPC_NAME_MAX]; zport_t *port; uint64_t owner; } names[MAX_NAMES];

extern uint64_t get_timer_ticks(void);

/* ---- wakeups ---------------------------------------------------------- */

static void wake_chan(void *ch)
{
    p_debug("ipc", "wake_chan: ENTRY ch=%p", ch);
    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t *p = processes[i];
        if (!p || p->wait_reason != WAIT_IPC || p->wait_channel != ch) continue;
        if (p->state != TASK_WAITING && p->state != TASK_SLEEPING) continue;
        p_debug("ipc", "wake_chan: waking pid=%d state=%d", p->pid, p->state);
        p->state = TASK_READY;
        p->sleep_deadline = 0;
        p->wait_reason = WAIT_NONE;
        p->wait_channel = NULL;
    }
}
static void wake_port(zport_t *p) { wake_chan(p); wake_chan(&poll_chan); }

/* ---- port lifetime ---------------------------------------------------- */

static void kmsg_free(kmsg_t *m);
static void port_drop(zport_t *p, uint32_t rights);
static void unname(int i);

static void port_dead(zport_t *p)      /* last receiver gone: nobody can ever read the queue */
{
    if (p->name_idx) unname(p->name_idx - 1);   /* dead services vanish from the registry */
    kmsg_t *m = p->head;
    p->head = p->tail = NULL;
    p->qlen = 0;
    while (m) { kmsg_t *n = m->next; kmsg_free(m); m = n; }
}

static void port_hold(zport_t *p, uint32_t rights)
{
    p->refs++;
    if (rights & ZIPC_R_SEND) p->send_refs++;
    if (rights & ZIPC_R_RECV) p->recv_refs++;
}

static void port_drop(zport_t *p, uint32_t rights)
{
    bool hup = false;                  /* a side just vanished: blocked peers must re-check */
    if (rights & ZIPC_R_SEND) {
        if (--p->send_refs == 0) hup = true;
        /* Loader reply ports keep a kernel send ref, so "server vanished"
         * shows up as a drop to 1 rather than 0. Wake the parked caller. */
        else if (p->loader_waiting && p->send_refs == 1) hup = true;
    }
    if (rights & ZIPC_R_RECV) {
        if (--p->recv_refs == 0) {
            hup = true;
            p->refs++;                 /* keep p alive while port_dead recurses */
            port_dead(p);
            p->refs--;
        }
    }
    if (hup) wake_port(p);
    if (--p->refs == 0) kfree(p);
}

static void kmsg_free(kmsg_t *m)
{
    for (uint32_t i = 0; i < m->nh; i++) port_drop(m->h[i].p, m->h[i].rights);
    if (m->reply) port_drop(m->reply, ZIPC_R_SEND);
    if (m->data) kfree(m->data);
    kfree(m);
}

/* ---- handle tables ---------------------------------------------------- */

static inline zipc_t hid(const zipc_proc_t *P, int idx) { return ((uint32_t)P->h[idx].gen << 8) | (uint32_t)(idx + 1); }

static zh_t *hget(zipc_proc_t *P, zipc_t id, uint32_t need)
{
    uint32_t idx = (id & 0xFF);
    if (idx == 0 || idx > MAX_HANDLES) return NULL;
    zh_t *h = &P->h[idx - 1];
    if (!h->port || h->gen != (id >> 8)) return NULL;
    if ((h->rights & need) != need) return NULL;
    return h;
}

static int hfree_slots(const zipc_proc_t *P)
{
    int n = 0;
    for (int i = 0; i < MAX_HANDLES; i++) if (!P->h[i].port) n++;
    return n;
}

static long hinstall(zipc_proc_t *P, zport_t *port, uint32_t rights)
{
    for (int i = 0; i < MAX_HANDLES; i++) {
        if (P->h[i].port) continue;
        if (++P->h[i].gen == 0) P->h[i].gen = 1;          /* gen 0 never used: ids never collide with 0 */
        P->h[i].port = port;
        P->h[i].rights = rights;
        port_hold(port, rights);
        return (long)hid(P, i);
    }
    return -ENOSPC;
}

static void hclose(zh_t *h)
{
    zport_t *p = h->port;
    uint32_t r = h->rights;
    h->port = NULL;
    h->rights = 0;
    port_drop(p, r);
}

static zipc_proc_t *proc_ipc(process_t *cur, bool create)
{
    if (!cur->ipc && create) cur->ipc = kzalloc(sizeof(zipc_proc_t));
    return cur->ipc;
}

/* ---- user memory ------------------------------------------------------ */

static bool user_ok(process_t *cur, uint64_t addr, uint64_t len)
{
    if (len == 0) return true;
    if (addr >= 0x0000800000000000ULL || addr + len < addr || addr + len > 0x0000800000000000ULL) return false;
    for (uint64_t a = addr & ~0xFFFULL; a < addr + len; a += 0x1000)
        if (!vmm_virt_to_phys(cur->pml4, a)) return false;
    return true;
}
static void from_user(void *dst, uint64_t src, size_t n) { stac(); memcpy(dst, (const void *)src, n); clac(); }
static void to_user(uint64_t dst, const void *src, size_t n) { stac(); memcpy((void *)dst, src, n); clac(); }

static long copy_name(process_t *cur, uint64_t uname, char out[ZIPC_NAME_MAX])
{
    if (!user_ok(cur, uname, 1)) return -EFAULT;
    stac();
    int i = 0;
    for (; i < ZIPC_NAME_MAX; i++) {
        if (((uint64_t)(uname + i) & 0xFFF) == 0 && i && !user_ok(cur, uname + i, 1)) { clac(); return -EFAULT; }
        out[i] = ((const char *)uname)[i];
        if (!out[i]) break;
    }
    clac();
    if (i == ZIPC_NAME_MAX || i == 0) return -ENAMETOOLONG;
    return 0;
}

/* ---- waiting ---------------------------------------------------------- */

static long wait_on(process_t *cur, zipc_proc_t *P, registers_t *regs, void *chan, int64_t timeout)
{
    if (timeout == 0) return -EAGAIN;
    uint64_t now = get_timer_ticks();
    if (!P->pend.dl_set) {
        P->pend.dl_set = true;
        P->pend.deadline = (timeout > 0) ? now + (uint64_t)timeout : 0;
    } else if (P->pend.deadline && now >= P->pend.deadline) {
        p_debug("ipc", "wait_on: timeout expired, chan=%p timeout=%lldms", chan, (long long)timeout);
        return -ETIMEDOUT;
    }
    cur->wait_reason  = WAIT_IPC;
    cur->wait_channel = chan;
    if (P->pend.deadline) { cur->sleep_deadline = P->pend.deadline; cur->state = TASK_SLEEPING; }
    else                  { cur->state = TASK_WAITING; }
    regs->rip -= 2;                       /* re-execute `syscall` when we run again */
    p_debug("ipc", "wait_on: parking on chan=%p timeout=%lldms state=%d", chan, (long long)timeout, cur->state);
    return ZIPC_BLOCK;
}

/* ---- message build / deliver ------------------------------------------ */

static long msg_from_user(process_t *cur, uint64_t umsg, kmsg_t **out)
{
    struct zipc_msg in;
    if (!user_ok(cur, umsg, 8)) return -EFAULT;
    uint32_t usz;
    from_user(&usz, umsg, 4);
    if (usz < ZIPC_MSG_SIZE_V1) return -EINVAL;
    uint32_t n = usz < sizeof in ? usz : sizeof in;
    if (!user_ok(cur, umsg, n)) return -EFAULT;
    memset(&in, 0, sizeof in);
    from_user(&in, umsg, n);
    if (in.nhandles > ZIPC_MAX_HANDLES) return -EINVAL;
    if (in.data_len > ZIPC_MAX_DATA) return -EMSGSIZE;
    if (in.data_len && !user_ok(cur, in.data, in.data_len)) return -EFAULT;

    kmsg_t *m = kzalloc(sizeof *m);
    if (!m) return -ENOMEM;
    if (in.data_len) {
        m->data = kmalloc(in.data_len);
        if (!m->data) { kfree(m); return -ENOMEM; }
        from_user(m->data, in.data, in.data_len);
    }
    m->data_len = in.data_len;
    m->flags = in.flags;
    m->label = in.label;
    memcpy(m->w, in.w, sizeof m->w);
    m->sender = cur->pid;
    m->nh = 0;                                   /* resolved at enqueue time */
    m->want = in.nhandles;
    memcpy(m->ids, in.handles, sizeof m->ids);
    *out = m;
    return 0;
}

/* resolve sender handle ids into port refs (caller holds lock) */
static long msg_resolve(zipc_proc_t *P, kmsg_t *m)
{
    for (uint32_t i = 0; i < m->want; i++) {
        zh_t *h = hget(P, m->ids[i], ZIPC_R_GRANT);
        if (!h) return -EBADF;                   /* also covers missing GRANT */
        m->h[i].p = h->port;
        m->h[i].rights = h->rights & ~ZIPC_R_REPLY;
        port_hold(h->port, m->h[i].rights);
        m->nh = i + 1;
    }
    return 0;
}

static long enqueue(zipc_proc_t *P, zport_t *t, kmsg_t *m)    /* lock held; consumes m on success */
{
    p_debug("ipc", "enqueue: ENTRY t=%p t->recv_refs=%u t->qlen=%u t->qmax=%u", t, t ? t->recv_refs : 999u, t ? t->qlen : 999u, t ? t->qmax : 999u);
    if (t->recv_refs == 0) return -EPIPE;
    if (t->qlen >= t->qmax) return -EAGAIN;
    long r = msg_resolve(P, m);
    if (r) return r;
    m->next = NULL;
    if (t->tail) t->tail->next = m; else t->head = m;
    t->tail = m;
    t->qlen++;
    p_debug("ipc", "enqueue: SUCCESS, t->head=%p t->qlen=%u", t->head, t->qlen);
    /* in-flight refs (taken in resolve) keep every moved port alive across the closes below */
    if (m->flags & ZIPC_MSG_MOVE)
        for (uint32_t i = 0; i < m->nh; i++) { zh_t *h = hget(P, m->ids[i], 0); if (h) hclose(h); }
    wake_port(t);
    return 0;
}

/* Deliver head of port into the caller's user buffer. Lock held; user buffers pre-validated. */
static long deliver(process_t *cur, zipc_proc_t *P, zport_t *port, uint64_t umsg)
{
    kmsg_t *m = port->head;
    struct zipc_msg in;
    uint32_t usz; from_user(&usz, umsg, 4);
    uint32_t n = usz < sizeof in ? usz : sizeof in;
    memset(&in, 0, sizeof in);
    from_user(&in, umsg, n);

    if (m->data_len > in.data_len) {             /* leave queued; tell caller how much room it needs */
        uint32_t need = m->data_len;
        to_user(umsg + __builtin_offsetof(struct zipc_msg, data_len), &need, 4);
        return -EMSGSIZE;
    }
    if ((int)(m->nh + (m->reply ? 1 : 0)) > hfree_slots(P)) return -ENOSPC;
    if (m->data_len && !user_ok(cur, in.data, m->data_len)) return -EFAULT;

    port->head = m->next;
    if (!port->head) port->tail = NULL;
    port->qlen--;

    struct zipc_msg out;
    memset(&out, 0, sizeof out);
    out.size = sizeof out;
    out.flags = m->flags & ~ZIPC_MSG_MOVE;
    out.label = m->label;
    memcpy(out.w, m->w, sizeof out.w);
    out.sender = m->sender;
    for (uint32_t i = 0; i < m->nh; i++) out.handles[i] = (zipc_t)hinstall(P, m->h[i].p, m->h[i].rights);
    out.nhandles = m->nh;
    if (m->reply) out.reply = (zipc_t)hinstall(P, m->reply, ZIPC_R_SEND | ZIPC_R_REPLY);
    out.data = in.data;
    out.data_len = m->data_len;
    if (m->data_len) to_user(in.data, m->data, m->data_len);
    to_user(umsg, &out, n < sizeof out ? n : sizeof out);

    kmsg_free(m);                                /* drops the in-flight refs; installed handles hold their own */
    wake_port(port);                             /* blocked senders */
    return 0;
}

/* ---- ops -------------------------------------------------------------- */

static long op_port(process_t *cur, zipc_proc_t *P)
{
    zport_t *p = kzalloc(sizeof *p);
    if (!p) return -ENOMEM;
    p->qmax = QUEUE_DEPTH;
    long r = hinstall(P, p, ZIPC_R_ALL);
    if (r < 0) kfree(p);
    return r;
}

static long op_close(zipc_proc_t *P, zipc_t id)
{
    zh_t *h = hget(P, id, 0);
    if (!h) return -EBADF;
    hclose(h);
    return 0;
}

static long op_dup(zipc_proc_t *P, zipc_t id, uint32_t rights)
{
    zh_t *h = hget(P, id, ZIPC_R_GRANT);
    if (!h) return -EBADF;
    if ((rights & ~ZIPC_R_ALL) || (rights & ~h->rights)) return -EPERM;
    return hinstall(P, h->port, rights);
}

static long send_locked(process_t *cur, zipc_proc_t *P, registers_t *regs, zipc_t id, kmsg_t *m, int64_t timeout)
{
    zh_t *h = hget(P, id, ZIPC_R_SEND);
    p_debug("ipc", "send_locked: id=%u h=%p port=%p one_shot=%d", id, h, h ? h->port : (void*)0, h ? (h->rights & ZIPC_R_REPLY) != 0 : -1);
    if (!h) return -EBADF;
    zport_t *t = h->port;
    bool one_shot = h->rights & ZIPC_R_REPLY;
    long r = enqueue(P, t, m);
    p_debug("ipc", "send_locked: enqueue returned %ld, t->qlen=%u t->qmax=%u", r, t ? t->qlen : 999u, t ? t->qmax : 999u);
    if (r == -EAGAIN) return wait_on(cur, P, regs, t, timeout);
    if (r == 0 && one_shot) { h = hget(P, id, 0); if (h) hclose(h); }
    return r;
}

static long op_send(process_t *cur, zipc_proc_t *P, registers_t *regs, zipc_t id, uint64_t umsg, int64_t timeout)
{
    kmsg_t *m;
    long r = msg_from_user(cur, umsg, &m);
    if (r) return r;
    r = send_locked(cur, P, regs, id, m, timeout);
    if (r != 0) kmsg_free(m);                    /* not enqueued (error or will restart) */
    return r;
}

static long op_recv(process_t *cur, zipc_proc_t *P, registers_t *regs, zipc_t id, uint64_t umsg, int64_t timeout)
{
    if (!user_ok(cur, umsg, 8)) return -EFAULT;
    uint32_t usz; from_user(&usz, umsg, 4);
    if (usz < ZIPC_MSG_SIZE_V1) return -EINVAL;
    uint32_t n = usz < sizeof(struct zipc_msg) ? usz : sizeof(struct zipc_msg);
    if (!user_ok(cur, umsg, n)) return -EFAULT;
    zh_t *h = hget(P, id, ZIPC_R_RECV);
    if (!h) return -EBADF;
    zport_t *p = h->port;
    if (p->head) return deliver(cur, P, p, umsg);
    if (p->send_refs == 0) return -EPIPE;
    return wait_on(cur, P, regs, p, timeout);
}

static long op_call(process_t *cur, zipc_proc_t *P, registers_t *regs, zipc_t id, uint64_t ureq, uint64_t urep, int64_t timeout)
{
    long r;
    if (!P->pend.stage) {
        zh_t *th = hget(P, id, ZIPC_R_SEND);
        if (!th) return -EBADF;
        if (!user_ok(cur, urep, 8)) return -EFAULT;
        uint32_t usz; from_user(&usz, urep, 4);
        if (usz < ZIPC_MSG_SIZE_V1) return -EINVAL;
        if (!user_ok(cur, urep, usz < sizeof(struct zipc_msg) ? usz : sizeof(struct zipc_msg))) return -EFAULT;
        zport_t *rp = kzalloc(sizeof *rp);
        if (!rp) return -ENOMEM;
        rp->qmax = 1;
        r = hinstall(P, rp, ZIPC_R_RECV);        /* our end of the reply port */
        if (r < 0) { kfree(rp); return r; }
        P->pend.rh = (zipc_t)r;
        P->pend.stage = 1;
    }
    if (P->pend.stage == 1) {
        zh_t *th = hget(P, id, ZIPC_R_SEND);
        if (!th) return -EBADF;
        kmsg_t *m;
        r = msg_from_user(cur, ureq, &m);
        if (r) return r;
        zport_t *rp = hget(P, P->pend.rh, ZIPC_R_RECV)->port;
        port_hold(rp, ZIPC_R_SEND);
        m->reply = rp;
        r = enqueue(P, th->port, m);
        if (r == -EAGAIN) { kmsg_free(m); return wait_on(cur, P, regs, th->port, timeout); }
        if (r) { kmsg_free(m); return r; }
        P->pend.stage = 2;
    }
    zh_t *rh = hget(P, P->pend.rh, ZIPC_R_RECV);
    zport_t *rp = rh->port;
    if (rp->head) return deliver(cur, P, rp, urep);
    if (rp->send_refs == 0) return -EPIPE;       /* server closed/died without replying */
    return wait_on(cur, P, regs, rp, timeout);
}

static uint16_t poll_one(zipc_proc_t *P, struct zipc_pollfd *f)
{
    zh_t *h = hget(P, f->handle, 0);
    if (!h) return ZIPC_POLL_ERR;
    zport_t *p = h->port;
    uint16_t r = 0;
    if (h->rights & ZIPC_R_RECV) {
        if (p->head) r |= ZIPC_POLL_IN;
        else if (p->send_refs == 0) r |= ZIPC_POLL_IN | ZIPC_POLL_HUP;
    }
    if (h->rights & ZIPC_R_SEND) {
        if (p->recv_refs == 0) r |= ZIPC_POLL_OUT | ZIPC_POLL_HUP;
        else if (p->qlen < p->qmax) r |= ZIPC_POLL_OUT;
    }
    return r & (f->events | ZIPC_POLL_HUP);
}

static long op_poll(process_t *cur, zipc_proc_t *P, registers_t *regs, uint64_t ufds, uint64_t n, int64_t timeout)
{
    if (n == 0 || n > ZIPC_MAX_POLL) return -EINVAL;
    uint64_t bytes = n * sizeof(struct zipc_pollfd);
    if (!user_ok(cur, ufds, bytes)) return -EFAULT;
    struct zipc_pollfd f[ZIPC_MAX_POLL];
    from_user(f, ufds, bytes);
    long ready = 0;
    for (uint64_t i = 0; i < n; i++) { f[i].revents = poll_one(P, &f[i]); if (f[i].revents) ready++; }
    if (ready) { to_user(ufds, f, bytes); return ready; }
    return wait_on(cur, P, regs, &poll_chan, timeout);
}

static bool zipc_name_allowed(process_t *cur, const char *name)
{
    /* System service names are privileged: only init or a JO_F_SERVER image may register them. */
    bool system = !strncmp(name, "sys.", 4) || !strcmp(name, "elfd") || !strcmp(name, "vfs") || !strcmp(name, "init");
    if (!system) return true;
    if (cur->pid == 1) return true;
    if (cur->exec_flags & (1ULL << 1)) return true; /* JO_F_SERVER */
    return false;
}

static long op_register(process_t *cur, zipc_proc_t *P, zipc_t id, uint64_t uname)
{
    char name[ZIPC_NAME_MAX];
    long r = copy_name(cur, uname, name);
    if (r) return r;
    zh_t *h = hget(P, id, ZIPC_R_RECV);
    if (!h) return -EBADF;
    if (h->port->name_idx) return -EBUSY;
    if (!zipc_name_allowed(cur, name)) return -EPERM;
    int free_i = -1;
    for (int i = 0; i < MAX_NAMES; i++) {
        if (names[i].port) { if (!strcmp(names[i].name, name)) return -EEXIST; }
        else if (free_i < 0) free_i = i;
    }
    if (free_i < 0) return -ENOSPC;
    memcpy(names[free_i].name, name, ZIPC_NAME_MAX);
    names[free_i].port = h->port;
    names[free_i].owner = cur->pid;
    h->port->refs++;                              /* registry ref: no rights, doesn't affect HUP */
    h->port->name_idx = free_i + 1;
    return 0;
}

static void unname(int i)
{
    zport_t *p = names[i].port;
    p->name_idx = 0;
    names[i].port = NULL;
    names[i].name[0] = 0;
    if (--p->refs == 0) kfree(p);
}

static long op_unregister(process_t *cur, uint64_t uname)
{
    char name[ZIPC_NAME_MAX];
    long r = copy_name(cur, uname, name);
    if (r) return r;
    for (int i = 0; i < MAX_NAMES; i++)
        if (names[i].port && !strcmp(names[i].name, name)) {
            if (names[i].owner != cur->pid) return -EPERM;
            unname(i);
            return 0;
        }
    return -ENOENT;
}

static long op_lookup(process_t *cur, zipc_proc_t *P, uint64_t uname)
{
    char name[ZIPC_NAME_MAX];
    long r = copy_name(cur, uname, name);
    if (r) return r;
    for (int i = 0; i < MAX_NAMES; i++)
        if (names[i].port && !strcmp(names[i].name, name))
            return hinstall(P, names[i].port, ZIPC_R_SEND | ZIPC_R_GRANT);
    return -ENOENT;
}

static long op_stat(process_t *cur, zipc_proc_t *P, zipc_t id, uint64_t ust)
{
    if (!user_ok(cur, ust, sizeof(struct zipc_stat))) return -EFAULT;
    zh_t *h = hget(P, id, 0);
    if (!h) return -EBADF;
    struct zipc_stat s = { h->rights, h->port->qlen, h->port->send_refs, h->port->recv_refs };
    to_user(ust, &s, sizeof s);
    return 0;
}

/* ---- entry points ----------------------------------------------------- */

long zipc_syscall(registers_t *regs, uint64_t op, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4)
{
    process_t *cur = current_process;
    if (!cur) return -ESRCH;
    if (op == ZIPC_OP_INFO) return ZIPC_ABI_VERSION;

    uint64_t fl = spinlock_irq_save(&ipc_lock);
    zipc_proc_t *P = proc_ipc(cur, true);
    long r;
    if (!P) { spinlock_irq_restore(&ipc_lock, fl); return -ENOMEM; }

    if (cur->wait_reason == WAIT_IPC) { cur->wait_reason = WAIT_NONE; cur->wait_channel = NULL; }

    switch (op) {
    case ZIPC_OP_PORT:       r = op_port(cur, P); break;
    case ZIPC_OP_CLOSE:      r = op_close(P, (zipc_t)a1); break;
    case ZIPC_OP_DUP:        r = op_dup(P, (zipc_t)a1, (uint32_t)a2); break;
    case ZIPC_OP_SEND:       r = op_send(cur, P, regs, (zipc_t)a1, a2, (int64_t)a3); break;
    case ZIPC_OP_RECV:       r = op_recv(cur, P, regs, (zipc_t)a1, a2, (int64_t)a3); break;
    case ZIPC_OP_CALL:       r = op_call(cur, P, regs, (zipc_t)a1, a2, a3, (int64_t)a4); break;
    case ZIPC_OP_POLL:       r = op_poll(cur, P, regs, a1, a2, (int64_t)a3); break;
    case ZIPC_OP_REGISTER:   r = op_register(cur, P, (zipc_t)a1, a2); break;
    case ZIPC_OP_UNREGISTER: r = op_unregister(cur, a1); break;
    case ZIPC_OP_LOOKUP:     r = op_lookup(cur, P, a1); break;
    case ZIPC_OP_STAT:       r = op_stat(cur, P, (zipc_t)a1, a2); break;
    default:                 r = -ENOSYS; debugln("Unknown IPC Syscall: %zu", op); break;
    }

    if (r != ZIPC_BLOCK) {                        /* finished (ok or error): drop any restart state */
        if (P->pend.stage) { zh_t *h = hget(P, P->pend.rh, 0); if (h) hclose(h); }
        memset(&P->pend, 0, sizeof P->pend);
    }
    spinlock_irq_restore(&ipc_lock, fl);
    return r;
}

/* ---- kernel-initiated service call (ELF loader handoff) ---------------- */
/* The kernel is not a process, so it borrows the caller's IPC state to do a
 * zipc CALL to a named service. The caller is parked with the syscall
 * rewound; on the retry zipc_loader_result() consumes the reply. */

#define LOADER_RPC_TIMEOUT_MS  5000

/* Locked helper: abandon an in-flight loader call (timeout, death, error).
 * Queued replies still hold their own refs, so port_drop() is safe here. */
static void loader_abort_locked(process_t *cur, zipc_proc_t *P)
{
    zport_t *rp = P->loader.rp;
    p_debug("ipc", "loader_abort_locked: ENTRY rp=%p pid=%d", rp, cur ? (int)cur->pid : -1);
    if (!rp) return;
    P->loader.rp = NULL;
    rp->loader_waiting = false;
    cur->wait_reason = WAIT_NONE;
    cur->wait_channel = NULL;
    memset(&P->pend, 0, sizeof P->pend);
    port_drop(rp, ZIPC_R_SEND);            /* kernel's ref */
    port_drop(rp, ZIPC_R_RECV);            /* kernel's ref */
}

long zipc_loader_call(registers_t *regs, const char *name, uint64_t label,
                      uint64_t w0, uint64_t w1,
                      const uint8_t *data, uint32_t data_len)
{
    process_t *cur = current_process;
    if (!cur) return -ESRCH;
    if (data_len > ZIPC_MAX_DATA) return -EMSGSIZE;

    p_debug("ipc", "zipc_loader_call: ENTRY name='%s' label=%llu pid=%d", name, (unsigned long long)label, cur ? (int)cur->pid : -1);

    uint64_t fl = spinlock_irq_save(&ipc_lock);
    zipc_proc_t *P = proc_ipc(cur, true);
    if (!P) { spinlock_irq_restore(&ipc_lock, fl); return -ENOMEM; }

    /* Restart of an in-flight call: just re-park on the same reply port. */
    if (P->loader.rp) {
        p_debug("ipc", "zipc_loader_call: restart, waiting on rp=%p timeout=%dms", P->loader.rp, LOADER_RPC_TIMEOUT_MS);
        long r = wait_on(cur, P, regs, P->loader.rp, LOADER_RPC_TIMEOUT_MS);
        if (r != ZIPC_BLOCK) {
            p_debug("ipc", "zipc_loader_call: restart wait_on returned %ld, aborting", r);
            loader_abort_locked(cur, P);
        }
        spinlock_irq_restore(&ipc_lock, fl);
        return r;
    }

    int ni = -1;
    for (int i = 0; i < MAX_NAMES; i++)
        if (names[i].port && !strcmp(names[i].name, name)) { ni = i; break; }
    if (ni < 0) { spinlock_irq_restore(&ipc_lock, fl); return -ENOENT; }

    zport_t *rp = kzalloc(sizeof *rp);
    kmsg_t *m = kzalloc(sizeof *m);
    if (!rp || !m) {
        if (rp) kfree(rp);
        if (m) kfree(m);
        spinlock_irq_restore(&ipc_lock, fl);
        return -ENOMEM;
    }

    rp->qmax = 1;
    rp->loader_waiting = true;
    port_hold(rp, ZIPC_R_SEND);            /* kernel's own ref, held until reply */
    port_hold(rp, ZIPC_R_RECV);            /* kernel receives replies on this port */

    if (data_len) {
        m->data = kmalloc(data_len);
        if (!m->data) {
            port_drop(rp, ZIPC_R_SEND);
            kfree(m);
            spinlock_irq_restore(&ipc_lock, fl);
            return -ENOMEM;
        }
        memcpy(m->data, data, data_len);
    }
    m->data_len = data_len;
    m->label = label;
    m->w[0] = w0;
    m->w[1] = w1;
    m->sender = cur->pid;
    m->reply = rp;
    port_hold(rp, ZIPC_R_SEND);            /* ref carried by the request message */

    long r = enqueue(P, names[ni].port, m);
    if (r) {
        kmsg_free(m);                       /* also drops the message's reply ref */
        port_drop(rp, ZIPC_R_SEND);         /* kernel's ref */
        port_drop(rp, ZIPC_R_RECV);         /* kernel's ref */
        spinlock_irq_restore(&ipc_lock, fl);
        return r;
    }

    P->loader.rp = rp;
    memset(&P->pend, 0, sizeof P->pend);    /* fresh timeout window */
    p_debug("ipc", "zipc_loader_call: enqueued, setting loader.rp=%p, about to wait_on", rp);
    r = wait_on(cur, P, regs, rp, LOADER_RPC_TIMEOUT_MS);
    if (r != ZIPC_BLOCK) {
        p_debug("ipc", "zipc_loader_call: wait_on returned %ld (not BLOCK), aborting", r);
        loader_abort_locked(cur, P);
    } else {
        p_debug("ipc", "zipc_loader_call: wait_on returned ZIPC_BLOCK, parked caller");
    }
    spinlock_irq_restore(&ipc_lock, fl);
    return r;
}

long zipc_loader_result(uint64_t *word, uint8_t *buf, uint32_t cap, uint32_t *len)
{
    process_t *cur = current_process;
    if (!cur || !cur->ipc || !cur->ipc->loader.rp) {
        p_debug("ipc", "zipc_loader_result: no loader.rp (ipc=%p rp=%p), returning 0",
                cur ? cur->ipc : (void*)0, cur && cur->ipc ? cur->ipc->loader.rp : (void*)0);
        return 0;
    }

    uint64_t fl = spinlock_irq_save(&ipc_lock);
    zipc_proc_t *P = cur->ipc;
    zport_t *rp = P->loader.rp;
    long r = -EAGAIN;

    p_debug("ipc", "zipc_loader_result: entry, rp=%p head=%p send_refs=%u", rp, rp->head, rp->send_refs);

    if (rp->head) {
        kmsg_t *m = rp->head;
        rp->head = m->next;
        if (!rp->head) rp->tail = NULL;
        rp->qlen--;
        if (word) {
            word[0] = m->label;
            word[1] = m->w[0];
            word[2] = m->w[1];
            word[3] = m->w[2];
        }
        uint32_t n = 0;
        if (m->data_len) {
            n = m->data_len < cap ? m->data_len : cap;
            if (buf && n) memcpy(buf, m->data, n);
        }
        if (len) *len = n;
        kmsg_free(m);
        loader_abort_locked(cur, P);
        p_debug("ipc", "zipc_loader_result: consumed reply, label=%llu w0=%llu, returning 1", (unsigned long long)m->label, (unsigned long long)m->w[0]);
        r = 1;
    } else if (rp->send_refs <= 1) {
        /* Only our own send ref remains: the server died without replying. */
        p_debug("ipc", "zipc_loader_result: send_refs=%u <= 1, server died, returning -EPIPE", rp->send_refs);
        loader_abort_locked(cur, P);
        r = -EPIPE;
    } else {
        p_debug("ipc", "zipc_loader_result: no reply yet, returning -EAGAIN");
    }
    spinlock_irq_restore(&ipc_lock, fl);
    return r;
}

void zipc_process_exit(process_t *p)
{
    if (!p) return;
    uint64_t fl = spinlock_irq_save(&ipc_lock);

    /* Drop names owned by this process so services don't leak stale registry entries. */
    for (int i = 0; i < MAX_NAMES; i++) {
        if (names[i].port && names[i].owner == p->pid) {
            unname(i);
        }
    }

    zipc_proc_t *P = p->ipc;
    if (P) {
        if (P->loader.rp) {
            zport_t *rp = P->loader.rp;
            P->loader.rp = NULL;
            port_drop(rp, ZIPC_R_SEND);
        }
        p->ipc = NULL;
        for (int i = 0; i < MAX_HANDLES; i++) if (P->h[i].port) hclose(&P->h[i]);
    }
    spinlock_irq_restore(&ipc_lock, fl);
    if (P) kfree(P);
}
