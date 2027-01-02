#include <stdint.h>
#include <stdlib.h>
#include <syscall.h>
#include <stddef.h>
#include <string.h>
#include <proc.h>
#include <vfs.h>
#include <vfse.h>
#include <page.h>
#include <misc.h>
#include <stdio.h>
#include <errno.h>
#include <socket.h>
#include <kernel/display.h>
#include <kernel/tty.h>
#include <kernel/pty.h>
#include <fault.h>
#include <elf.h>
#include <fcntl.h>
#include <entropy.h>
#include <regs.h>
#include <ipc.h>
#include <znu_syscalls.h>
#include <znu/uaccess.h>
#include <sysctl.h>
#include <input.h>
#include <kernel/arch-fulfills.h>

extern void hcf(void);
extern void enable_nx_bit(void);
extern void syscall_entry(void);
extern void kernel_reboot(void);
extern void kernel_shutdown(void);
extern drbg_ctx_t k_drbg;
extern tty_t ttys[MAX_TTYS];

#define GRND_NONBLOCK 0x0001
#define GRND_RANDOM   0x0002
#define MSR_STAR         0xC0000081
#define MSR_LSTAR        0xC0000082
#define MSR_SFMASK       0xC0000084
#define MSR_GS_BASE      0xC0000101
#define MSR_KERNEL_GS_BASE 0xC0000102
#define EFER_MSR 0xC0000080
#define EFER_SCE (1 << 0) // System Call Enable

extern size_t keyboard_read(char* buf, size_t count);
extern uint64_t timekeeper_timefromboot(void);

#include <sys/stat.h>

static bool str_contains(const char* hay, const char* needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nl = strlen(needle);
    for (; *hay; hay++) {
        if (strncmp(hay, needle, nl) == 0) return true;
    }
    return false;
}

bool is_user_addr(void* ptr, size_t len) {
    return user_range_ok(ptr, len) != 0;
}

cpu_context_t main_cpu_context;

void x86_64_gs_init(uintptr_t kernel_stack_top) {
    main_cpu_context.kernel_stack = kernel_stack_top;
    main_cpu_context.user_stack_scratch = 0;

    uintptr_t kaddr = (uintptr_t)&main_cpu_context;

    /* IA32_KERNEL_GS_BASE: kernel per-CPU context. swapgs on syscall entry
       loads this into GS so [gs:0]/[gs:8] address the kernel context. */
    wrmsr(MSR_KERNEL_GS_BASE, (uint32_t)kaddr, (uint32_t)(kaddr >> 32));
    /* IA32_GS_BASE: user TLS. No user TLS page exists at init time, so keep
       GS invalid in user mode; any use faults cleanly instead of leaking
       kernel memory or silently aliasing the kernel context. */
    wrmsr(MSR_GS_BASE, 0, 0);

}

void gs_init(uintptr_t kernel_stack_top) {
    x86_64_gs_init(kernel_stack_top);
}

void syscall_init(void) {
    x86_64_syscall_init();
}

void enable_syscalls(void) {
}

void x86_64_syscall_init(void) {
    uint32_t lo, hi;

    uint32_t kernel_base = 0x08;
    uint32_t user_base = 0x10; // (0x10 + 8 = 0x18 for SS, 0x10 + 16 = 0x20 for CS)

    hi = (user_base << 16) | kernel_base;
    lo = 0;
    wrmsr(MSR_STAR, lo, hi);

    uintptr_t entry = (uintptr_t)syscall_entry;
    wrmsr(MSR_LSTAR, (uint32_t)entry, (uint32_t)(entry >> 32));

    wrmsr(MSR_SFMASK, 0x700, 0);

    // Enables the No-Execute bit in the EFER register so we can set pages to not be able to be executed
    enable_nx_bit();
    p_info("sys", "Syscall MSRs initialized.");

    uint32_t low, high;
    asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(EFER_MSR));

    low |= EFER_SCE;

    asm volatile("wrmsr" : : "a"(low), "d"(high), "c"(EFER_MSR));
}

#define UIO_BUFSZ 4096

#define AT_FDCWD            (-100)
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_REMOVEDIR        0x200
#define AT_SYMLINK_FOLLOW   0x400
#define AT_EMPTY_PATH       0x1000
#define FD_CLOEXEC          1
#define O_CLOEXEC           0x80000
#define O_ACCMODE           3

static const char* proc_cwd(void) {
    return (current_process && current_process->cwd[0]) ? current_process->cwd : "/";
}

static int node_path(vfs_node_t* node, char* out, size_t cap) {
    const char* parts[64];
    int n = 0;
    while (node && node->parent && n < 64) {
        parts[n++] = node->name;
        node = node->parent;
    }
    if (n >= 64) return -ENAMETOOLONG;
    size_t off = 0;
    for (int i = n - 1; i >= 0; i--) {
        int w = snprintf(out + off, cap - off, "/%s", parts[i]);
        if (w < 0 || (size_t)w >= cap - off) return -ENAMETOOLONG;
        off += (size_t)w;
    }
    if (off == 0) { out[0] = '/'; out[1] = '\0'; }
    return 0;
}

static int resolve_at_path(int dirfd, const char* upath, char* out, size_t cap) {
    char kpath[4096];
    int r = takein_str(kpath, upath, sizeof(kpath));
    if (r < 0) return r;
    if (kpath[0] == '/') {
        strncpy(out, kpath, cap - 1);
        out[cap - 1] = '\0';
        return 0;
    }

    char base[1024];
    if (dirfd == AT_FDCWD) {
        strncpy(base, proc_cwd(), sizeof(base) - 1);
        base[sizeof(base) - 1] = '\0';
    } else {
        if (!current_process || dirfd < 0 || dirfd >= MAX_FILES ||
            !current_process->files[dirfd] || !current_process->files[dirfd]->node)
            return -EBADF;
        vfs_node_t* dnode = current_process->files[dirfd]->node;
        if (dnode->type != VFS_DIRECTORY) return -ENOTDIR;
        r = node_path(dnode, base, sizeof(base));
        if (r < 0) return r;
    }

    size_t blen = strlen(base);
    if (blen && base[blen - 1] == '/') blen--;
    int w = snprintf(out, cap, "%.*s/%s", (int)blen, base, kpath);
    if (w < 0 || (size_t)w >= cap) return -ENAMETOOLONG;
    return 0;
}

static int resolve_parent(const char* path, vfs_node_t** parent_out, char* name, size_t name_cap) {
    char clean[4096];
    strncpy(clean, path, sizeof(clean) - 1);
    clean[sizeof(clean) - 1] = '\0';
    size_t len = strlen(clean);
    while (len > 1 && clean[len - 1] == '/') clean[--len] = '\0';

    char* slash = strrchr(clean, '/');
    if (!slash) return -EINVAL;
    if (slash == clean) {
        if (len == 1) return -EINVAL;
        *parent_out = root_node;
    } else {
        *slash = '\0';
        *parent_out = vfs_path_to_node(clean);
    }
    if (!*parent_out) return -ENOENT;
    if ((*parent_out)->type != VFS_DIRECTORY) return -ENOTDIR;

    const char* leaf = slash + 1;
    if (!leaf[0] || strcmp(leaf, ".") == 0 || strcmp(leaf, "..") == 0) return -EINVAL;
    strncpy(name, leaf, name_cap - 1);
    name[name_cap - 1] = '\0';
    return 0;
}

long sys_read(int fd, void* buf, size_t count) {
    if (fd < 0 || fd >= MAX_FILES) return -EBADF;
    if (!current_process) return -ESRCH;
    current_process->wait_reason = WAIT_NONE;
    current_process->wait_channel = NULL;

    vfs_file_t* file = current_process->files[fd];
    if (!file) return -EBADF;
    if (!buf || !user_range_ok(buf, count)) return -EFAULT;

    if (file->pipe) {
        struct vfse_pipe* p = file->pipe;
        if (p->read_closed) return 0;
        while (p->read_pos == p->write_pos) {
            if (p->write_closed) return 0;
            if (file->flags & O_NONBLOCK) return -EAGAIN;
            // Stale wakeups are harmless: always re-check the ring state.
            semaphore_wait(&p->data_sem);
            if (p->read_closed) return 0;
        }
        size_t n = 0;
        uint8_t* dst = (uint8_t*)buf;
        while (n < count && p->read_pos != p->write_pos) {
            dst[n++] = p->buffer[p->read_pos++];
            if (p->read_pos >= p->size) p->read_pos = 0;
        }
        semaphore_signal(&p->space_sem);
        return (long)n;
    }

    if (file->eventfd) {
        struct eventfd* efd = file->eventfd;
        if (count < 8) return -EINVAL;
        while (efd->count == 0) {
            if (file->flags & O_NONBLOCK) return -EAGAIN;
            sleep(1);
        }
        uint64_t val;
        if (efd->flags & 1) { /* EFD_SEMAPHORE */
            val = 1;
            efd->count--;
        } else {
            val = efd->count;
            efd->count = 0;
        }
        return takeout(buf, &val, 8) < 0 ? -EFAULT : 8;
    }

    if (file->socket) {
        return sock_io(file->socket, (void*)buf, count, false, (file->flags & O_NONBLOCK) != 0);
    }

    if (!file->node || !file->node->ops || !file->node->ops->read)
        return -EBADF;

    /* Block on evdev/mice input nodes when no data is available.
       Without this, callers like evtest busy-loop on -EAGAIN and freeze the system. */
    if (evdev_is_node(file->node)) {
        while (!evdev_has_pending_events(file->node)) {
            if (file->flags & O_NONBLOCK) return -EAGAIN;
            current_process->wait_reason = WAIT_IPC;
            current_process->wait_channel = file->node;
            current_process->wait_pid = -1;
            current_process->state = TASK_WAITING;
            arch_enable_interrupts();
            arch_ret_halt();
            arch_disable_interrupts();
            if (!current_process) return -EINTR;
        }
    }

    uint8_t kbuf[UIO_BUFSZ];
    size_t done = 0;
    while (done < count) {
        size_t chunk = count - done;
        if (chunk > sizeof(kbuf)) chunk = sizeof(kbuf);
        int ret = file->node->ops->read(file->node, kbuf, chunk, file->pos + done);
        if (ret == -EAGAIN && done == 0) return -EAGAIN;
        if (ret < 0) return done ? (long)done : (long)ret;
        if (ret == 0) break;
        if (takeout((uint8_t*)buf + done, kbuf, (size_t)ret) < 0)
            return done ? (long)done : -EFAULT;
        done += (size_t)ret;
        if ((size_t)ret < chunk) break;
    }
    file->pos += done;
    return (long)done;
}

long sys_write(int fd, const void* buf, size_t count) {
    if (!current_process) return -ESRCH;
    if (fd < 0 || fd >= MAX_FILES) return -EBADF;
    if (!buf || !user_range_ok(buf, count)) return -EFAULT;

    vfs_file_t* file = current_process->files[fd];
    if (!file) return -EBADF;
    if (!(file->flags & O_WRONLY) && !(file->flags & O_RDWR))
        return -EBADF;

    if (file->pipe) {
        struct vfse_pipe* p = file->pipe;
        const uint8_t* src = (const uint8_t*)buf;
        size_t n = 0;
        while (n < count) {
            if (p->read_closed) return n ? (long)n : -EPIPE;
            size_t wrote = 0;
            while (n < count) {
                size_t next = (p->write_pos + 1) % p->size;
                if (next == p->read_pos) break;
                p->buffer[p->write_pos] = src[n++];
                p->write_pos = next;
                wrote++;
            }
            if (wrote) semaphore_signal(&p->data_sem);
            if (n == count) break;
            if (file->flags & O_NONBLOCK) return n ? (long)n : -EAGAIN;
            // Ring is full; wait for the reader to drain space.
            semaphore_wait(&p->space_sem);
        }
        return (long)n;
    }

    if (file->eventfd) {
        struct eventfd* efd = file->eventfd;
        if (count != 8) return -EINVAL;
        uint64_t val;
        if (takein(&val, buf, 8) < 0) return -EFAULT;
        if (val == ~0ULL) return -EINVAL;
        while (efd->count > ~0ULL - val) {
            if (file->flags & O_NONBLOCK) return -EAGAIN;
            sleep(1);
        }
        efd->count += val;
        return 8;
    }

    if (file->socket) {
        return sock_io(file->socket, (void*)buf, count, true, (file->flags & O_NONBLOCK) != 0);
    }

    if (!file->node || !file->node->ops || !file->node->ops->write)
        return -EBADF;

    uint8_t kbuf[UIO_BUFSZ];
    size_t done = 0;
    while (done < count) {
        size_t chunk = count - done;
        if (chunk > sizeof(kbuf)) chunk = sizeof(kbuf);
        if (takein(kbuf, (const uint8_t*)buf + done, chunk) < 0)
            return done ? (long)done : -EFAULT;
        int ret = file->node->ops->write(file->node, kbuf, chunk, file->pos + done);
        if (ret < 0) return done ? (long)done : (long)ret;
        if (ret == 0) break;
        done += (size_t)ret;
        if ((size_t)ret < chunk) break;
    }
    file->pos += done;
    return (long)done;
}

static int k_open(int dirfd, const char* upath, int flags, uint32_t mode) {
    if (!current_process) return -EPERM;
    char abspath[4096];
    int r = resolve_at_path(dirfd, upath, abspath, sizeof(abspath));
    if (r < 0) return r;

    vfs_node_t* node = vfs_path_to_node(abspath);
    if (!node && (flags & O_CREAT)) {
        vfs_node_t* parent;
        char name[128];
        r = resolve_parent(abspath, &parent, name, sizeof(name));
        if (r < 0) return r;
        uint32_t perm = (mode ? (mode & 07777) : 0666) & ~current_process->umask;
        r = vfs_create_node_at(parent, name, perm);
        if (r < 0) return r;
        node = vfs_find_child(parent, name);
    } else if (node && (flags & O_CREAT) && (flags & O_EXCL)) {
        return -EEXIST;
    }
    if (!node) return -ENOENT;
    if (pty_is_ptmx(node)) {
        node = pty_open_master();
        if (!node) return -ENODEV;
    }
    if ((flags & O_DIRECTORY) && node->type != VFS_DIRECTORY) return -ENOTDIR;
    if ((flags & O_TRUNC) && (flags & (O_WRONLY | O_RDWR)) && node->type == VFS_FILE)
        node->size = 0;

    for (int i = 0; i < MAX_FILES; i++) {
        if (current_process->files[i] == NULL) {
            vfs_file_t* file = kzalloc(sizeof(vfs_file_t));
            if (!file) return -ENOMEM;
            file->node = node;
            file->pos = (flags & O_APPEND) ? node->size : 0;
            file->flags = flags;
            file->fd_flags = (flags & O_CLOEXEC) ? FD_CLOEXEC : 0;
            if (node->type == VFS_SOCKET) {
                file->socket = (struct socket*)node->data;
            }
            current_process->files[i] = file;
            return i;
        }
    }
    return -EMFILE;
}

int sys_open(const char* path, int flags) {
    return k_open(AT_FDCWD, path, flags, 0666);
}

int sys_openat(int dirfd, const char* path, int flags, uint32_t mode) {
    return k_open(dirfd, path, flags, mode);
}

int sys_close(int fd) {
    if (!current_process || fd < 0 || fd >= MAX_FILES) return -EBADF;
    vfs_file_t* file = current_process->files[fd];
    if (!file) return -EBADF;
    current_process->files[fd] = NULL;

    if (file->pipe) {
        struct vfse_pipe* p = file->pipe;
        if ((file->flags & O_ACCMODE) == O_RDONLY) {
            if (p->read_refs > 0 && --p->read_refs == 0) p->read_closed = true;
        } else {
            if (p->write_refs > 0 && --p->write_refs == 0) p->write_closed = true;
        }
        semaphore_signal(&p->data_sem);
        semaphore_signal(&p->space_sem);
        if (--p->ref_count <= 0) {
            if (p->buffer) kfree(p->buffer);
            kfree(p);
        }
    }

    if (file->eventfd) {
        struct eventfd* efd = file->eventfd;
        if (--efd->ref_count <= 0) kfree(efd);
    }

    if (file->socket) {
        sock_release(file->socket);
    }

    if (epoll_ctxs[fd] && current_process && epoll_ctxs[fd]->owner_pid == current_process->pid) {
        kfree(epoll_ctxs[fd]);
        epoll_ctxs[fd] = NULL;
    }

    kfree(file);
    return 0;
}

static int k_pipe(int fds[2], int flags) {
    if (!current_process || !fds) return -EFAULT;
    struct vfse_pipe* p = kmalloc(sizeof(*p));
    if (!p) return -ENOMEM;
    p->size = 4096;
    p->buffer = kmalloc(p->size);
    if (!p->buffer) { kfree(p); return -ENOMEM; }
    p->read_pos = 0;
    p->write_pos = 0;
    p->read_closed = false;
    p->write_closed = false;
    p->read_refs = 1;
    p->write_refs = 1;
    p->ref_count = 2;
    semaphore_init(&p->data_sem, 0);
    semaphore_init(&p->space_sem, 1);

    int rfd = -1, wfd = -1;
    for (int i = 0; i < MAX_FILES; i++) {
        if (!current_process->files[i]) { rfd = i; break; }
    }
    for (int i = (rfd >= 0 ? rfd + 1 : 0); i < MAX_FILES; i++) {
        if (!current_process->files[i]) { wfd = i; break; }
    }
    if (rfd < 0 || wfd < 0) { kfree(p->buffer); kfree(p); return -EMFILE; }

    vfs_file_t* r = kzalloc(sizeof(vfs_file_t));
    vfs_file_t* w = kzalloc(sizeof(vfs_file_t));
    if (!r || !w) {
        if (r) kfree(r);
        if (w) kfree(w);
        kfree(p->buffer);
        kfree(p);
        return -ENOMEM;
    }
    r->pipe = p;
    w->pipe = p;
    r->flags = O_RDONLY | (flags & O_NONBLOCK);
    w->flags = O_WRONLY | (flags & O_NONBLOCK);
    r->fd_flags = (flags & O_CLOEXEC) ? FD_CLOEXEC : 0;
    w->fd_flags = (flags & O_CLOEXEC) ? FD_CLOEXEC : 0;
    current_process->files[rfd] = r;
    current_process->files[wfd] = w;
    fds[0] = rfd;
    fds[1] = wfd;
    return 0;
}

static int k_eventfd(unsigned int initval, int flags) {
    if (!current_process) return -ESRCH;
    if (flags & ~(O_CLOEXEC | O_NONBLOCK | 1)) return -EINVAL;
    struct eventfd* efd = kzalloc(sizeof(*efd));
    if (!efd) return -ENOMEM;
    efd->count = initval;
    efd->flags = (unsigned int)flags;
    efd->ref_count = 1;
    int fd = -1;
    for (int i = 0; i < MAX_FILES; i++) {
        if (!current_process->files[i]) { fd = i; break; }
    }
    if (fd < 0) { kfree(efd); return -EMFILE; }
    vfs_file_t* f = kzalloc(sizeof(vfs_file_t));
    if (!f) { kfree(efd); return -ENOMEM; }
    f->flags = O_RDWR | (flags & O_NONBLOCK);
    f->fd_flags = (flags & O_CLOEXEC) ? FD_CLOEXEC : 0;
    f->eventfd = efd;
    current_process->files[fd] = f;
    return fd;
}

static int k_dup(int oldfd) {
    if (!current_process || oldfd < 0 || oldfd >= MAX_FILES ||
        !current_process->files[oldfd]) return -EBADF;
    for (int i = 0; i < MAX_FILES; i++) {
        if (!current_process->files[i]) {
            vfs_file_t* nf = dup_file(current_process->files[oldfd]);
            if (!nf) return -ENOMEM;
            current_process->files[i] = nf;
            return i;
        }
    }
    return -EMFILE;
}

static int k_dup2(int oldfd, int newfd, int flags) {
    if (!current_process || oldfd < 0 || oldfd >= MAX_FILES ||
        newfd < 0 || newfd >= MAX_FILES || !current_process->files[oldfd]) return -EBADF;
    if (oldfd == newfd) return newfd;
    if (current_process->files[newfd]) {
        int r = sys_close(newfd);
        if (r < 0) return r;
    }
    vfs_file_t* nf = dup_file(current_process->files[oldfd]);
    if (!nf) return -ENOMEM;
    nf->fd_flags = flags ? FD_CLOEXEC : 0;
    current_process->files[newfd] = nf;
    return newfd;
}

static int k_mkdirat(int dirfd, const char* upath, uint32_t mode) {
    char abspath[4096];
    int r = resolve_at_path(dirfd, upath, abspath, sizeof(abspath));
    if (r < 0) return r;
    vfs_node_t* parent;
    char name[128];
    r = resolve_parent(abspath, &parent, name, sizeof(name));
    if (r < 0) return r;
    uint32_t perm = (mode ? (mode & 07777) : 0777) & ~current_process->umask;
    return vfs_mkdir_node(parent, name, perm);
}

static int k_unlinkat(int dirfd, const char* upath, int flags) {
    char abspath[4096];
    int r = resolve_at_path(dirfd, upath, abspath, sizeof(abspath));
    if (r < 0) return r;
    vfs_node_t* parent;
    char name[128];
    r = resolve_parent(abspath, &parent, name, sizeof(name));
    if (r < 0) return r;
    return vfs_unlink_node(parent, name, (flags & AT_REMOVEDIR) != 0);
}

static int k_symlinkat(const char* utarget, int dirfd, const char* ulinkpath) {
    char target[4096], abspath[4096];
    int r = takein_str(target, utarget, sizeof(target));
    if (r < 0) return r;
    r = resolve_at_path(dirfd, ulinkpath, abspath, sizeof(abspath));
    if (r < 0) return r;
    vfs_node_t* parent;
    char name[128];
    r = resolve_parent(abspath, &parent, name, sizeof(name));
    if (r < 0) return r;
    return vfs_symlink_node(parent, name, target);
}

static int k_linkat(int olddirfd, const char* uoldpath, int newdirfd, const char* unewpath, int flags) {
    (void)flags;
    char oldpath[4096], newpath[4096];
    int r = resolve_at_path(olddirfd, uoldpath, oldpath, sizeof(oldpath));
    if (r < 0) return r;
    vfs_node_t* node = vfs_path_to_node_nofollow(oldpath);
    if (!node) return -ENOENT;
    r = resolve_at_path(newdirfd, unewpath, newpath, sizeof(newpath));
    if (r < 0) return r;
    vfs_node_t* parent;
    char name[128];
    r = resolve_parent(newpath, &parent, name, sizeof(name));
    if (r < 0) return r;
    return vfs_link_node(parent, name, node);
}

static int k_readlinkat(int dirfd, const char* upath, char* ubuf, size_t bufsize) {
    char abspath[4096];
    int r = resolve_at_path(dirfd, upath, abspath, sizeof(abspath));
    if (r < 0) return r;
    vfs_node_t* node = vfs_path_to_node_nofollow(abspath);
    if (!node) return -ENOENT;
    if (node->type != VFS_SYMLINK || !node->link_target) return -EINVAL;
    size_t len = strlen(node->link_target);
    if (len > bufsize) len = bufsize;
    if (len && (!ubuf || takeout(ubuf, node->link_target, len) < 0)) return -EFAULT;
    return (int)len;
}

static int k_renameat(int olddirfd, const char* uold, int newdirfd, const char* unew) {
    char oldpath[4096], newpath[4096];
    int r = resolve_at_path(olddirfd, uold, oldpath, sizeof(oldpath));
    if (r < 0) return r;
    r = resolve_at_path(newdirfd, unew, newpath, sizeof(newpath));
    if (r < 0) return r;
    vfs_node_t *op, *np;
    char on[128], nn[128];
    r = resolve_parent(oldpath, &op, on, sizeof(on));
    if (r < 0) return r;
    r = resolve_parent(newpath, &np, nn, sizeof(nn));
    if (r < 0) return r;
    return vfs_rename_node(op, on, np, nn);
}

static int k_fchmodat(int dirfd, const char* upath, uint32_t mode, int flags) {
    char abspath[4096];
    int r = resolve_at_path(dirfd, upath, abspath, sizeof(abspath));
    if (r < 0) return r;
    vfs_node_t* node = (flags & AT_SYMLINK_NOFOLLOW)
        ? vfs_path_to_node_nofollow(abspath) : vfs_path_to_node(abspath);
    if (!node) return -ENOENT;
    node->mode = mode & 07777;
    return 0;
}

static int k_faccessat(int dirfd, const char* upath, int mode, int flags) {
    char abspath[4096];
    int r = resolve_at_path(dirfd, upath, abspath, sizeof(abspath));
    if (r < 0) return r;
    vfs_node_t* node = (flags & AT_SYMLINK_NOFOLLOW)
        ? vfs_path_to_node_nofollow(abspath) : vfs_path_to_node(abspath);
    return node ? 0 : -ENOENT;
}

static int k_ftruncate(int fd, uint64_t len) {
    if (!current_process || fd < 0 || fd >= MAX_FILES) return -EBADF;
    vfs_file_t* f = current_process->files[fd];
    if (!f || !f->node || f->node->type != VFS_FILE) return -EINVAL;
    if (!(f->flags & (O_WRONLY | O_RDWR))) return -EBADF;
    if (len > f->node->size) {
        void* nb = krealloc((void*)f->node->data, len);
        if (!nb) return -ENOMEM;
        memset((uint8_t*)nb + f->node->size, 0, len - f->node->size);
        f->node->data = (uintptr_t)nb;
    }
    f->node->size = len;
    return 0;
}

#define POLLIN      0x001
#define POLLOUT     0x004
#define POLLERR     0x008
#define POLLHUP     0x010
#define POLLNVAL    0x020

struct pollfd {
    int fd;
    short events;
    short revents;
};

static short poll_revents(vfs_file_t* f) {
    if (f->eventfd) {
        return (f->eventfd->count > 0 ? POLLIN : 0) | POLLOUT;
    }
    if (f->pipe) {
        struct vfse_pipe* p = f->pipe;
        short r = 0;
        bool rdonly = (f->flags & O_ACCMODE) == O_RDONLY;
        bool wronly = (f->flags & O_ACCMODE) == O_WRONLY;
        if (!rdonly) {
            if (p->read_pos != p->write_pos || p->read_closed)
                r |= POLLOUT | (p->read_closed ? POLLHUP : 0);
        }
        if (!wronly) {
            if (p->read_pos != p->write_pos || p->write_closed)
                r |= POLLIN | (p->write_closed ? POLLHUP : 0);
        }
        return r;
    }
    if (f->socket) {
        unsigned int mask = sock_poll(f->socket);
        short r = 0;
        if (mask & EPOLLIN) r |= POLLIN;
        if (mask & EPOLLOUT) r |= POLLOUT;
        if (mask & EPOLLERR) r |= POLLERR;
        if (mask & EPOLLHUP) r |= POLLHUP;
        if (mask & EPOLLRDHUP) r |= POLLHUP;
        return r;
    }
    if (!f->node) return POLLNVAL;
    if (evdev_is_node(f->node)) {
        short r = POLLOUT;
        if (evdev_has_pending_events(f->node)) r |= POLLIN;
        return r;
    }
    if (f->node == tty_devices[0].node || f->node == tty_devices[1].node) {
        tty_t* t = (f->node == tty_devices[1].node)
            ? tty_devices[1].tty : &ttys[active_tty];
        short r = POLLOUT;
        if (t && t->cooked_head != t->cooked_tail) r |= POLLIN;
        return r;
    }
    short prv = pty_poll_node(f->node);
    if (prv) return prv;
    return POLLIN | POLLOUT;
}

static int k_poll(struct pollfd* ufds, unsigned long nfds, int timeout) {
    if (nfds > 1024 || (nfds && !ufds) || !user_range_ok(ufds, nfds * sizeof(struct pollfd)))
        return -EINVAL;
    if (!current_process) return -ENOSYS;

    struct pollfd* pfds = nfds ? kzalloc(nfds * sizeof(struct pollfd)) : NULL;
    if (nfds && !pfds) return -ENOMEM;
    if (nfds && takein(pfds, ufds, nfds * sizeof(struct pollfd)) < 0) {
        kfree(pfds);
        return -EFAULT;
    }

    int ready = 0;
    for (int elapsed = 0; ; elapsed++) {
        ready = 0;
        for (unsigned long i = 0; i < nfds; i++) {
            short rev = 0;
            int fd = pfds[i].fd;
            if (fd >= 0) {
                if (fd >= MAX_FILES || !current_process->files[fd])
                    rev = POLLNVAL;
                else
                    rev = poll_revents(current_process->files[fd]) & (pfds[i].events | POLLERR | POLLHUP);
            }
            pfds[i].revents = rev;
            if (rev) ready++;
        }
        if (ready || timeout == 0 || (timeout > 0 && elapsed >= timeout)) break;
        sleep(1);
    }

    int r = (nfds && takeout(ufds, pfds, nfds * sizeof(struct pollfd)) < 0) ? -EFAULT : ready;
    kfree(pfds);
    return r;
}

static unsigned char vfs_to_dtype(int type) {
    switch (type) {
        case VFS_DIRECTORY: return DT_DIR;
        case VFS_FILE:      return DT_REG;
        case VFS_DEVICE:    return DT_CHR;
        case VFS_SYMLINK:   return DT_LNK;
        default:            return DT_UNKNOWN;
    }
}

static int count_dirents(const uint8_t* buf, int bytes) {
    int n = 0;
    for (int off = 0; off + 19 <= bytes; ) {
        const struct linux_dirent64* d = (const struct linux_dirent64*)(buf + off);
        if (d->d_reclen < 19 || off + d->d_reclen > bytes) break;
        off += d->d_reclen;
        n++;
    }
    return n;
}

int sys_getdents(int fd, void* buf, size_t count) {
    if (!current_process || fd < 0 || fd >= MAX_FILES) return -EBADF;
    vfs_file_t* file = current_process->files[fd];
    if (!file || !file->node) return -EBADF;
    if (file->node->type != VFS_DIRECTORY) return -ENOTDIR;
    if (!buf || !user_range_ok(buf, count)) return -EFAULT;

    if (file->node->is_mountpoint && file->node->ops->readdir) {
        uint8_t kbuf[UIO_BUFSZ];
        size_t cap = count < sizeof(kbuf) ? count : sizeof(kbuf);
        int bytes = file->node->ops->readdir(file->node, file->pos, kbuf, cap);
        if (bytes > 0) {
            if (takeout(buf, kbuf, (size_t)bytes) < 0) return -EFAULT;
            file->pos += count_dirents(kbuf, bytes);
        }
        return bytes;
    }

    vfs_node_t* child = file->node->children;
    for (int i = 0; i < (int)file->pos && child; i++) child = child->next;

    int read = 0;
    while (child) {
        size_t namelen = strlen(child->name);
        if (namelen >= 480) namelen = 479;
        int reclen = (19 + namelen + 1 + 7) & ~7;
        if (read + reclen > count) break;

        uint8_t rec[512] = {0};
        struct linux_dirent64* dent = (struct linux_dirent64*)rec;
        dent->d_ino = (uint64_t)(uintptr_t)child;
        dent->d_off = (int64_t)file->pos + 1;
        dent->d_reclen = (unsigned short)reclen;
        dent->d_type = vfs_to_dtype(child->type);
        memcpy(dent->d_name, child->name, namelen);

        if (takeout((uint8_t*)buf + read, rec, (size_t)reclen) < 0)
            return read ? read : -EFAULT;
        read += reclen;
        file->pos++;
        child = child->next;
    }
    return read;
}

struct sysinfo {
    long uptime;
    unsigned long loads[3];
    unsigned long totalram;
    unsigned long freeram;
    unsigned long sharedram;
    unsigned long bufferram;
    unsigned long totalswap;
    unsigned long freeswap;
    unsigned short procs;
    unsigned long totalhigh;
    unsigned long freehigh;
    unsigned int mem_unit;
    char _f[20-2*sizeof(long)-sizeof(int)];
};

extern uint64_t pmm_get_total_pages(void);
extern uint64_t pmm_get_free_pages(void);
extern int process_count;

int sys_sysinfo(struct sysinfo* info) {
    if (!info || !user_range_ok(info, sizeof(struct sysinfo))) return -EFAULT;

    struct sysinfo kinfo;
    memset(&kinfo, 0, sizeof(kinfo));
    
    kinfo.totalram = pmm_get_total_pages() * 4096;
    kinfo.freeram = pmm_get_free_pages() * 4096;
    {
        unsigned n = 0;
        if (idle_process) n++;
        n += (unsigned)kthread_get_count();
        for (int i = 0; i < MAX_PROCESSES; i++) {
            if (processes[i] && processes[i]->state != TASK_ZOMBIE) n++;
        }
        kinfo.procs = (unsigned short)n;
    }
    kinfo.mem_unit = 1;
    
    return takeout(info, &kinfo, sizeof(struct sysinfo));
}

static void fill_stat(vfs_node_t* node, struct stat* kstat) {
    memset(kstat, 0, sizeof(*kstat));
    kstat->st_dev = 0;
    kstat->st_ino = (ino_t)(uintptr_t)node;
    kstat->st_nlink = 1;
    kstat->st_uid = node->uid;
    kstat->st_gid = node->gid;
    kstat->st_size = (node->type == VFS_SYMLINK && node->link_target)
        ? strlen(node->link_target) : node->size;
    kstat->st_blksize = 4096;
    kstat->st_blocks = (kstat->st_size + 511) / 512;
    int perm = node->mode ? (node->mode & 07777)
        : (node->type == VFS_DEVICE ? 0666 : 0755);
    if (node->type == VFS_FILE) kstat->st_mode = S_IFREG | perm;
    else if (node->type == VFS_DIRECTORY) kstat->st_mode = S_IFDIR | perm;
    else if (node->type == VFS_DEVICE) kstat->st_mode = S_IFCHR | perm;
    else if (node->type == VFS_SYMLINK) kstat->st_mode = S_IFLNK | 0777;
}

static int stat_path(const char* upath, struct stat* buf, bool follow) {
    if (!buf || !user_range_ok(buf, sizeof(struct stat))) return -EFAULT;
    char kpath[4096];
    int pr = resolve_at_path(AT_FDCWD, upath, kpath, sizeof(kpath));
    if (pr < 0) return pr;
    vfs_node_t* node = follow ? vfs_path_to_node(kpath) : vfs_path_to_node_nofollow(kpath);
    if (!node) return -ENOENT;
    struct stat kstat;
    fill_stat(node, &kstat);
    return takeout(buf, &kstat, sizeof(struct stat));
}

int sys_stat(const char* path, struct stat* buf) {
    return stat_path(path, buf, true);
}

int sys_lstat(const char* path, struct stat* buf) {
    return stat_path(path, buf, false);
}

int sys_fstat(int fd, struct stat* buf) {
    if (fd < 0 || fd >= MAX_FILES) return -EBADF;
    if (!buf || !user_range_ok(buf, sizeof(struct stat))) return -EFAULT;
    if (!current_process || !current_process->files[fd]) return -EBADF;

    vfs_file_t* file = current_process->files[fd];
    struct stat kstat;
    if (file->pipe || file->eventfd) {
        memset(&kstat, 0, sizeof(kstat));
        kstat.st_mode = S_IFIFO | 0600;
        kstat.st_nlink = 1;
        kstat.st_blksize = 4096;
        return takeout(buf, &kstat, sizeof(kstat));
    }
    vfs_node_t* node = file->node;
    if (!node) return -EBADF;

    fill_stat(node, &kstat);
    return takeout(buf, &kstat, sizeof(struct stat));
}

long sys_lseek(int fd, int64_t off, int whence) {
    if (!current_process || fd < 0 || fd >= MAX_FILES) return -EBADF;
    vfs_file_t* f = current_process->files[fd];
    if (!f || !f->node) return -EBADF;
    int64_t base;
    if (whence == 0) base = 0;
    else if (whence == 1) base = (int64_t)f->pos;
    else if (whence == 2) {
        if (f->node->type != VFS_FILE) return -ESPIPE;
        base = (int64_t)f->node->size;
    } else return -EINVAL;
    int64_t np = base + off;
    if (np < 0) return -EINVAL;
    f->pos = (size_t)np;
    return np;
}

long sys_pread(int fd, void* buf, size_t count, uint64_t offset) {
    if (!current_process || fd < 0 || fd >= MAX_FILES) return -EBADF;
    vfs_file_t* file = current_process->files[fd];
    if (!file || !file->node || !file->node->ops || !file->node->ops->read) return -EBADF;
    if (!buf || !user_range_ok(buf, count)) return -EFAULT;
    uint8_t kbuf[UIO_BUFSZ];
    size_t done = 0;
    while (done < count) {
        size_t chunk = count - done;
        if (chunk > sizeof(kbuf)) chunk = sizeof(kbuf);
        int ret = file->node->ops->read(file->node, kbuf, chunk, (size_t)(offset + done));
        if (ret < 0) return done ? (long)done : (long)ret;
        if (ret == 0) break;
        if (takeout((uint8_t*)buf + done, kbuf, (size_t)ret) < 0)
            return done ? (long)done : -EFAULT;
        done += (size_t)ret;
        if ((size_t)ret < chunk) break;
    }
    return (long)done;
}

long sys_pwrite(int fd, const void* buf, size_t count, uint64_t offset) {
    if (!current_process || fd < 0 || fd >= MAX_FILES) return -EBADF;
    vfs_file_t* file = current_process->files[fd];
    if (!file || !file->node || !file->node->ops || !file->node->ops->write) return -EBADF;
    if (!buf || !user_range_ok(buf, count)) return -EFAULT;
    uint8_t kbuf[UIO_BUFSZ];
    size_t done = 0;
    while (done < count) {
        size_t chunk = count - done;
        if (chunk > sizeof(kbuf)) chunk = sizeof(kbuf);
        if (takein(kbuf, (const uint8_t*)buf + done, chunk) < 0)
            return done ? (long)done : -EFAULT;
        int ret = file->node->ops->write(file->node, kbuf, chunk, (size_t)(offset + done));
        if (ret < 0) return done ? (long)done : (long)ret;
        if (ret == 0) break;
        done += (size_t)ret;
        if ((size_t)ret < chunk) break;
    }
    return (long)done;
}

long sys_fcntl(int fd, int cmd, long arg) {
    if (!current_process || fd < 0 || fd >= MAX_FILES) return -EBADF;
    vfs_file_t* f = current_process->files[fd];
    if (!f) return -EBADF;
    if (cmd == 3) return f->flags;
    if (cmd == 1) return f->fd_flags;
    if (cmd == 2) { f->fd_flags = (int)arg & FD_CLOEXEC; return 0; }
    if (cmd == 4) {
        f->flags = (f->flags & ~(O_NONBLOCK | O_APPEND)) | ((int)arg & (O_NONBLOCK | O_APPEND));
        return 0;
    }
    if (cmd == 0 || cmd == 1030) {
        int minfd = (int)arg;
        if (minfd < 0 || minfd >= MAX_FILES) return -EINVAL;
        for (int i = minfd; i < MAX_FILES; i++) {
            if (!current_process->files[i]) {
                vfs_file_t* nf = dup_file(f);
                if (!nf) return -ENOMEM;
                if (cmd == 1030) nf->fd_flags = FD_CLOEXEC;
                current_process->files[i] = nf;
                return i;
            }
        }
        return -EMFILE;
    }
    return -EINVAL;
}

// Pack a loader request as: path\0 argv[]\0 \0 envp[]\0 \0 (<= ZIPC_MAX_DATA).
static uint32_t loader_pack_args(uint8_t *buf, uint32_t cap,
                                 const char *path, char **argv, char **envp)
{
    uint32_t off = 0;
#define LOADER_PUT(s) do {                                  \
        size_t l_ = strlen(s) + 1;                          \
        if ((uint64_t)off + l_ > cap) return 0;              \
        memcpy(buf + off, (s), l_); off += (uint32_t)l_;     \
    } while (0)
    if (!path) return 0;
    LOADER_PUT(path);
    if (argv) for (int i = 0; argv[i]; i++) LOADER_PUT(argv[i]);
    if (off + 1 > cap) return 0;
    buf[off++] = 0;
    if (envp) for (int i = 0; envp[i]; i++) LOADER_PUT(envp[i]);
    if (off + 1 > cap) return 0;
    buf[off++] = 0;
    return off;
#undef LOADER_PUT
}

#define MAX_USER_ARGS 256

static char** takein_argv(char *const *uarr) {
    if (!uarr || !user_range_ok(uarr, sizeof(char*))) return NULL;
    char **out = kzalloc(sizeof(char*) * (MAX_USER_ARGS + 1));
    if (!out) return NULL;
    int n = 0;
    for (; n < MAX_USER_ARGS; n++) {
        char *u_arg;
        if (takein(&u_arg, &uarr[n], sizeof(char*)) < 0) goto fail;
        if (!u_arg) break;
        char *k_arg = kmalloc(256);
        if (!k_arg) goto fail;
        if (takein_str(k_arg, u_arg, 256) < 0) { kfree(k_arg); goto fail; }
        out[n] = k_arg;
    }
    out[n] = NULL;
    return out;
fail:
    for (int i = 0; i < n; i++) kfree(out[i]);
    kfree(out);
    return NULL;
}

long sys_spawn(const char* path, char** argv, char** envp, registers_t* regs) {
    if (!current_process) return -ESRCH;

    // Re-entered after an elfd RPC blocked us? Consume the reply first.
    {
        uint64_t word[4]; uint32_t rlen = 0;
        long rr = zipc_loader_result(word, NULL, 0, &rlen);
        if (rr == 1) {
            if ((int64_t)word[0] < 0) return (long)(int64_t)word[0];
            proc_api_reparent(word[1], current_process->pid);
            return (long)word[1];
        }
        if (rr == -EAGAIN) {
            return zipc_loader_call(regs, "elfd", 0, 0, 0, NULL, 0);
        }
        if (rr < 0) return rr;
    }

    char kpath[256];
    int pr = takein_str(kpath, path, sizeof(kpath));
    if (pr < 0) return pr;

    vfs_node_t* node = vfs_path_to_node(kpath);
    if (!node) return -ENOENT;
    if (node->type != VFS_FILE) return -EACCES;

    char** k_argv = takein_argv(argv);
    char** k_envp = takein_argv(envp);

    uint8_t* image = NULL;
    bool allocated = false;
    if (node->ops && node->ops->read) {
        image = kmalloc(node->size);
        allocated = true;
        if (!image) return -ENOMEM;
        int read_bytes = node->ops->read(node, image, node->size, 0);
        if (read_bytes <= 0) { kfree(image); return -EIO; }
    } else {
        image = (uint8_t*)node->data;
    }

    // Only jell-o images are spawned in-kernel. ELF is delegated to /bin/elfd.
    extern int image_is_jo(const void *data, uint64_t size);
    extern process_t* create_process_from_jo(const uint8_t* data, uint64_t size, char** argv, char** envp);
    process_t* proc = NULL;
    if (image_is_jo(image, node->size)) {
        proc = create_process_from_jo(image, node->size, k_argv, k_envp);
    } else {
        uint8_t blob[ZIPC_MAX_DATA];
        uint32_t blen = loader_pack_args(blob, sizeof blob, kpath, k_argv, k_envp);
        long r = -E2BIG;
        if (blen) {
            r = zipc_loader_call(regs, "elfd", ELFD_SPAWN,
                                 current_process->pid, 0, blob, blen);
        }
        if (allocated && image) kfree(image);
        if (k_argv) { for (int j=0; k_argv[j]; j++) kfree(k_argv[j]); kfree(k_argv); }
        if (k_envp) { for (int j=0; k_envp[j]; j++) kfree(k_envp[j]); kfree(k_envp); }
        return r;                               // ZIPC_BLOCK parks the caller
    }

    if (allocated && image) kfree(image);
    if (k_argv) { for (int j=0; k_argv[j]; j++) kfree(k_argv[j]); kfree(k_argv); }
    if (k_envp) { for (int j=0; k_envp[j]; j++) kfree(k_envp[j]); kfree(k_envp); }

    if (!proc) return -ENOEXEC;
    if (current_process) proc->parent_pid = current_process->pid;
    add_process(proc);
    return (int)proc->pid;
}

long sys_brk(void* addr) {
    if (!current_process) return -ESRCH;
    debugln("BRK pid=%d req=%p old=%p start=%p", current_process->pid, addr,
            (void*)current_process->brk, (void*)current_process->brk_start);
    if (!addr) return (long)current_process->brk;

    uintptr_t new_brk = (uintptr_t)addr;
    if (new_brk < current_process->brk_start) {
        debugln("BRK below start, returning old=%p", (void*)current_process->brk);
        return (long)current_process->brk;
    }

    if (new_brk > current_process->brk) {
        uintptr_t start = PAGE_ALIGN_UP(current_process->brk);
        uintptr_t end = PAGE_ALIGN_UP(new_brk);
        for (uintptr_t p = start; p < end; p += 4096) {
            void* phys = palloc_zero();
            if (!phys) {
                debugln("BRK alloc fail at %p", (void*)p);
                return (long)current_process->brk;
            }
            map_page(current_process->pml4, p, (uint64_t)phys,
                     PTE_PRESENT | PTE_WRITABLE | PTE_USER);
        }
        current_process->brk = new_brk;
    } else {
        current_process->brk = new_brk;
    }
    debugln("BRK -> %p", (void*)current_process->brk);
    return (long)current_process->brk;
}

#define ZNU_PROT_READ     0x1
#define ZNU_PROT_WRITE    0x2
#define ZNU_PROT_EXEC     0x4
#define ZNU_MAP_SHARED    0x01
#define ZNU_MAP_PRIVATE   0x02
#define ZNU_MAP_FIXED     0x10
#define ZNU_MAP_ANONYMOUS 0x20
#define ZNU_USER_LIMIT    0x0000800000000000ULL

static uintptr_t mmap_bump = 0x0000600000000000;

static uint64_t znu_prot_flags(int prot) {
    uint64_t f = PTE_PRESENT | PTE_USER;
    if (prot & ZNU_PROT_WRITE) f |= PTE_WRITABLE;
    if (!(prot & ZNU_PROT_EXEC) && nx_supported) f |= PTE_NX;
    return f;
}

void* sys_mmap(void* addr, size_t len, int prot, int flags, int fd, uint64_t offset) {
    if (!current_process || !len) return (void*)-EINVAL;
    int kind = flags & 0x0F;
    if (kind != ZNU_MAP_SHARED && kind != ZNU_MAP_PRIVATE) return (void*)-EINVAL;
    if ((offset & 0xFFF) || len >= ZNU_USER_LIMIT) return (void*)-EINVAL;

    if (addr && !(flags & ZNU_MAP_FIXED)) addr = NULL;
    uintptr_t start = addr ? PAGE_ALIGN_DOWN((uintptr_t)addr) : mmap_bump;
    uintptr_t end = PAGE_ALIGN_UP(start + len);
    if (end <= start || end >= ZNU_USER_LIMIT) return (void*)-ENOMEM;

    uint64_t flags_pte = znu_prot_flags(prot);
    if (!(flags & ZNU_MAP_ANONYMOUS)) {
        if (fd < 0 || fd >= MAX_FILES || !current_process->files[fd])
            return (void*)-EBADF;
        vfs_node_t* node = current_process->files[fd]->node;
        if (!node || !node->ops) return (void*)-ENODEV;
        if (node->ops->mmap) {
            vfs_mapping_t map = {0};
            if (node->ops->mmap(node, offset, end - start, &map) < 0)
                return (void*)-ENODEV;
            flags_pte |= map.pte_flags & ~(PTE_PRESENT | PTE_USER | PTE_WRITABLE);
            if (!(prot & ZNU_PROT_WRITE)) flags_pte &= ~PTE_WRITABLE;
            for (uintptr_t p = start; p < end; p += 4096) {
                uintptr_t phys = map.phys + (p - start);
                map_page(current_process->pml4, p, phys, flags_pte);
            }
        } else {
            if (!node->ops->read) return (void*)-ENODEV;
            for (uintptr_t p = start; p < end; p += 4096) {
                void* phys = palloc_zero();
                if (!phys) return (void*)-ENOMEM;
                uint64_t foff = offset + (p - start);
                if (foff < node->size) {
                    size_t chunk = node->size - foff;
                    if (chunk > 4096) chunk = 4096;
                    node->ops->read(node, (void*)((uintptr_t)phys + hhdm_offset),
                                    chunk, (size_t)foff);
                }
                map_page(current_process->pml4, p, (uint64_t)phys, flags_pte);
            }
        }
    } else {
        for (uintptr_t p = start; p < end; p += 4096) {
            void* phys = palloc_zero();
            if (!phys) return (void*)-ENOMEM;
            map_page(current_process->pml4, p, (uint64_t)phys, flags_pte);
        }
    }

    if (!addr) mmap_bump = end;
    return (void*)start;
}

#define ZNU_IPC_PRIVATE 0
#define ZNU_IPC_CREAT   01000
#define ZNU_IPC_EXCL    02000
#define ZNU_IPC_RMID    0
#define ZNU_IPC_SET     1
#define ZNU_IPC_STAT    2
#define ZNU_SHM_RDONLY  010000
#define ZNU_SHM_RND     02000
#define ZNU_SHM_MAX_SEGS  32
#define ZNU_SHM_MAX_PAGES 1024
#define ZNU_SHM_MAX_ATT   64

struct znu_shm_seg {
    int used;
    int deleted;
    int id;
    int key;
    size_t size;
    size_t pages;
    uintptr_t phys[ZNU_SHM_MAX_PAGES];
    int nattached;
};

struct znu_shm_att {
    int used;
    uint64_t pid;
    int shmid;
    uintptr_t addr;
    size_t len;
};

static struct znu_shm_seg shm_segs[ZNU_SHM_MAX_SEGS];
static struct znu_shm_att shm_atts[ZNU_SHM_MAX_ATT];
static int shm_next_id = 1;

static void shm_free_seg(struct znu_shm_seg* seg) {
    for (size_t i = 0; i < seg->pages; i++) {
        if (seg->phys[i]) pfree((void*)seg->phys[i]);
        seg->phys[i] = 0;
    }
    memset(seg, 0, sizeof(*seg));
}

static struct znu_shm_seg* shm_find_id(int shmid) {
    for (int i = 0; i < ZNU_SHM_MAX_SEGS; i++) {
        if (shm_segs[i].used && shm_segs[i].id == shmid) return &shm_segs[i];
    }
    return NULL;
}

static long sys_shmget(int key, size_t size, int shmflg) {
    if (size == 0) return -EINVAL;
    size_t aligned = PAGE_ALIGN_UP(size);
    size_t pages = aligned / 4096;
    if (pages == 0 || pages > ZNU_SHM_MAX_PAGES) return -ENOMEM;

    if (key != ZNU_IPC_PRIVATE) {
        for (int i = 0; i < ZNU_SHM_MAX_SEGS; i++) {
            struct znu_shm_seg* seg = &shm_segs[i];
            if (!seg->used || seg->deleted || seg->key != key) continue;
            if ((shmflg & ZNU_IPC_CREAT) && (shmflg & ZNU_IPC_EXCL)) return -EEXIST;
            if (size > seg->size) return -EINVAL;
            return seg->id;
        }
    }
    if (!(shmflg & ZNU_IPC_CREAT)) return -ENOENT;

    for (int i = 0; i < ZNU_SHM_MAX_SEGS; i++) {
        struct znu_shm_seg* seg = &shm_segs[i];
        if (seg->used) continue;
        memset(seg, 0, sizeof(*seg));
        seg->used = 1;
        seg->id = shm_next_id++;
        seg->key = key;
        seg->size = aligned;
        seg->pages = pages;
        return seg->id;
    }
    return -ENOSPC;
}

static long sys_shmat(int shmid, uintptr_t shmaddr, int shmflg) {
    if (!current_process) return -ESRCH;
    struct znu_shm_seg* seg = shm_find_id(shmid);
    if (!seg || seg->deleted) return -EINVAL;

    size_t len = seg->pages * 4096;
    uintptr_t start;
    if (shmaddr) {
        if (shmflg & ZNU_SHM_RND) start = PAGE_ALIGN_DOWN(shmaddr);
        else if (shmaddr & 0xFFF) return -EINVAL;
        else start = shmaddr;
    } else {
        start = mmap_bump;
        if (start + len >= ZNU_USER_LIMIT) return -ENOMEM;
        mmap_bump = PAGE_ALIGN_UP(start + len);
    }
    if (start + len <= start || start + len >= ZNU_USER_LIMIT) return -ENOMEM;

    for (size_t i = 0; i < seg->pages; i++) {
        if (!seg->phys[i]) {
            void* phys = palloc_zero();
            if (!phys) return -ENOMEM;
            seg->phys[i] = (uintptr_t)phys;
        }
    }
    uint64_t pte = PTE_PRESENT | PTE_USER;
    if (!(shmflg & ZNU_SHM_RDONLY)) pte |= PTE_WRITABLE;
    if (nx_supported) pte |= PTE_NX;
    for (size_t i = 0; i < seg->pages; i++)
        map_page(current_process->pml4, start + i * 4096, seg->phys[i], pte);

    struct znu_shm_att* att = NULL;
    for (int i = 0; i < ZNU_SHM_MAX_ATT; i++) {
        if (!shm_atts[i].used) { att = &shm_atts[i]; break; }
    }
    if (!att) return -ENOMEM;
    att->used = 1;
    att->pid = current_process->pid;
    att->shmid = shmid;
    att->addr = start;
    att->len = len;
    seg->nattached++;
    return (long)start;
}

static long sys_shmdt(uintptr_t shmaddr) {
    if (!current_process) return -ESRCH;
    struct znu_shm_att* att = NULL;
    for (int i = 0; i < ZNU_SHM_MAX_ATT; i++) {
        if (shm_atts[i].used && shm_atts[i].pid == current_process->pid &&
            shm_atts[i].addr == PAGE_ALIGN_DOWN(shmaddr)) {
            att = &shm_atts[i];
            break;
        }
    }
    if (!att) return -EINVAL;
    for (size_t off = 0; off < att->len; off += 4096)
        unmap_page(current_process->pml4, att->addr + off);
    struct znu_shm_seg* seg = shm_find_id(att->shmid);
    att->used = 0;
    if (seg) {
        if (seg->nattached > 0) seg->nattached--;
        if (seg->deleted && seg->nattached == 0) shm_free_seg(seg);
    }
    return 0;
}

static long sys_shmctl(int shmid, int cmd, void* ubuf) {
    struct znu_shm_seg* seg = shm_find_id(shmid);
    if (!seg) return -EINVAL;
    if (cmd == ZNU_IPC_RMID) {
        seg->deleted = 1;
        if (seg->nattached == 0) shm_free_seg(seg);
        return 0;
    }
    if (seg->deleted) return -EIDRM;
    if (cmd == ZNU_IPC_SET) return 0;
    if (cmd == ZNU_IPC_STAT) {
        if (!ubuf || !user_range_ok(ubuf, 112)) return -EFAULT;
        uint8_t buf[112];
        memset(buf, 0, sizeof(buf));
        uint32_t* p32 = (uint32_t*)buf;
        p32[0] = (uint32_t)seg->key;
        p32[5] = 0600;
        uint64_t* p64;
        p64 = (uint64_t*)(buf + 48); *p64 = seg->size;
        p64 = (uint64_t*)(buf + 80); p64[0] = 0; /* cpid/lpid */
        p64 = (uint64_t*)(buf + 88); *p64 = (uint64_t)seg->nattached;
        return takeout(ubuf, buf, sizeof(buf)) < 0 ? -EFAULT : 0;
    }
    return -EINVAL;
}

long sys_mprotect(void* addr, size_t len, int prot) {
    if (!len) return 0;
    if (!current_process || !addr) return -EINVAL;
    uintptr_t start = PAGE_ALIGN_DOWN((uintptr_t)addr);
    uintptr_t end = PAGE_ALIGN_UP((uintptr_t)addr + len);
    if (end <= start || end >= ZNU_USER_LIMIT) return -ENOMEM;
    uint64_t flags_pte = znu_prot_flags(prot);
    for (uintptr_t p = start; p < end; p += 4096) {
        uintptr_t phys = vmm_virt_to_phys(current_process->pml4, p);
        if (!phys) return -ENOMEM;
        map_page(current_process->pml4, p, phys & ~0xFFFULL, flags_pte);
    }
    return 0;
}

long sys_munmap(void* addr, size_t len) {
    if (!len) return 0;
    if (!current_process || !addr) return -EINVAL;
    uintptr_t start = PAGE_ALIGN_DOWN((uintptr_t)addr);
    uintptr_t end = PAGE_ALIGN_UP((uintptr_t)addr + len);
    if (end <= start || end >= ZNU_USER_LIMIT) return -EINVAL;
    for (uintptr_t p = start; p < end; p += 4096)
        unmap_page(current_process->pml4, p);
    return 0;
}

long sys_mremap(void* old_addr, size_t old_size, size_t new_size, int flags, void* new_addr) {
    if (!current_process || !old_addr || !old_size || !new_size) return -EINVAL;
    uintptr_t old_start = PAGE_ALIGN_DOWN((uintptr_t)old_addr);
    uintptr_t old_end = PAGE_ALIGN_UP((uintptr_t)old_addr + old_size);
    if (old_end <= old_start || old_end >= ZNU_USER_LIMIT) return -EINVAL;
    size_t new_len = PAGE_ALIGN_UP(new_size);
    if (!new_len) return -EINVAL;

    if (!(flags & 1)) { /* no MREMAP_MAYMOVE */
        if (new_len <= old_end - old_start) {
            for (uintptr_t p = old_start + new_len; p < old_end; p += 4096)
                unmap_page(current_process->pml4, p);
            return (long)old_start;
        }
        return -ENOMEM;
    }

    uintptr_t new_start;
    if (flags & 2) { /* MREMAP_FIXED */
        if (!new_addr) return -EINVAL;
        new_start = PAGE_ALIGN_DOWN((uintptr_t)new_addr);
    } else {
        new_start = mmap_bump;
    }
    uintptr_t new_end = new_start + new_len;
    if (new_end <= new_start || new_end >= ZNU_USER_LIMIT) return -ENOMEM;

    if (flags & 2) {
        for (uintptr_t p = new_start; p < new_end; p += 4096)
            unmap_page(current_process->pml4, p);
    }

    uint64_t flags_pte = PTE_PRESENT | PTE_USER | PTE_WRITABLE;
    if (nx_supported) flags_pte |= PTE_NX;
    for (uintptr_t p = new_start; p < new_end; p += 4096) {
        void* phys = palloc_zero();
        if (!phys) return -ENOMEM;
        map_page(current_process->pml4, p, (uint64_t)phys, flags_pte);
    }

    size_t copy_len = old_end - old_start;
    if (copy_len > new_len) copy_len = new_len;
    uint8_t tmp[4096];
    for (size_t off = 0; off < copy_len; off += 4096) {
        size_t chunk = copy_len - off;
        if (chunk > 4096) chunk = 4096;
        if (takein(tmp, (void*)(old_start + off), chunk) < 0) return -EFAULT;
        uintptr_t phys = vmm_virt_to_phys(current_process->pml4, new_start + off);
        if (!phys) return -ENOMEM;
        memcpy((void*)((phys & ~0xFFFULL) + hhdm_offset), tmp, chunk);
    }

    for (uintptr_t p = old_start; p < old_end; p += 4096)
        unmap_page(current_process->pml4, p);

    if (!(flags & 2) && new_end > mmap_bump) mmap_bump = new_end;
    return (long)new_start;
}

struct znu_statfs {
    uint64_t f_type;
    uint64_t f_bsize;
    uint64_t f_blocks;
    uint64_t f_bfree;
    uint64_t f_bavail;
    uint64_t f_files;
    uint64_t f_ffree;
    uint32_t f_fsid[2];
    uint64_t f_namelen;
    uint64_t f_frsize;
    uint64_t f_flags;
    uint64_t f_spare[4];
};

static long sys_statfs_common(void* ubuf) {
    if (!ubuf || !user_range_ok(ubuf, sizeof(struct znu_statfs))) return -EFAULT;
    struct znu_statfs st;
    memset(&st, 0, sizeof(st));
    st.f_type = 0xEF53;
    st.f_bsize = 4096;
    st.f_blocks = 65536;
    st.f_bfree = 32768;
    st.f_bavail = 32768;
    st.f_files = 65536;
    st.f_ffree = 32768;
    st.f_namelen = 255;
    st.f_frsize = 4096;
    return takeout(ubuf, &st, sizeof(st)) < 0 ? -EFAULT : 0;
}

long sys_rt_sigsuspend(const uint64_t* umask, size_t sigsetsize) {
    if (!current_process) return -ESRCH;
    if (sigsetsize != 8) return -EINVAL;
    uint64_t mask = 0;
    if (umask && takein(&mask, umask, 8) < 0) return -EFAULT;
    uint64_t old = current_process->blocked_signals;
    mask &= ~((1ULL << SIGKILL) | (1ULL << SIGSTOP));
    current_process->blocked_signals = mask;
    uint64_t actionable = current_process->pending_signals & ~mask;
    if (!actionable) {
        current_process->sleep_deadline = 0;
        /* Wait briefly; signal delivery wakes sleeping processes. */
        extern uint64_t get_timer_ticks(void);
        current_process->sleep_deadline = get_timer_ticks() + 10;
        current_process->state = TASK_SLEEPING;
        current_process->wait_reason = WAIT_SLEEP;
        current_process->wait_channel = (void*)&current_process->sleep_deadline;
        sleep(10);
        if (current_process->wait_channel == (void*)&current_process->sleep_deadline) {
            current_process->wait_reason = WAIT_SLEEP;
        }
    }
    current_process->blocked_signals = old;
    return -EINTR;
}

long sys_fork(registers_t* regs) {
    if (!current_process) return -1;


    extern process_t* clone_process(process_t* src, registers_t* regs, unsigned long clone_flags);
    process_t* child = clone_process(current_process, regs, 0);

    if (!child) {
        debugerr("[sys_fork] clone_process returned NULL!");
        return -1;
    }
    
    return (long)child->pid;
}

long sys_execve(const char* path, char** argv, char** envp, registers_t* regs) {
    if (!current_process) return -1;

    // Re-entered after the elfd RPC parked us? elfd replies with a staged
    {
        uint64_t word[4]; uint32_t rlen = 0;
        long rr = zipc_loader_result(word, NULL, 0, &rlen);
        if (rr == 1) {
            if ((int64_t)word[0] < 0) return (long)(int64_t)word[0];
            extern long proc_api_commit_handle(int handle, registers_t *regs);
            long cr = proc_api_commit_handle((int)word[1], regs);
            if (cr < 0) return cr;
            vmm_switch(current_process->pml4);
            regs->rip = current_process->entry;
            regs->rsp = current_process->stack_top;
            regs->rax = 0;
            return 0;
        }
        if (rr == -EAGAIN)
            return zipc_loader_call(regs, "elfd", 0, 0, 0, NULL, 0);  // re-park, rewind rip
        if (rr < 0) return rr;
    }

    char kpath[256];
    int pr = takein_str(kpath, path, sizeof(kpath));
    if (pr < 0) return pr;


    char abspath[4096];
    int rp = resolve_at_path(AT_FDCWD, path, abspath, sizeof(abspath));
    if (rp < 0) return rp;

    vfs_node_t* node = vfs_path_to_node(abspath);
    if (!node || node->type != VFS_FILE) {
        return -ENOENT;
    }

    uint8_t* image = kmalloc(node->size);
    if (!image) return -ENOMEM;

    int bytes_read = vfs_read(node, image, node->size, 0);
    if (bytes_read != (int)node->size) {
        kfree(image);
        return -EIO;
    }

    char** k_argv = takein_argv(argv);
    char** k_envp = takein_argv(envp);

    // Only jell-o images are loaded in-kernel. ELF is handled by the userspace elfd.
    extern int image_is_jo(const void *data, uint64_t size);
    extern int replace_process_with_jo(process_t *proc, const uint8_t *data, uint64_t size,
                                       char **argv, char **envp, registers_t *regs);
    if (!image_is_jo(image, node->size)) {
        uint8_t blob[ZIPC_MAX_DATA];
        uint32_t blen = loader_pack_args(blob, sizeof blob, kpath, k_argv, k_envp);
        long r = -E2BIG;
        if (blen) {
            p_info("sys", "PID %d ELF %s -> /bin/elfd", current_process->pid, kpath);
            r = zipc_loader_call(regs, "elfd", ELFD_EXEC,
                                 current_process->pid, 0, blob, blen);
        }
        kfree(image);
        if (k_argv) { for (int j=0; k_argv[j]; j++) kfree(k_argv[j]); kfree(k_argv); }
        if (k_envp) { for (int j=0; k_envp[j]; j++) kfree(k_envp[j]); kfree(k_envp); }
        return r;                               // ZIPC_BLOCK parks the caller
    }

    int result = replace_process_with_jo(current_process, image, node->size, k_argv, k_envp, regs);

    kfree(image);
    if (k_argv) { for (int j=0; k_argv[j]; j++) kfree(k_argv[j]); kfree(k_argv); }
    if (k_envp) { for (int j=0; k_envp[j]; j++) kfree(k_envp[j]); kfree(k_envp); }
    if (result < 0) return result;

    vmm_switch(current_process->pml4);

    regs->rip = current_process->entry;
    regs->rsp = current_process->stack_top;
    regs->rax = 0;  // execve returns 0 on success (x86_64 ABI)

    return 0;
}   

static size_t ioctl_buf_size(unsigned long request) {
    unsigned int cmd = (unsigned int)request;
    switch (cmd) {
    case 0x4600: case 0x4601: return 160; // sizeof(struct fb_var_screeninfo)
    case 0x4602: return 80;   // sizeof(struct fb_fix_screeninfo)
    case 0x4611: return 4; // sizeof(int)
    case 0x5401: case 0x5402: case 0x5403: case 0x5404: return 60; // termios (Linux ABI)
    case 0x5413: case 0x5414: return 8; // winsize
    case 0x541B: return 4; // FIONREAD
    case 0x5429: return 4; // TIOCGSID
    default: break;
    }
    unsigned dir = (unsigned)(cmd >> 30);
    unsigned size = (unsigned)((cmd >> 16) & 0x3FFF);
    if ((dir == 2 || dir == 3) && size > 0)
        return size;
    return 0;
}

long sys_ioctl(int fd, unsigned long request, void* argp) {
    unsigned int cmd = (unsigned int)request;
    if (!current_process || fd < 0 || fd >= MAX_FILES) return -EBADF;
    vfs_file_t* file = current_process->files[fd];
    if (!file || !file->node || !file->node->ops || !file->node->ops->ioctl)
        return -ENOTTY;

    bool by_value = (cmd == 0x4611 || cmd == EVIOCGRAB || cmd == 0x540E || cmd == 0x5422);
    size_t sz = ioctl_buf_size(cmd);
    uint8_t kbuf[256] = {0};
    if (sz > sizeof(kbuf)) return -EINVAL;
    if (by_value) {
        int value = (int)(uintptr_t)argp;
        memcpy(kbuf, &value, sizeof(value));
    } else {
        if (sz && !argp) return -EFAULT;
        if (sz && takein(kbuf, argp, sz) < 0)
            return -EFAULT;
    }

    int r = vfs_ioctl(file->node, cmd, kbuf);
    if (r >= 0 && !by_value && sz) {
        if (takeout(argp, kbuf, sz) < 0) return -EFAULT;
    }
    return r;
}

uint64_t sys_mount(uint64_t source_ptr, uint64_t target_ptr, uint64_t fstype_ptr) {
    char source[256], target[256], fstype[64];
    if (takein_str(source, (const char*)source_ptr, sizeof(source)) < 0 ||
        takein_str(target, (const char*)target_ptr, sizeof(target)) < 0 ||
        takein_str(fstype, (const char*)fstype_ptr, sizeof(fstype)) < 0)
        return -EFAULT;

    return vfs_mount(source, fstype, target) ? 0 : -EINVAL;
}

long sys_getrandom(void* buf, size_t buflen, unsigned int flags) {
    if (!buf || buflen == 0) return -EINVAL;
    if (!user_range_ok(buf, buflen)) return -EFAULT;
    if (buflen > UIO_BUFSZ) return -EINVAL;

    uint8_t kbuf[UIO_BUFSZ];
    secure_random_bytes(&k_drbg, kbuf, buflen);
    return takeout(buf, kbuf, buflen) < 0 ? -EFAULT : (long)buflen;
}

typedef struct {
    uint64_t handler;
    uint64_t flags;
    uint64_t restorer;
    uint64_t mask;
} k_sigaction_t;

long sys_rt_sigaction(int signum, const k_sigaction_t *act, k_sigaction_t *oldact, size_t sigsetsize) {
    if (!current_process) return -ESRCH;
    if (signum < 1 || signum >= NSIG || sigsetsize != 8) return -EINVAL;
    if ((signum == SIGKILL || signum == SIGSTOP) && act) return -EINVAL;

    if (oldact) {
        k_sigaction_t o = {
            .handler = current_process->signal_handlers[signum],
            .flags = current_process->signal_flags[signum],
            .restorer = current_process->signal_restorer[signum],
            .mask = current_process->blocked_signals & (1ULL << signum),
        };
        if (takeout(oldact, &o, sizeof(o)) < 0) return -EFAULT;
    }

    if (act) {
        k_sigaction_t a;
        if (takein(&a, act, sizeof(a)) < 0) return -EFAULT;
        if (a.handler != 0 && a.handler != 1 && !user_range_ok((void*)a.handler, 1)) return -EFAULT;
        current_process->signal_handlers[signum] = a.handler;
        current_process->signal_flags[signum] = a.flags;
        current_process->signal_restorer[signum] = a.restorer;
    }
    return 0;
}

long sys_rt_sigprocmask(int how, const uint64_t *set, uint64_t *oldset, size_t sigsetsize) {
    if (!current_process) return -ESRCH;
    if (sigsetsize != 8) return -EINVAL;
    if (oldset && takeout(oldset, &current_process->blocked_signals, 8) < 0) return -EFAULT;
    if (set) {
        uint64_t n;
        if (takein(&n, set, 8) < 0) return -EFAULT;
        n &= ~((1ULL << SIGKILL) | (1ULL << SIGSTOP));
        if (how == SIG_BLOCK) current_process->blocked_signals |= n;
        else if (how == SIG_UNBLOCK) current_process->blocked_signals &= ~n;
        else if (how == SIG_SETMASK) current_process->blocked_signals = n;
        else return -EINVAL;
    }
    return 0;
}

long sys_rt_sigpending(uint64_t *set, size_t sigsetsize) {
    if (!current_process) return -ESRCH;
    if (sigsetsize != 8 || !set) return -EFAULT;
    return takeout(set, &current_process->pending_signals, 8) < 0 ? -EFAULT : 0;
}

long sys_sigaltstack(const void *ss, void *old_ss) {
    if (!current_process) return -ESRCH;
    if (old_ss) {
        uint64_t buf[3] = {
            current_process->sigaltstack_sp,
            current_process->sigaltstack_size,
            (uint64_t)current_process->sigaltstack_flags,
        };
        if (takeout(old_ss, buf, sizeof(buf)) < 0) return -EFAULT;
    }
    if (ss) {
        uint64_t buf[3];
        if (takein(buf, ss, sizeof(buf)) < 0) return -EFAULT;
        if (buf[1] < 2048 || !user_range_ok((void*)buf[0], buf[1])) return -EINVAL;
        current_process->sigaltstack_sp = buf[0];
        current_process->sigaltstack_size = buf[1];
        current_process->sigaltstack_flags = (int)buf[2];
    }
    return 0;
}

long sys_kill(int pid, int sig) {
    if (!current_process) return -ESRCH;
    if (sig < 0 || sig >= NSIG) return -EINVAL;

    int sent = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t *p = processes[i];
        if (!p || p->is_kthread || p->state == TASK_ZOMBIE || p == idle_process) continue;
        bool match = false;
        if (pid > 0) match = (p->pid == (uint64_t)pid);
        else if (pid == 0) match = (p->parent_pid == current_process->parent_pid);
        else if (pid == -1) match = (p != init_process && p != current_process);
        if (match) {
            if (sig) kernel_signal_raise(p, sig);
            sent++;
        }
    }
    if (pid > 0 || pid == -1) {
        if (!sent) return -ESRCH;
    } else if (!sent) {
        return -ESRCH;
    }
    return 0;
}

long sys_sigreturn(registers_t* regs) {
    if (!current_process || !current_process->inside_signal_handler) {
        return -EINVAL;
    }

    memcpy(regs, &current_process->saved_user_context, sizeof(registers_t));

    current_process->inside_signal_handler = false;

    return regs->rax;
}

long sys_arch_prctl(int code, unsigned long addr) {
    
    if (code == ARCH_SET_FS) {
        uint8_t probe;
        if (takein(&probe, (const void*)addr, 1) < 0) return -EFAULT;

        uint32_t low = (uint32_t)addr;
        uint32_t high = (uint32_t)(addr >> 32);
        wrmsr(MSR_FS_BASE, low, high);
        if (current_process) current_process->tls_base = (uintptr_t)addr;

        return 0;
    }
    
    debugerr("[sys_arch_prctl] Invalid code parameter: 0x%x", code);
    return -22; 
}

struct zfilt_result {
    int status_code;
    size_t processed_bytes;
};

#define ZFILT_MAX_BYTECODE_SIZE (1024 * 1024) // 1 mb

long sys_zfilt(const void* code_ptr, size_t len, struct zfilt_result* res_ptr) {
    if (!code_ptr || len == 0 || len > ZFILT_MAX_BYTECODE_SIZE)
        return -EINVAL;
    if (res_ptr && !user_range_ok(res_ptr, sizeof(struct zfilt_result)))
        return -EFAULT;

    uint8_t* kbuf = (uint8_t*)kmalloc(len);
    if (!kbuf) return -ENOMEM;
    if (takein(kbuf, code_ptr, len) < 0) { kfree(kbuf); return -EFAULT; }

    int ret = 0;
    if (res_ptr) {
        struct zfilt_result kres = { .status_code = ret, .processed_bytes = (ret == 0) ? len : 0 };
        if (takeout(res_ptr, &kres, sizeof(kres)) < 0) ret = -EFAULT;
    }
    kfree(kbuf);
    return (long)ret;
}

static long k_select(int nfds, void *readfds, void *writefds, void *exceptfds, struct timeval *timeout) {

            if (!current_process) { return -ESRCH;  }
            if (nfds < 0 || nfds > MAX_FILES) { return -EINVAL;  }

            /* Restart after being woken from sleep */
            if (current_process->wait_reason == WAIT_SLEEP &&
                current_process->wait_channel == (void *)&current_process->sleep_deadline) {
                current_process->wait_reason = WAIT_NONE;
                current_process->wait_channel = NULL;
                current_process->sleep_deadline = 0;
            }

            extern uint64_t get_timer_ticks(void);

            /* fd_set on x86_64: unsigned long fds_bits[16] = 128 bytes */
            uint8_t kread[128] = {0}, kwrite[128] = {0}, kexcept[128] = {0};
            struct timeval ktv = {0, 0};
            int have_timeout = 0;
            uint64_t deadline = 0;

            if (readfds && takein(kread, readfds, 128) < 0) { return -EFAULT;  }
            if (writefds && takein(kwrite, writefds, 128) < 0) { return -EFAULT;  }
            if (exceptfds && takein(kexcept, exceptfds, 128) < 0) { return -EFAULT;  }
            if (timeout) {
                ktv = *timeout;
                if (ktv.tv_sec < 0 || ktv.tv_usec < 0 || ktv.tv_usec >= 1000000) return -EINVAL;
                have_timeout = 1;
                deadline = get_timer_ticks() + (uint64_t)ktv.tv_sec * 1000ULL + (uint64_t)ktv.tv_usec / 1000ULL;
            }

            int ready = 0;
            uint8_t rout[128] = {0}, wout[128] = {0}, eout[128] = {0};

            for (int elapsed = 0; ; elapsed++) {
                ready = 0;
                memset(rout, 0, sizeof(rout));
                memset(wout, 0, sizeof(wout));
                memset(eout, 0, sizeof(eout));

                for (int fd = 0; fd < nfds; fd++) {
                    if (fd >= MAX_FILES || !current_process->files[fd]) continue;
                    vfs_file_t *f = current_process->files[fd];
                    short rev = poll_revents(f);

                    uint64_t *rbits = (uint64_t *)kread;
                    uint64_t *wbits = (uint64_t *)kwrite;
                    uint64_t *ebits = (uint64_t *)kexcept;
                    int word = fd / 64;
                    uint64_t bit = 1ULL << (fd % 64);

                    if (readfds && (rbits[word] & bit) && (rev & POLLIN)) {
                        uint64_t *routb = (uint64_t *)rout;
                        routb[word] |= bit;
                        ready++;
                    }
                    if (writefds && (wbits[word] & bit) && (rev & POLLOUT)) {
                        uint64_t *woutb = (uint64_t *)wout;
                        woutb[word] |= bit;
                        ready++;
                    }
                    if (exceptfds && (ebits[word] & bit) && (rev & (POLLERR | POLLHUP))) {
                        uint64_t *eoutb = (uint64_t *)eout;
                        eoutb[word] |= bit;
                        ready++;
                    }
                }

                if (ready) break;
                if (have_timeout && get_timer_ticks() >= deadline) break;
                if (timeout && ktv.tv_sec == 0 && ktv.tv_usec == 0) break;

                sleep(1);
            }

            if (readfds && takeout(readfds, rout, 128) < 0) { return -EFAULT;  }
            if (writefds && takeout(writefds, wout, 128) < 0) { return -EFAULT;  }
            if (exceptfds && takeout(exceptfds, eout, 128) < 0) { return -EFAULT;  }

            return (long)ready;
        }

static long k_sendfile(int out_fd, int in_fd, off_t* offset, size_t count) {
    if (!current_process || out_fd < 0 || out_fd >= MAX_FILES || in_fd < 0 || in_fd >= MAX_FILES)
        return -EBADF;
    vfs_file_t* out_file = current_process->files[out_fd];
    vfs_file_t* in_file = current_process->files[in_fd];
    if (!out_file || !in_file) return -EBADF;
    if (out_file->pipe || in_file->pipe) return -EINVAL;
    if (!(out_file->flags & (O_WRONLY | O_RDWR))) return -EBADF;
    if (!(in_file->flags & (O_RDONLY | O_RDWR))) return -EBADF;
    if (!out_file->node || !out_file->node->ops || !out_file->node->ops->write) return -EBADF;
    if (!in_file->node || !in_file->node->ops || !in_file->node->ops->read) return -EBADF;

    off_t local_offset = 0;
    if (offset) {
        if (user_range_ok(offset, sizeof(off_t)) && takein(&local_offset, offset, sizeof(off_t)) < 0)
            return -EFAULT;
    } else {
        local_offset = (off_t)in_file->pos;
    }

    uint8_t kbuf[UIO_BUFSZ];
    size_t total = 0;
    while (total < count) {
        size_t chunk = count - total;
        if (chunk > sizeof(kbuf)) chunk = sizeof(kbuf);
        long n = in_file->node->ops->read(in_file->node, kbuf, chunk, (size_t)local_offset);
        if (n <= 0) break;
        long w = out_file->node->ops->write(out_file->node, kbuf, (size_t)n, out_file->pos);
        if (w <= 0) break;
        total += (size_t)w;
        local_offset += w;
        out_file->pos += (size_t)w;
        if (w < n) break;
    }
    if (offset) takeout(offset, &local_offset, sizeof(off_t));
    else in_file->pos = (size_t)local_offset;
    return total ? (long)total : 0;
}

#define FUTEX_PRIVATE_FLAG 128
#define FUTEX_CLOCK_REALTIME 256
#define FUTEX_CMD_MASK ~(FUTEX_PRIVATE_FLAG | FUTEX_CLOCK_REALTIME)

struct futex_waiter {
    int used;
    uintptr_t uaddr;
    uint64_t pid;
};

static struct futex_waiter futex_waiters[256];

void futex_cleanup_process(uint64_t pid) {
    for (int i = 0; i < 256; i++) {
        if (futex_waiters[i].used && futex_waiters[i].pid == pid)
            futex_waiters[i].used = 0;
    }
}

uint64_t syscall_handler(registers_t* regs) {
    // debugln("kstack_top=0x%lx RSP=0x%lx depth=%lu",
     //   current_process->kstack_top, (uint64_t)__builtin_frame_address(0),
       // current_process->kstack_top - (uint64_t)__builtin_frame_address(0));   
    int64_t num = (int64_t)regs->rax;

    if (current_process && num != 202)
        current_process->syscall_nr = num;

    if (current_process && current_process->syscall_trace &&
        current_process->ptrace_parent != 0) {

        current_process->in_syscall_entry = true;
        current_process->syscall_nr = num;

        current_process->state = TASK_STOPPED;
        current_process->wait_reason = WAIT_PTRACE;
        current_process->wait_channel = NULL;

        kernel_signal_raise(current_process, SIGTRAP);

        regs->rip -= 2;  // restart sys instruction on resume
        return 1;
    }

    uint64_t arg1 = regs->rdi;
    uint64_t arg2 = regs->rsi;
    uint64_t arg3 = regs->rdx;
    uint64_t arg4 = regs->r10;
    uint64_t arg5 = regs->r8;
    uint64_t arg6 = regs->r9;

    //debugln("syscall: %d (arg1: %p)", num, (void*)regs->rdi);

    switch (num) {
        case 0: {
            long r = sys_read((int)arg1, (void*)arg2, (size_t)arg3);
            if (r == -EAGAIN && current_process &&
                (int)arg1 >= 0 && (int)arg1 < MAX_FILES &&
                current_process->files[(int)arg1] &&
                !(current_process->files[(int)arg1]->flags & O_NONBLOCK)) {
                current_process->wait_reason = WAIT_IPC;
                current_process->wait_channel = current_process->files[(int)arg1]->node;
                current_process->state = TASK_WAITING;
                regs->rip -= 2;
                return 1;
            }
            regs->rax = (uint64_t)r;
            return (uint64_t)regs;
        }
        case 1: // write
            regs->rax = (uint64_t)sys_write((int)arg1, (const void*)arg2, (size_t)arg3);
            return (uint64_t)regs;
        case 2: // open
            regs->rax = (uint64_t)k_open(AT_FDCWD, (const char*)arg1, (int)arg2, (uint32_t)arg3);
            return (uint64_t)regs;
        case 3: // close
            regs->rax = (uint64_t)sys_close((int)arg1);
            return (uint64_t)regs;
        case 8: // lseek
            regs->rax = (uint64_t)sys_lseek((int)arg1, (int64_t)arg2, (int)arg3);
            return (uint64_t)regs;
        case 17: // pread64
            regs->rax = (uint64_t)sys_pread((int)arg1, (void*)arg2, (size_t)arg3, arg4);
            return (uint64_t)regs;
        case 18: // pwrite64
            regs->rax = (uint64_t)sys_pwrite((int)arg1, (const void*)arg2, (size_t)arg3, arg4);
            return (uint64_t)regs;
        case 257: // openat
            regs->rax = (uint64_t)sys_openat((int)arg1, (const char*)arg2, (int)arg3, (uint32_t)arg4);
            return (uint64_t)regs;
        case 262: { // newfstatat
            if (!arg3 || !user_range_ok((void*)arg3, sizeof(struct stat))) {
                regs->rax = (uint64_t)-EFAULT;
                return (uint64_t)regs;
            }
            char abspath[4096];
            int r = resolve_at_path((int)arg1, (const char*)arg2, abspath, sizeof(abspath));
            if (r < 0) { regs->rax = (uint64_t)r; return (uint64_t)regs; }
            if (abspath[0] == '\0' && (arg4 & AT_EMPTY_PATH)) {
                regs->rax = (uint64_t)sys_fstat((int)arg1, (struct stat*)arg3);
            } else {
                vfs_node_t* node = (arg4 & AT_SYMLINK_NOFOLLOW)
                    ? vfs_path_to_node_nofollow(abspath) : vfs_path_to_node(abspath);
                if (!node) regs->rax = (uint64_t)-ENOENT;
                else {
                    struct stat kstat;
                    fill_stat(node, &kstat);
                    regs->rax = (uint64_t)takeout((void*)arg3, &kstat, sizeof(kstat));
                }
            }
            return (uint64_t)regs;
        }
        case 19: { // readv
            int fd = (int)arg1;
            const struct iovec* iov = (const struct iovec*)arg2;
            int iovcnt = (int)arg3;
            long total = 0;
            if (iovcnt <= 0 || iovcnt > 1024 || !user_range_ok(iov, sizeof(struct iovec) * iovcnt)) {
                regs->rax = (uint64_t)-EINVAL;
                return (uint64_t)regs;
            }
            for (int i = 0; i < iovcnt; i++) {
                struct iovec kiov;
                if (takein(&kiov, &iov[i], sizeof(kiov)) < 0) {
                    regs->rax = total ? (uint64_t)total : (uint64_t)-EFAULT;
                    return (uint64_t)regs;
                }
                if (kiov.iov_len == 0) continue;
                long ret = sys_read(fd, (void*)kiov.iov_base, kiov.iov_len);
                if (ret < 0) {
                    regs->rax = total ? (uint64_t)total : (uint64_t)ret;
                    return (uint64_t)regs;
                }
                total += ret;
                if ((size_t)ret < kiov.iov_len) break;
            }
            regs->rax = (uint64_t)total;
            return (uint64_t)regs;
        }
        case 4: // stat
            regs->rax = (uint64_t)sys_stat((const char*)arg1, (struct stat*)arg2);
            return (uint64_t)regs;
        case 5: // fstat
            regs->rax = (uint64_t)sys_fstat((int)arg1, (struct stat*)arg2);
            return (uint64_t)regs;
        case 6: // lstat
            regs->rax = (uint64_t)sys_lstat((const char*)arg1, (struct stat*)arg2);
            return (uint64_t)regs;
        case 9: // mmap
            regs->rax = (uint64_t)sys_mmap((void*)arg1, (size_t)arg2, (int)arg3, (int)arg4, (int)arg5, arg6);
            return (uint64_t)regs;
        case 12: // brk
            regs->rax = (uint64_t)sys_brk((void*)arg1);
            return (uint64_t)regs;
        case 15: // sys_sigreturn
            regs->rax = (uint64_t)sys_sigreturn(regs);
            return (uint64_t)regs;
        case 16: // ioctl
            regs->rax = (uint64_t)sys_ioctl((int)arg1, (unsigned long)arg2 & 0xffffffffUL, (void*)arg3);
            return (uint64_t)regs;
	case 158: // arch_prctl
            regs->rax = (uint64_t)sys_arch_prctl((int)arg1, (unsigned long)arg2);
            return (uint64_t)regs;
	case 205:
            regs->rax = (uint64_t)sys_arch_prctl(ARCH_SET_FS, arg1);
            return (uint64_t)regs;
	case 218: // sys_set_tid_address
            regs->rax = current_process ? (uint64_t)current_process->pid : 0;
	    return (uint64_t)regs;
	case 20: {
            int fd = (int)arg1;
            const struct iovec* iov = (const struct iovec*)arg2;
            int iovcnt = (int)arg3;

            long total_written = 0;
            if (iovcnt <= 0 || iovcnt > 1024 || !user_range_ok(iov, sizeof(struct iovec) * iovcnt)) {
                regs->rax = (uint64_t)-EINVAL;
                return (uint64_t)regs;
            }
            for (int i = 0; i < iovcnt; i++) {
                struct iovec kiov;
                if (takein(&kiov, &iov[i], sizeof(kiov)) < 0) {
                    regs->rax = total_written ? (uint64_t)total_written : (uint64_t)-EFAULT;
                    return (uint64_t)regs;
                }
                if (kiov.iov_len == 0) continue;
                long ret = sys_write(fd, (void*)kiov.iov_base, kiov.iov_len);
                if (ret < 0) {
                    regs->rax = total_written ? (uint64_t)total_written : (uint64_t)ret;
                    return (uint64_t)regs;
                }
                total_written += ret;
                if ((size_t)ret < kiov.iov_len) break;
            }
            regs->rax = (uint64_t)total_written;
            return (uint64_t)regs;
	}
        case 56: { // clone(flags, stack, parent_tid, child_tid, tls)
            unsigned long flags = (unsigned long)arg1;
            void* child_stack = (void*)arg2;
            int* parent_tid = (int*)arg3;
            int* child_tid = (int*)arg4;
            unsigned long tls = (unsigned long)arg5;

            extern process_t* clone_process(process_t* src, registers_t* regs, unsigned long clone_flags);
            process_t* child = clone_process(current_process, regs, flags);
            if (!child) {
                regs->rax = (uint64_t)-EAGAIN;
                return (uint64_t)regs;
            }

            /* If the caller provided a stack, the child starts on it */
            if (child_stack)
                child->context.rsp = (uintptr_t)child_stack;

            /* Store TLS base for the child */
            child->tls_base = tls;

            /* CLONE_PARENT_SETTID: write child's pid into parent's address space */
            if (parent_tid) {
                if (takeout(parent_tid, &child->pid, sizeof(int)) < 0) {
                    /* non-fatal; continue anyway */
                }
            }

            /* CLONE_CHILD_SETTID with CLONE_VM: shared address space, write now */
            if (child_tid && (flags & 0x00000100)) { /* CLONE_VM */
                if (takeout(child_tid, &child->pid, sizeof(int)) < 0) {
                    /* non-fatal */
                }
            }

            /* Parent gets child's pid; child gets 0 (set by clone_process) */
            regs->rax = (uint64_t)child->pid;
            child->context.rax = 0;
            return (uint64_t)regs;
        }
        case 57: // fork
        case 58: // vfork
            regs->rax = (uint64_t)sys_fork(regs);
            return (uint64_t)regs;
        case 59: { // execve
            long r = sys_execve((const char*)arg1, (char**)arg2, (char**)arg3, regs);
            if (r == ZIPC_BLOCK) return 1;      // parked; syscall restarts on reply
            regs->rax = (uint64_t)r;
            return (uint64_t)regs;
        }
        case ZNU_SYS_spawn: { // spawn (znu)
            long r = sys_spawn((const char*)arg1, (char**)arg2, (char**)arg3, regs);
            if (r == ZIPC_BLOCK) return 1;      // parked; syscall restarts on reply
            regs->rax = (uint64_t)r;
            return (uint64_t)regs;
        }
        case 21: // access
            regs->rax = (uint64_t)k_faccessat(AT_FDCWD, (const char*)arg1, (int)arg2, 0);
            return (uint64_t)regs;
        case 76: { // truncate
            char abspath[4096];
            int r = resolve_at_path(AT_FDCWD, (const char*)arg1, abspath, sizeof(abspath));
            if (r < 0) { regs->rax = (uint64_t)r; return (uint64_t)regs; }
            vfs_node_t* node = vfs_path_to_node(abspath);
            if (!node) { regs->rax = (uint64_t)-ENOENT; return (uint64_t)regs; }
            if (node->type != VFS_FILE) { regs->rax = (uint64_t)-EINVAL; return (uint64_t)regs; }
            if (arg2 > node->size) {
                void* nb = krealloc((void*)node->data, arg2);
                if (!nb) { regs->rax = (uint64_t)-ENOMEM; return (uint64_t)regs; }
                memset((uint8_t*)nb + node->size, 0, arg2 - node->size);
                node->data = (uintptr_t)nb;
            }
            node->size = arg2;
            regs->rax = 0;
            return (uint64_t)regs;
        }
        case 77: // ftruncate
            regs->rax = (uint64_t)k_ftruncate((int)arg1, arg2);
            return (uint64_t)regs;
        case 83: // mkdir
            regs->rax = (uint64_t)k_mkdirat(AT_FDCWD, (const char*)arg1, (uint32_t)arg2);
            return (uint64_t)regs;
        case 84: // rmdir
            regs->rax = (uint64_t)k_unlinkat(AT_FDCWD, (const char*)arg1, AT_REMOVEDIR);
            return (uint64_t)regs;
        case 85: // creat
            regs->rax = (uint64_t)k_open(AT_FDCWD, (const char*)arg1, O_CREAT | O_TRUNC | O_WRONLY, (uint32_t)arg2);
            return (uint64_t)regs;
        case 87: // unlink
            regs->rax = (uint64_t)k_unlinkat(AT_FDCWD, (const char*)arg1, 0);
            return (uint64_t)regs;
        case 88: // symlink
            regs->rax = (uint64_t)k_symlinkat((const char*)arg1, AT_FDCWD, (const char*)arg2);
            return (uint64_t)regs;
        case 89: // readlink
            regs->rax = (uint64_t)k_readlinkat(AT_FDCWD, (const char*)arg1, (char*)arg2, (size_t)arg3);
            return (uint64_t)regs;
        case 82: // rename
            regs->rax = (uint64_t)k_renameat(AT_FDCWD, (const char*)arg1, AT_FDCWD, (const char*)arg2);
            return (uint64_t)regs;
        case 90: // chmod
            regs->rax = (uint64_t)k_fchmodat(AT_FDCWD, (const char*)arg1, (uint32_t)arg2, 0);
            return (uint64_t)regs;
        case 91: { // fchmod
            if (!current_process || (int)arg1 < 0 || (int)arg1 >= MAX_FILES ||
                !current_process->files[(int)arg1] || !current_process->files[(int)arg1]->node) {
                regs->rax = (uint64_t)-EBADF;
            } else {
                current_process->files[(int)arg1]->node->mode = (int)(arg2 & 07777);
                regs->rax = 0;
            }
            return (uint64_t)regs;
        }
        case 92: case 93: case 94: // chown, fchown, lchown
            regs->rax = 0;
            return (uint64_t)regs;
        case 95: { // umask
            uint32_t old = current_process ? current_process->umask : 022;
            if (current_process) current_process->umask = (uint32_t)arg1 & 0777;
            regs->rax = old;
            return (uint64_t)regs;
        }
        case 133: case 259: // mknod, mknodat
            regs->rax = (uint64_t)-EPERM;
            return (uint64_t)regs;
        case 166: { // umask
            uint32_t old = current_process ? current_process->umask : 022;
            if (current_process) current_process->umask = (uint32_t)arg1 & 0777;
            regs->rax = old;
            return (uint64_t)regs;
        }
        case 258: // mkdirat
            regs->rax = (uint64_t)k_mkdirat((int)arg1, (const char*)arg2, (uint32_t)arg3);
            return (uint64_t)regs;
        case 260: // fchownat
            regs->rax = 0;
            return (uint64_t)regs;
        case 261: case 280: // futimesat, utimensat
            regs->rax = 0;
            return (uint64_t)regs;
        case 263: // unlinkat
            regs->rax = (uint64_t)k_unlinkat((int)arg1, (const char*)arg2, (int)arg3);
            return (uint64_t)regs;
        case 264: case 276: // renameat, renameat2
            regs->rax = (uint64_t)k_renameat((int)arg1, (const char*)arg2, (int)arg3, (const char*)arg4);
            return (uint64_t)regs;
        case 86: // link
            regs->rax = (uint64_t)k_linkat(AT_FDCWD, (const char*)arg1, AT_FDCWD, (const char*)arg2, 0);
            return (uint64_t)regs;
        case 265: // linkat
            regs->rax = (uint64_t)k_linkat((int)arg1, (const char*)arg2, (int)arg3, (const char*)arg4, (int)arg5);
            return (uint64_t)regs;
        case 266: // symlinkat
            regs->rax = (uint64_t)k_symlinkat((const char*)arg1, (int)arg2, (const char*)arg3);
            return (uint64_t)regs;
        case 267: // readlinkat
            regs->rax = (uint64_t)k_readlinkat((int)arg1, (const char*)arg2, (char*)arg3, (size_t)arg4);
            return (uint64_t)regs;
        case 268: // fchmodat
            regs->rax = (uint64_t)k_fchmodat((int)arg1, (const char*)arg2, (uint32_t)arg3, (int)arg4);
            return (uint64_t)regs;
        case 269: // faccessat
            regs->rax = (uint64_t)k_faccessat((int)arg1, (const char*)arg2, (int)arg3, (int)arg4);
            return (uint64_t)regs;
        case 217: // getdents64
            regs->rax = (uint64_t)sys_getdents((int)arg1, (void*)arg2, (size_t)arg3);
            return (uint64_t)regs;
        case 99: // sysinfo
            regs->rax = (uint64_t)sys_sysinfo((struct sysinfo*)arg1);
            return (uint64_t)regs;
        case 165: // mount
            regs->rax = (uint64_t)sys_mount(arg1, arg2, arg3);
            return (uint64_t)regs;
        case 318: // getrandom
            regs->rax = (uint64_t)sys_getrandom((void*)arg1, (size_t)arg2, (unsigned int)arg3);
            return (uint64_t)regs;
        case 7: // poll
            regs->rax = (uint64_t)k_poll((struct pollfd*)arg1, (unsigned long)arg2, (int)arg3);
            return (uint64_t)regs;
        case 23: { // select(nfds, readfds, writefds, exceptfds, timeout)
            struct timeval ktv;
            struct timeval *ptv = NULL;
            if (arg5) {
                if (takein(&ktv, (void*)arg5, sizeof(ktv)) < 0) { regs->rax = (uint64_t)-EFAULT; return (uint64_t)regs; }
                ptv = &ktv;
            }
            regs->rax = (uint64_t)k_select((int)arg1, (void*)arg2, (void*)arg3, (void*)arg4, ptv);
            return (uint64_t)regs;
        }
        case 270: { // pselect6(nfds, readfds, writefds, exceptfds, timeout, sigmask)
            struct timeval ktv;
            struct timeval *ptv = NULL;
            if (arg5) {
                int64_t kts[2];
                if (takein(kts, (void*)arg5, sizeof(kts)) < 0) { regs->rax = (uint64_t)-EFAULT; return (uint64_t)regs; }
                ktv.tv_sec = kts[0];
                ktv.tv_usec = kts[1] / 1000;
                ptv = &ktv;
            }
            regs->rax = (uint64_t)k_select((int)arg1, (void*)arg2, (void*)arg3, (void*)arg4, ptv);
            return (uint64_t)regs;
        }
        case 271: // ppoll
            regs->rax = (uint64_t)k_poll((struct pollfd*)arg1, (unsigned long)arg2,
                                         arg3 ? (int)((const int64_t*)arg3)[0] * 1000 + ((const int64_t*)arg3)[1] / 1000000 : -1);
            return (uint64_t)regs;
        case 291: { // epoll_create1
            int flags = (int)arg1;
            (void)flags;
            if (!current_process) { regs->rax = (uint64_t)-ESRCH; return (uint64_t)regs; }

            struct epoll_ctx* ctx = kzalloc(sizeof(*ctx));
            if (!ctx) { regs->rax = (uint64_t)-ENOMEM; return (uint64_t)regs; }
            ctx->owner_pid = current_process->pid;

            int fd = -1;
            for (int i = 0; i < MAX_FILES; i++) {
                if (!current_process->files[i] && !epoll_ctxs[i]) { fd = i; break; }
            }
            if (fd < 0) { kfree(ctx); regs->rax = (uint64_t)-EMFILE; return (uint64_t)regs; }

            vfs_file_t* file = kzalloc(sizeof(*file));
            if (!file) { kfree(ctx); regs->rax = (uint64_t)-ENOMEM; return (uint64_t)regs; }
            file->flags = O_RDWR;
            current_process->files[fd] = file;
            epoll_ctxs[fd] = ctx;
            regs->rax = (uint64_t)fd;
            return (uint64_t)regs;
        }
        case 233: { // epoll_ctl
            int epfd = (int)arg1;
            int op = (int)arg2;
            int fd = (int)arg3;
            struct epoll_event* event = (struct epoll_event*)arg4;
            if (!current_process || epfd < 0 || epfd >= MAX_FILES || fd < 0 || fd >= MAX_FILES) {
                regs->rax = (uint64_t)-EBADF; return (uint64_t)regs;
            }
            struct epoll_ctx* ctx = epoll_ctxs[epfd];
            if (!ctx) { regs->rax = (uint64_t)-EINVAL; return (uint64_t)regs; }

            if (op == EPOLL_CTL_ADD) {
                if (!event) { regs->rax = (uint64_t)-EFAULT; return (uint64_t)regs; }
                struct epoll_event ev;
                if (takein(&ev, event, sizeof(ev)) < 0) { regs->rax = (uint64_t)-EFAULT; return (uint64_t)regs; }
                for (int i = 0; i < MAX_EPOLL_WATCH; i++) {
                    if (!ctx->watches[i].active) {
                        ctx->watches[i].fd = fd;
                        ctx->watches[i].events = ev.events;
                        ctx->watches[i].data = (uint64_t)ev.data;
                        ctx->watches[i].active = true;
                        ctx->watch_count++;
                        regs->rax = 0;
                        return (uint64_t)regs;
                    }
                }
                regs->rax = (uint64_t)-ENOMEM;
            } else if (op == EPOLL_CTL_DEL) {
                for (int i = 0; i < MAX_EPOLL_WATCH; i++) {
                    if (ctx->watches[i].active && ctx->watches[i].fd == fd) {
                        ctx->watches[i].active = false;
                        ctx->watch_count--;
                        regs->rax = 0;
                        return (uint64_t)regs;
                    }
                }
                regs->rax = (uint64_t)-ENOENT;
            } else if (op == EPOLL_CTL_MOD) {
                if (!event) { regs->rax = (uint64_t)-EFAULT; return (uint64_t)regs; }
                struct epoll_event ev;
                if (takein(&ev, event, sizeof(ev)) < 0) { regs->rax = (uint64_t)-EFAULT; return (uint64_t)regs; }
                bool found = false;
                for (int i = 0; i < MAX_EPOLL_WATCH; i++) {
                    if (ctx->watches[i].active && ctx->watches[i].fd == fd) {
                        ctx->watches[i].events = ev.events;
                        ctx->watches[i].data = (uint64_t)ev.data;
                        found = true;
                        break;
                    }
                }
                regs->rax = found ? 0 : -ENOENT;
            } else {
                regs->rax = (uint64_t)-EINVAL;
            }
            return (uint64_t)regs;
        }
        case 232: { // epoll_wait
            int epfd = (int)arg1;
            struct epoll_event* events = (struct epoll_event*)arg2;
            int maxevents = (int)arg3;
            int timeout = (int)arg4;
            if (!current_process || epfd < 0 || epfd >= MAX_FILES || !events || maxevents <= 0) {
                regs->rax = (uint64_t)-EINVAL; return (uint64_t)regs;
            }
            struct epoll_ctx* ctx = epoll_ctxs[epfd];
            if (!ctx) { regs->rax = (uint64_t)-EINVAL; return (uint64_t)regs; }

            int ready = 0;
            for (int elapsed = 0; ; elapsed++) {
                ready = 0;
                for (int i = 0; i < MAX_EPOLL_WATCH && ready < maxevents; i++) {
                    if (!ctx->watches[i].active) continue;
                    int fd = ctx->watches[i].fd;
                    if (fd >= MAX_FILES || !current_process->files[fd]) continue;
                    short rev = poll_revents(current_process->files[fd]) & (ctx->watches[i].events | POLLERR | POLLHUP);
                    if (rev) {
                        struct epoll_event ev;
                        ev.events = rev;
                        ev.data = (int64_t)ctx->watches[i].data;
                        if (takeout(&events[ready], &ev, sizeof(ev)) < 0) {
                            regs->rax = (uint64_t)-EFAULT; return (uint64_t)regs;
                        }
                        ready++;
                    }
                }
                if (ready || timeout == 0 || (timeout > 0 && elapsed >= timeout)) break;
                sleep(1);
            }
            regs->rax = (uint64_t)ready;
            return (uint64_t)regs;
        }
        case 281: { // epoll_pwait
            int epfd = (int)arg1;
            struct epoll_event* events = (struct epoll_event*)arg2;
            int maxevents = (int)arg3;
            int timeout = (int)arg4;
            (void)arg5; /* sigmask - not implemented */
            if (!current_process || epfd < 0 || epfd >= MAX_FILES || !events || maxevents <= 0) {
                regs->rax = (uint64_t)-EINVAL; return (uint64_t)regs;
            }
            struct epoll_ctx* ctx = epoll_ctxs[epfd];
            if (!ctx) { regs->rax = (uint64_t)-EINVAL; return (uint64_t)regs; }

            int ready = 0;
            for (int elapsed = 0; ; elapsed++) {
                ready = 0;
                for (int i = 0; i < MAX_EPOLL_WATCH && ready < maxevents; i++) {
                    if (!ctx->watches[i].active) continue;
                    int fd = ctx->watches[i].fd;
                    if (fd >= MAX_FILES || !current_process->files[fd]) continue;
                    short rev = poll_revents(current_process->files[fd]) & (ctx->watches[i].events | POLLERR | POLLHUP);
                    if (rev) {
                        struct epoll_event ev;
                        ev.events = rev;
                        ev.data = (int64_t)ctx->watches[i].data;
                        if (takeout(&events[ready], &ev, sizeof(ev)) < 0) {
                            regs->rax = (uint64_t)-EFAULT; return (uint64_t)regs;
                        }
                        ready++;
                    }
                }
                if (ready || timeout == 0 || (timeout > 0 && elapsed >= timeout)) break;
                sleep(1);
            }
            regs->rax = (uint64_t)ready;
            return (uint64_t)regs;
        }
        case 41: { // socket
            regs->rax = (uint64_t)sys_sock_socket((int)arg1, (int)arg2, (int)arg3);
            return (uint64_t)regs;
        }
        case 50: { // listen
            regs->rax = (uint64_t)sys_sock_listen((int)arg1, (int)arg2);
            return (uint64_t)regs;
        }
        case 42: { // connect
            regs->rax = (uint64_t)sys_sock_connect((int)arg1, (const void*)arg2, (int)arg3);
            return (uint64_t)regs;
        }
        case 43: { // accept
            regs->rax = (uint64_t)sys_sock_accept((int)arg1, (void*)arg2, (void*)arg3, 0);
            return (uint64_t)regs;
        }
        case 288: { // accept4
            regs->rax = (uint64_t)sys_sock_accept((int)arg1, (void*)arg2, (void*)arg3, (int)arg4);
            return (uint64_t)regs;
        }
        case 49: { // bind
            regs->rax = (uint64_t)sys_sock_bind((int)arg1, (const void*)arg2, (int)arg3);
            return (uint64_t)regs;
        }
        case 39: // getpid
            if (current_process) {
                regs->rax = current_process->pid;
            } else {
                regs->rax = 0;
            }
            return (uint64_t)regs;
        case 110: // getppid
            regs->rax = current_process ? current_process->parent_pid : 0;
            return (uint64_t)regs;
        case 109: // setpgid
            regs->rax = 0;
            return (uint64_t)regs;
        case 121: // getpgid
            regs->rax = current_process ? current_process->pid : 0;
            return (uint64_t)regs;
        case 96: { // gettimeofday
            int64_t ns = (int64_t)timekeeper_timefromboot();
            int64_t tv[2] = { ns / 1000000000LL, (ns % 1000000000LL) / 1000 };
            if (arg1 && takeout((void*)arg1, tv, sizeof(tv)) < 0) {
                regs->rax = (uint64_t)-EFAULT;
                return (uint64_t)regs;
            }
            if (arg2) {
                int64_t tz[2] = {0, 0};
                takeout((void*)arg2, tz, sizeof(tz));
            }
            regs->rax = 0;
            return (uint64_t)regs;
        }

	case 231: // sys_exit_group
	    if (current_process) {
	        extern registers_t* do_exit(int code);
	        regs = do_exit((int)arg1);
	    }
	    return (uint64_t)regs;

	case 22: {
            int fds[2];
            int r = k_pipe(fds, 0);
            if (r >= 0 && takeout((int*)arg1, fds, sizeof(fds)) < 0) r = -EFAULT;
            regs->rax = r;
	    return (uint64_t)regs;
	}
	case 293: { // pipe2
            int fds[2];
            int r = k_pipe(fds, (int)arg2);
            if (r >= 0 && takeout((int*)arg1, fds, sizeof(fds)) < 0) r = -EFAULT;
            regs->rax = r;
	    return (uint64_t)regs;
	}
	case 290: // eventfd2
	    regs->rax = (uint64_t)k_eventfd((unsigned int)arg1, (int)arg2);
	    return (uint64_t)regs;
	case 284: // eventfd
	    regs->rax = (uint64_t)k_eventfd((unsigned int)arg1, 0);
	    return (uint64_t)regs;
	case 29: // shmget
	    regs->rax = (uint64_t)sys_shmget((int)arg1, (size_t)arg2, (int)arg3);
	    return (uint64_t)regs;
	case 30: // shmat
	    regs->rax = (uint64_t)sys_shmat((int)arg1, (uintptr_t)arg2, (int)arg3);
	    return (uint64_t)regs;
	case 31: // shmctl
	    regs->rax = (uint64_t)sys_shmctl((int)arg1, (int)arg2, (void*)arg3);
	    return (uint64_t)regs;
	case 67: // shmdt
	    regs->rax = (uint64_t)sys_shmdt((uintptr_t)arg1);
	    return (uint64_t)regs;
	case 32: // dup
	    regs->rax = k_dup((int)arg1);
	    return (uint64_t)regs;
	case 33: // dup2
	    regs->rax = k_dup2((int)arg1, (int)arg2, 0);
	    return (uint64_t)regs;
	case 292: // dup3
	    regs->rax = k_dup2((int)arg1, (int)arg2, (int)arg3 & O_CLOEXEC);
	    return (uint64_t)regs;
	case 72: // fcntl
	    regs->rax = (uint64_t)sys_fcntl((int)arg1, (int)arg2, (long)arg3);
	    return (uint64_t)regs;
	case 80: { // chdir
            char abspath[4096];
            int r = resolve_at_path(AT_FDCWD, (const char*)arg1, abspath, sizeof(abspath));
            if (r < 0) { regs->rax = (uint64_t)r; return (uint64_t)regs; }
            vfs_node_t* node = vfs_path_to_node(abspath);
            if (!node) { regs->rax = (uint64_t)-ENOENT; return (uint64_t)regs; }
            if (node->type != VFS_DIRECTORY) { regs->rax = (uint64_t)-ENOTDIR; return (uint64_t)regs; }
            if (current_process) strncpy(current_process->cwd, abspath, sizeof(current_process->cwd) - 1);
            regs->rax = 0;
	    return (uint64_t)regs;
	}
	case 79: { // getcwd
            if (!arg1 || !arg2) { regs->rax = (uint64_t)-EFAULT; return (uint64_t)regs; }
            const char* cwd = proc_cwd();
            size_t len = strlen(cwd) + 1;
            if (len > arg2) { regs->rax = (uint64_t)-ERANGE; return (uint64_t)regs; }
            regs->rax = takeout((char*)arg1, cwd, len) < 0 ? (uint64_t)-EFAULT : arg1;
	    return (uint64_t)regs;
	}

	case 14: // rt_sigprocmask
	    regs->rax = (uint64_t)sys_rt_sigprocmask((int)arg1, (const uint64_t*)arg2, (uint64_t*)arg3, (size_t)arg4);
	    return (uint64_t)regs;

        case 112: // setsid
	    regs->rax = 0; 
	    return (uint64_t)regs;

	case 13: // rt_sigaction
	    regs->rax = (uint64_t)sys_rt_sigaction((int)arg1, (const void*)arg2, (void*)arg3, (size_t)arg4);
	    return (uint64_t)regs;
	case 127:
	    regs->rax = (uint64_t)sys_rt_sigpending((uint64_t*)arg1, (size_t)arg2);
	    return (uint64_t)regs;
	case 62:
	    regs->rax = (uint64_t)sys_kill((int)arg1, (int)arg2);
	    return (uint64_t)regs;
	case 200:
	    if ((int)arg1 <= 0) regs->rax = (uint64_t)-EINVAL;
	    else regs->rax = (uint64_t)sys_kill((int)arg1, (int)arg2);
	    return (uint64_t)regs;
	case 234:
	    if ((int)arg2 <= 0) regs->rax = (uint64_t)-EINVAL;
	    else regs->rax = (uint64_t)sys_kill((int)arg2, (int)arg3);
	    return (uint64_t)regs;
	case 131:
	    regs->rax = (uint64_t)sys_sigaltstack((const void*)arg1, (void*)arg2);
	    return (uint64_t)regs;

	case 10: // mprotect
	    regs->rax = (uint64_t)sys_mprotect((void*)arg1, (size_t)arg2, (int)arg3);
	    return (uint64_t)regs;

	case 11:
	    regs->rax = (uint64_t)sys_munmap((void*)arg1, (size_t)arg2);
	    return (uint64_t)regs;

	case 25: // mremap
	    regs->rax = (uint64_t)sys_mremap((void*)arg1, (size_t)arg2, (size_t)arg3, (int)arg4, (void*)arg5);
	    return (uint64_t)regs;

	case 130: // rt_sigsuspend
	    regs->rax = (uint64_t)sys_rt_sigsuspend((const uint64_t*)arg1, (size_t)arg2);
	    return (uint64_t)regs;

	case 137: // statfs
	    regs->rax = (uint64_t)sys_statfs_common((void*)arg1);
	    return (uint64_t)regs;

	case 138: // fstatfs
	    regs->rax = (uint64_t)sys_statfs_common((void*)arg2);
	    return (uint64_t)regs;

	case 221: // fadvise64
	    regs->rax = 0;
	    return (uint64_t)regs;

	case 63: { // uname
            char uts[390];
            memset(uts, 0, sizeof(uts));
            strcpy(uts + 0*65, "Linux");
            strcpy(uts + 1*65, "znu");
            strcpy(uts + 2*65, "5.0.0");
            strcpy(uts + 3*65, "#1 znu");
            strcpy(uts + 4*65, "x86_64");
            strcpy(uts + 5*65, "(none)");
            regs->rax = takeout((void*)arg1, uts, sizeof(uts)) < 0 ? (uint64_t)-EFAULT : 0;
            return (uint64_t)regs;
        }
	case 228: { // clock_gettime
            int64_t ns = (int64_t)timekeeper_timefromboot();
            int64_t tv[2] = { ns / 1000000000LL, ns % 1000000000LL };
            regs->rax = takeout((void*)arg2, tv, sizeof(tv)) < 0 ? (uint64_t)-EFAULT : 0;
            return (uint64_t)regs;
        }
	case 102: case 104: case 107: case 108: // getuid/euid/gid/egid
	    regs->rax = 0;
	    return (uint64_t)regs;
	case 115: // getgroups
	    regs->rax = 0;
	    return (uint64_t)regs;
	case 116: // setgroups
	    regs->rax = 0;
	    return (uint64_t)regs;
	case 124: // getsid
	    regs->rax = current_process ? current_process->pid : 0;
	    return (uint64_t)regs;
	case 105: case 106: case 117: case 118: case 119: case 120: case 122: case 123:
	    // setuid/setgid/resuid/resgid/fsuid/fsgid: single-uid guest
	    regs->rax = 0;
	    return (uint64_t)regs;
	case 186: // gettid
	    regs->rax = current_process ? current_process->pid : 0;
	    return (uint64_t)regs;
	case 28: // madvise
	case 273: // set_robust_list
	case 324: // membarrier
	    regs->rax = 0;
	    return (uint64_t)regs;
	case 334: // rseq
	    regs->rax = (uint64_t)-ENOSYS;
	    return (uint64_t)regs;

	case 38: { // setitimer
	    struct k_timeval { long tv_sec; long tv_usec; };
	    struct k_itimerval { struct k_timeval it_interval; struct k_timeval it_value; };

	    if ((long)arg1 < 0 || (long)arg1 > 2) {
	        regs->rax = (uint64_t)-EINVAL;
	        return (uint64_t)regs;
	    }

	    extern uint64_t get_timer_ticks(void);
	    uint64_t now = get_timer_ticks();

	    if ((long)arg1 == 0 && arg3) {
	        struct k_itimerval cur = {0};
	        if (current_process->itimer_real_expiry) {
	            uint64_t rem = 0;
	            if (current_process->itimer_real_expiry > now)
	                rem = current_process->itimer_real_expiry - now;
	            cur.it_value.tv_sec = (long)(rem / 1000ULL);
	            cur.it_value.tv_usec = (long)((rem % 1000ULL) * 1000ULL);
	            cur.it_interval.tv_sec = (long)(current_process->itimer_real_interval / 1000ULL);
	            cur.it_interval.tv_usec = (long)((current_process->itimer_real_interval % 1000ULL) * 1000ULL);
	        }
	        if (takeout((void*)arg3, &cur, sizeof(cur)) < 0) {
	            regs->rax = (uint64_t)-EFAULT;
	            return (uint64_t)regs;
	        }
	    }

	    if (arg2) {
	        struct k_itimerval nv;
	        if (takein(&nv, (void*)arg2, sizeof(nv)) < 0) {
	            regs->rax = (uint64_t)-EFAULT;
	            return (uint64_t)regs;
	        }
	        if (nv.it_value.tv_sec < 0 || nv.it_value.tv_usec < 0 || nv.it_value.tv_usec >= 1000000L ||
	            nv.it_interval.tv_sec < 0 || nv.it_interval.tv_usec < 0 || nv.it_interval.tv_usec >= 1000000L) {
	            regs->rax = (uint64_t)-EINVAL;
	            return (uint64_t)regs;
	        }
	        if ((long)arg1 == 0) {
	            uint64_t value_ms = (uint64_t)nv.it_value.tv_sec * 1000ULL + (uint64_t)nv.it_value.tv_usec / 1000ULL;
	            uint64_t interval_ms = (uint64_t)nv.it_interval.tv_sec * 1000ULL + (uint64_t)nv.it_interval.tv_usec / 1000ULL;
	            if (value_ms) {
	                current_process->itimer_real_expiry = now + value_ms;
	                current_process->itimer_real_interval = interval_ms;
	            } else {
	                current_process->itimer_real_expiry = 0;
	                current_process->itimer_real_interval = 0;
	            }
	        }
	    }

	    regs->rax = 0;
	    return (uint64_t)regs;
	}

	case 35: { // nanosleep
	    struct timespec { long tv_sec; long tv_nsec; };
	    if (!current_process) { regs->rax = 0; return (uint64_t)regs; }

	    // Restart after sleep: marker means we already slept.
	    if (current_process->wait_reason == WAIT_SLEEP && current_process->wait_channel == (void*)&current_process->sleep_deadline) {
	        current_process->wait_reason = WAIT_NONE;
	        current_process->wait_channel = NULL;
	        current_process->sleep_deadline = 0;
	        regs->rax = 0;
	        return (uint64_t)regs;
	    }

	    struct timespec req;
	    if (takein(&req, (void*)arg1, sizeof(req)) < 0) {
	        regs->rax = (uint64_t)-EFAULT;
	        return (uint64_t)regs;
	    }
	    if (arg2) {
	        struct timespec rem = {0, 0};
	        takeout((void*)arg2, &rem, sizeof(rem));
	    }
	    if (req.tv_sec < 0 || req.tv_nsec < 0 || req.tv_nsec >= 1000000000L) {
	        regs->rax = (uint64_t)-EINVAL;
	        return (uint64_t)regs;
	    }
	    uint64_t ms = (uint64_t)req.tv_sec * 1000ULL + (uint64_t)req.tv_nsec / 1000000ULL;
	    if (ms == 0 && (req.tv_sec != 0 || req.tv_nsec != 0)) ms = 1;
	    if (ms == 0) { regs->rax = 0; return (uint64_t)regs; }

	    extern uint64_t get_timer_ticks(void);
	    current_process->sleep_deadline = get_timer_ticks() + ms;
	    current_process->state = TASK_SLEEPING;
	    current_process->wait_reason = WAIT_SLEEP;
	    current_process->wait_channel = (void*)&current_process->sleep_deadline;
	    regs->rip -= 2;  // restart syscall instruction on wake
	    return 1;  // block
	}

	case 302: // prlimit64
	    regs->rax = 0;
	    return (uint64_t)regs;

	case 97: // setrlimit
	    regs->rax = 0;
	    return (uint64_t)regs;

        case 60: // exit
            if (current_process) {
                extern registers_t* do_exit(int code);
                regs = do_exit((int)arg1);
            }
            return (uint64_t)regs;

        case 61: // wait4
            if (current_process) {
                extern int do_wait(int pid, int* status, int options, bool* should_block);
                bool should_block = false;

                int result = do_wait((int)arg1, (int*)arg2, (int)arg3, &should_block);
                
                if (should_block) {
                    regs->rip -= 2;
                    return 1;
                }

                regs->rax = (uint64_t)result;
            }
            return (uint64_t)regs;

        case 169: // reboot
            p_info("sys", "\n\nReboot called from user process\n\n");
            kernel_reboot();
            regs->rax = 0;
            return (uint64_t)regs;
        
        case ZNU_SYS_shutdown: // shutdown (znu; Linux 48 is signalfd4)
            p_info("sys", "\n\nShutdown called from user process\n\n");
            kernel_shutdown();
            regs->rax = 0;
            return (uint64_t)regs;

        case 48: { // shutdown
            regs->rax = (uint64_t)sys_sock_shutdown((int)arg1, (int)arg2);
            return (uint64_t)regs;
        }
        case 44: { // sendto
            regs->rax = (uint64_t)sys_sock_sendto((int)arg1, (const void*)arg2, (size_t)arg3, (int)arg4, (const void*)arg5, (int)arg6);
            return (uint64_t)regs;
        }
        case 45: { // recvfrom
            regs->rax = (uint64_t)sys_sock_recvfrom((int)arg1, (void*)arg2, (size_t)arg3, (int)arg4, (void*)arg5, (void*)arg6);
            return (uint64_t)regs;
        }
        case 46: { // sendmsg
            regs->rax = (uint64_t)sys_sock_sendmsg((int)arg1, (const void*)arg2, (int)arg3);
            return (uint64_t)regs;
        }
        case 47: { // recvmsg
            regs->rax = (uint64_t)sys_sock_recvmsg((int)arg1, (void*)arg2, (int)arg3);
            return (uint64_t)regs;
        }
        case 51: { // getsockname
            regs->rax = (uint64_t)sys_sock_getsockname((int)arg1, (void*)arg2, (void*)arg3);
            return (uint64_t)regs;
        }
        case 52: { // getpeername
            regs->rax = (uint64_t)sys_sock_getpeername((int)arg1, (void*)arg2, (void*)arg3);
            return (uint64_t)regs;
        }
        case 53: { // socketpair
            regs->rax = (uint64_t)sys_sock_socketpair((int)arg1, (int)arg2, (int)arg3, (void*)arg4);
            return (uint64_t)regs;
        }
        case 55: { // getsockopt
            regs->rax = (uint64_t)sys_sock_getsockopt((int)arg1, (int)arg2, (int)arg3, (void*)arg4, (void*)arg5);
            return (uint64_t)regs;
        }
        case 229: // clone3 / other (stub)
            regs->rax = 0;
            return (uint64_t)regs;
        case 40: { // sendfile(out_fd, in_fd, offset, count)
            regs->rax = (uint64_t)k_sendfile((int)arg1, (int)arg2, (off_t*)arg3, (size_t)arg4);
            return (uint64_t)regs;
        }
        case 54: { // setsockopt
            regs->rax = (uint64_t)sys_sock_setsockopt((int)arg1, (int)arg2, (int)arg3, (const void*)arg4, (unsigned int)arg5);
            return (uint64_t)regs;
        }
        case 202: { // futex
            uintptr_t uaddr = arg1;
            int op = (int)(arg2 & ~FUTEX_PRIVATE_FLAG);
            int val = (int)arg3;
            if (!current_process || !uaddr || !user_range_ok((void*)uaddr, sizeof(int))) {
                regs->rax = (uint64_t)-EINVAL;
                return (uint64_t)regs;
            }

            if (op == 0 || op == 9) { // FUTEX_WAIT / WAIT_BITSET
                int expected = 0;
                if (takein(&expected, (void*)uaddr, sizeof(int)) < 0) {
                    regs->rax = (uint64_t)-EFAULT;
                    return (uint64_t)regs;
                }
                if (expected != val) {
                    regs->rax = (uint64_t)-EAGAIN;
                    return (uint64_t)regs;
                }

                int slot = -1;
                for (int i = 0; i < 256; i++) {
                    if (!futex_waiters[i].used) { slot = i; break; }
                }
                if (slot < 0) {
                    regs->rax = (uint64_t)-ENOMEM;
                    return (uint64_t)regs;
                }
                futex_waiters[slot].used = 1;
                futex_waiters[slot].uaddr = uaddr;
                futex_waiters[slot].pid = current_process->pid;

                current_process->state = TASK_WAITING;
                current_process->wait_reason = WAIT_IPC;
                current_process->wait_channel = (void*)uaddr;
                current_process->wait_pid = -1;

                regs->rip -= 2;
                return 1;
            }

            if (op == 1 || op == 10) { // FUTEX_WAKE / WAKE_BITSET
                int to_wake = val;
                if (to_wake <= 0) to_wake = 256;
                int woken = 0;
                for (int i = 0; i < 256 && woken < to_wake; i++) {
                    if (!futex_waiters[i].used) continue;
                    if (futex_waiters[i].uaddr != uaddr) continue;

                    uint64_t pid = futex_waiters[i].pid;
                    futex_waiters[i].used = 0;

                    for (int j = 0; j < MAX_PROCESSES; j++) {
                        if (!processes[j] || processes[j]->pid != pid) continue;
                        if (processes[j]->state == TASK_WAITING) {
                            processes[j]->state = TASK_READY;
                            processes[j]->wait_reason = WAIT_NONE;
                            processes[j]->wait_channel = NULL;
                            processes[j]->wait_pid = -1;
                        }
                        break;
                    }
                    woken++;
                }
                regs->rax = (uint64_t)woken;
                return (uint64_t)regs;
            }

            regs->rax = 0;
            return (uint64_t)regs;
        }
        case 251: // io_getevents (stub)
            regs->rax = 0;
            return (uint64_t)regs;
        case 252: // io_submit (stub)
            regs->rax = 0;
            return (uint64_t)regs;
        case 253: // io_cancel (stub)
            regs->rax = 0;
            return (uint64_t)regs;
        case 254: // io_destroy (stub)
            regs->rax = 0;
            return (uint64_t)regs;
        case 255: // io_setup (stub)
            regs->rax = 0;
            return (uint64_t)regs;
        case 256: // io_setup (alt) (stub)
            regs->rax = 0;
            return (uint64_t)regs;
        case 331: // io_pgetevents (stub)
            regs->rax = 0;
            return (uint64_t)regs;
        case 287: // timerfd_gettime (unsupported)
            regs->rax = (uint64_t)-ENOSYS;
            return (uint64_t)regs;
        case 101: { // ptrace(request, pid, addr, data)
            long request = (long)arg1;
            pid_t pid = (pid_t)arg2;
            void* addr = (void*)arg3;
            void* data = (void*)arg4;

            if (!current_process) {
                regs->rax = (uint64_t)-ESRCH;
                return (uint64_t)regs;
            }

            if (request == 0) { // PTRACE_TRACEME
                current_process->ptrace_parent = current_process->parent_pid;
                current_process->syscall_trace = false;
                regs->rax = 0;
                return (uint64_t)regs;
            }

            process_t* target = NULL;
            for (int i = 0; i < MAX_PROCESSES; i++) {
                if (processes[i] && processes[i]->pid == (uint64_t)pid) {
                    target = processes[i];
                    break;
                }
            }
            if (!target) {
                regs->rax = (uint64_t)-ESRCH;
                return (uint64_t)regs;
            }

            if (request == 1 || request == 2) { // PTRACE_PEEKTEXT / PTRACE_PEEKDATA
                uint64_t val;
                if (takein(&val, addr, sizeof(val)) < 0) {
                    regs->rax = (uint64_t)-EFAULT;
                    return (uint64_t)regs;
                }
                if (takeout(data, &val, sizeof(val)) < 0) {
                    regs->rax = (uint64_t)-EFAULT;
                    return (uint64_t)regs;
                }
                regs->rax = 0;
                return (uint64_t)regs;
            }

            if (request == 12) { // PTRACE_GETREGS
                if (takeout(data, &target->context, sizeof(target->context)) < 0) {
                    regs->rax = (uint64_t)-EFAULT;
                    return (uint64_t)regs;
                }
                regs->rax = 0;
                return (uint64_t)regs;
            }

            if (request == 7 || request == 16) { // PTRACE_CONT (and legacy alias)
                target->syscall_trace = false;
                target->state = TASK_RUNNING;
                regs->rax = 0;
                return (uint64_t)regs;
            }

            if (request == 24) { // PTRACE_SYSCALL
                target->syscall_trace = true;
		target->in_syscall_entry = false;
                target->state = TASK_RUNNING;
		target->wait_reason = WAIT_NONE;
                regs->rax = 0;
                return (uint64_t)regs;
            }

            if (request == 17) { // PTRACE_DETACH
                target->ptrace_parent = 0;
                target->syscall_trace = false;
                target->state = TASK_RUNNING;
                regs->rax = 0;
                return (uint64_t)regs;
            }

            if (request == 0x4200) { // PTRACE_SETOPTIONS
                regs->rax = 0;
                return (uint64_t)regs;
            }

            regs->rax = (uint64_t)-ENOSYS;
            return (uint64_t)regs;
        }
            return (uint64_t)regs;
        case 141: // getpgid (stub)
            regs->rax = 0;
            return (uint64_t)regs;
        case 157: // prctl (stub)
            regs->rax = 0;
        case 275: // set_robust_list (stub)
            regs->rax = 0;
            return (uint64_t)regs;
	case ZNU_SYS_zipc: { // zipc (znu): native IPC (see Documentation/ipc.md)
            long r = zipc_syscall(regs, arg1, arg2, arg3, arg4, arg5);
            if (r == ZIPC_BLOCK)
                return 1;                       // parked; syscall restarts on wake
            regs->rax = (uint64_t)r;
            return (uint64_t)regs;
	}

	case ZNU_SYS_proc_new: {  // proc_new() -> handle
	    extern long sys_proc_new(void);
	    regs->rax = (uint64_t)sys_proc_new();
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_map: {  // proc_map(h, uva, len, prot, src, src_len)
	    extern long sys_proc_map(int, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
	    regs->rax = (uint64_t)sys_proc_map((int)arg1, arg2, arg3, arg4, arg5, regs->r9);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_protect: {  // proc_protect(handle, uva, len, prot)
	    extern long sys_proc_protect(int, uint64_t, uint64_t, uint64_t);
	    regs->rax = (uint64_t)sys_proc_protect((int)arg1, arg2, arg3, arg4);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_set_tls: {  // proc_set_tls(handle, base)
	    extern long sys_proc_set_tls(int, uint64_t);
	    regs->rax = (uint64_t)sys_proc_set_tls((int)arg1, arg2);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_set_meta: {
	    extern long sys_proc_set_meta(int, uint64_t, uint64_t, uint64_t, const char*);
	    regs->rax = (uint64_t)sys_proc_set_meta((int)arg1, arg2, arg3, arg4, (const char*)arg5);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_start: {  // proc_start(handle) -> pid
	    extern long sys_proc_start(int);
	    regs->rax = (uint64_t)sys_proc_start((int)arg1);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_exec_commit: {  // proc_exec_commit(handle) -> replaces current process image
	    extern long sys_proc_exec_commit(int, registers_t*);
	    regs->rax = (uint64_t)sys_proc_exec_commit((int)arg1, regs);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_destroy: {  // proc_destroy(handle)
	    extern long sys_proc_destroy(int);
	    regs->rax = (uint64_t)sys_proc_destroy((int)arg1);
	    return (uint64_t)regs;
	}

	case ZNU_SYS_proc_list: {  // znu ps
		typedef struct { uint64_t pid; uint64_t ppid; int32_t state; uint32_t flags; char name[32]; } znu_procinfo_t;
		znu_procinfo_t *ubuf = (znu_procinfo_t*)arg1;
		size_t maxn = (size_t)arg2;
		process_t *list[MAX_PROCESSES + MAX_KTHREADS + 1];
		size_t total = 0;
		if (idle_process) list[total++] = idle_process;
		total += (size_t)kthread_snapshot(&list[total], MAX_KTHREADS);
		for (int i = 0; i < MAX_PROCESSES; i++) {
			process_t *p = processes[i];
			if (!p || p->state == TASK_ZOMBIE) continue;
			if (total < sizeof(list) / sizeof(list[0])) list[total++] = p;
		}
		if (maxn > total) maxn = total;
		if (maxn && (!ubuf || !user_range_ok(ubuf, maxn * sizeof(znu_procinfo_t)))) {
			regs->rax = (uint64_t)-EFAULT;
			return (uint64_t)regs;
		}
		for (size_t out = 0; out < maxn; out++) {
			process_t *p = list[out];
			znu_procinfo_t info;
			memset(&info, 0, sizeof(info));
			info.pid = p->pid;
			info.ppid = p->parent_pid;
			info.state = (int32_t)p->state;
			info.flags = p->is_kthread ? ZNU_PROC_F_KTHREAD : 0;
			strncpy(info.name, p->name[0] ? p->name : "unknown", sizeof(info.name)-1);
			takeout(&ubuf[out], &info, sizeof(info));
		}
		regs->rax = maxn;
		return (uint64_t)regs;
	}

	case ZNU_SYS_sysctl: {
		regs->rax = (uint64_t)sys_sysctl((const int*)arg1, (unsigned)arg2,
		                                 (void*)arg3, (size_t*)arg4,
		                                 (const void*)arg5, (size_t)arg6);
		return (uint64_t)regs;
	}

	case ZNU_SYS_sysctl_byname: {
		regs->rax = (uint64_t)sys_sysctl_byname((const char*)arg1,
		                                         (void*)arg2, (size_t*)arg3,
		                                         (const void*)arg4, (size_t)arg5);
		return (uint64_t)regs;
	}

	case ZNU_SYS_zfilt: // sys_zfilt (znu)
            regs->rax = (uint64_t)sys_zfilt((const void*)arg1, (size_t)arg2, (struct zfilt_result*)arg3);
    	    return (uint64_t)regs;

        default: {
	    static uint8_t unsupported_seen[512 / 8];
	    if (num < 512 && !(unsupported_seen[num / 8] & (1U << (num % 8)))) {
	        unsupported_seen[num / 8] |= (uint8_t)(1U << (num % 8));
	        p_warn("sys", "unsupported syscall: %ld pid=%d rip=0x%lx arg1=0x%lx arg2=0x%lx arg3=0x%lx",
	               (long)num, current_process ? current_process->pid : -1,
	               (unsigned long)regs->rip, (unsigned long)regs->rdi,
	               (unsigned long)regs->rsi, (unsigned long)regs->rdx);
	    }
            regs->rax = (uint64_t)-ENOSYS;
            return (uint64_t)regs;
	}
    }
}
