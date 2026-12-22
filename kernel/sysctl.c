// bsd-ish sysctl
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <prelude.h>
#include <proc.h>
#include <sysctl.h>

extern uint64_t pmm_get_total_pages(void);
extern uint64_t pmm_get_free_pages(void);

#define SYSCTL_STR  1
#define SYSCTL_INT  2
#define SYSCTL_U64  3
#define SYSCTL_DYN  4

typedef struct sysctl_entry {
    const int oid[SYSCTL_MAXNAME];
    unsigned oidlen;
    const char *name;
    int kind;
    const void *ptr;
    size_t len;
    size_t (*get)(char *buf, size_t cap);
    int (*set)(char *buf, size_t cap);
} sysctl_entry_t;

static char kern_hostname[64] = "znu";

static size_t get_hostname(char *buf, size_t cap) {
    size_t n = strlen(kern_hostname) + 1;
    if (n > cap) n = cap;
    memcpy(buf, kern_hostname, n);
    return n;
}

static int set_hostname(char *buf, size_t len) {
    if (len == 0 || len >= sizeof(kern_hostname)) return -EINVAL;
    memcpy(kern_hostname, buf, len);
    kern_hostname[len] = '\0';
    return 0;
}

static size_t get_nprocs(char *buf, size_t cap) {
    unsigned n = 0;
    if (idle_process) n++;
    n += (unsigned)kthread_get_count();
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i] && processes[i]->state != TASK_ZOMBIE) n++;
    }
    uint32_t v = n;
    size_t len = sizeof(v) < cap ? sizeof(v) : cap;
    memcpy(buf, &v, len);
    return len;
}

static size_t get_totalram(char *buf, size_t cap) {
    uint64_t v = pmm_get_total_pages() * 4096;
    size_t len = sizeof(v) < cap ? sizeof(v) : cap;
    memcpy(buf, &v, len);
    return len;
}

static size_t get_freeram(char *buf, size_t cap) {
    uint64_t v = pmm_get_free_pages() * 4096;
    size_t len = sizeof(v) < cap ? sizeof(v) : cap;
    memcpy(buf, &v, len);
    return len;
}

static size_t get_ncpu(char *buf, size_t cap) {
    uint32_t v = 1;
    size_t len = sizeof(v) < cap ? sizeof(v) : cap;
    memcpy(buf, &v, len);
    return len;
}

static const int kern_maxproc = MAX_PROCESSES;

static const sysctl_entry_t sysctl_table[] = {
    {{CTL_KERN, KERN_OSTYPE},    2, "kern.ostype",    SYSCTL_STR, "znu", 4, NULL, NULL},
    {{CTL_KERN, KERN_OSRELEASE}, 2, "kern.osrelease", SYSCTL_STR, "0.1.0-alpha", 12, NULL, NULL},
    {{CTL_KERN, KERN_VERSION},   2, "kern.version",   SYSCTL_STR, "znu 0.1.0-alpha", 16, NULL, NULL},
    {{CTL_KERN, KERN_MAXPROC},   2, "kern.maxproc",   SYSCTL_INT, &kern_maxproc, sizeof(kern_maxproc), NULL, NULL},
    {{CTL_KERN, KERN_HOSTNAME},  2, "kern.hostname",  SYSCTL_DYN, NULL, 0, get_hostname, set_hostname},
    {{CTL_KERN, KERN_NPROCS},    2, "kern.nprocs",    SYSCTL_DYN, NULL, 0, get_nprocs, NULL},
    {{CTL_VM,   VM_TOTALRAM},    2, "vm.totalram",    SYSCTL_DYN, NULL, 0, get_totalram, NULL},
    {{CTL_VM,   VM_FREERAM},     2, "vm.freeram",     SYSCTL_DYN, NULL, 0, get_freeram, NULL},
    {{CTL_HW,   HW_NCPU},        2, "hw.ncpu",        SYSCTL_DYN, NULL, 0, get_ncpu, NULL},
    {{CTL_HW,   HW_PHYSMEM},     2, "hw.physmem",     SYSCTL_DYN, NULL, 0, get_totalram, NULL},
    {{CTL_HW,   HW_USERMEM},     2, "hw.usermem",     SYSCTL_DYN, NULL, 0, get_freeram, NULL},
};

#define SYSCTL_COUNT (sizeof(sysctl_table) / sizeof(sysctl_table[0]))

static const sysctl_entry_t *find_by_oid(const int *oid, unsigned len) {
    if (!oid || len == 0 || len > SYSCTL_MAXNAME) return NULL;
    for (unsigned i = 0; i < SYSCTL_COUNT; i++) {
        const sysctl_entry_t *e = &sysctl_table[i];
        if (e->oidlen != len) continue;
        int match = 1;
        for (unsigned j = 0; j < len; j++) {
            if (e->oid[j] != oid[j]) { match = 0; break; }
        }
        if (match) return e;
    }
    return NULL;
}

static const sysctl_entry_t *find_by_name(const char *name) {
    if (!name) return NULL;
    for (unsigned i = 0; i < SYSCTL_COUNT; i++) {
        if (!strcmp(sysctl_table[i].name, name)) return &sysctl_table[i];
    }
    return NULL;
}

static long sysctl_apply(const sysctl_entry_t *e,
                         void *oldp, size_t *oldlenp,
                         const void *newp, size_t newlen)
{
    size_t oldlen = 0;
    if (oldlenp) {
        if (!is_user_addr(oldlenp, sizeof(size_t))) return -EFAULT;
        stac();
        oldlen = *oldlenp;
        clac();
    }

    if (newp && newlen) {
        if (!e->set) return -EPERM;
        if (newlen > SYSCTL_MAXVAL) return -EINVAL;
        if (!is_user_addr((void*)newp, newlen)) return -EFAULT;
        char kset[SYSCTL_MAXVAL];
        stac();
        memcpy(kset, newp, newlen);
        clac();
        int r = e->set(kset, newlen);
        if (r < 0) return r;
    }

    char kbuf[SYSCTL_MAXVAL];
    size_t klen;
    if (e->kind == SYSCTL_DYN) {
        klen = e->get(kbuf, sizeof(kbuf));
    } else {
        klen = e->len;
        if (klen > sizeof(kbuf)) klen = sizeof(kbuf);
        memcpy(kbuf, e->ptr, klen);
    }

    if (oldlenp) {
        stac();
        *oldlenp = klen;
        clac();
    }
    if (oldp && oldlen) {
        size_t n = oldlen < klen ? oldlen : klen;
        if (!is_user_addr(oldp, n)) return -EFAULT;
        stac();
        memcpy(oldp, kbuf, n);
        clac();
    }
    return 0;
}

long sys_sysctl(const int *name, unsigned namelen,
                void *oldp, size_t *oldlenp,
                const void *newp, size_t newlen)
{
    if (!name || namelen == 0 || namelen > SYSCTL_MAXNAME) return -EINVAL;
    if (!is_user_addr((void*)name, namelen * sizeof(int))) return -EFAULT;
    int oid[SYSCTL_MAXNAME];
    stac();
    memcpy(oid, name, namelen * sizeof(int));
    clac();

    const sysctl_entry_t *e = find_by_oid(oid, namelen);
    if (!e) return -ENOENT;
    return sysctl_apply(e, oldp, oldlenp, newp, newlen);
}

long sys_sysctl_byname(const char *name,
                       void *oldp, size_t *oldlenp,
                       const void *newp, size_t newlen)
{
    if (!name) return -EINVAL;
    char kbuf[96];
    size_t i = 0;
    stac();
    for (; i < sizeof(kbuf) - 1; i++) {
        if (!is_user_addr((void*)&name[i], 1)) { clac(); return -EFAULT; }
        kbuf[i] = name[i];
        if (kbuf[i] == '\0') break;
    }
    clac();
    kbuf[i] = '\0';

    const sysctl_entry_t *e = find_by_name(kbuf);
    if (!e) return -ENOENT;
    return sysctl_apply(e, oldp, oldlenp, newp, newlen);
}
