#include <kernel/pty.h>
#include <kernel/tty.h>
#include <vfs.h>
#include <proc.h>
#include <string.h>
#include <stdlib.h>
#include <termios.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <prelude.h>

#define PTY_BUF_SIZE 4096

#define TIOCSPTLCK 0x40045431UL
#define TIOCGPTN   0x80045430UL
#define TIOCGWINSZ 0x5413UL
#define TIOCSWINSZ 0x5414UL
#define TIOCSCTTY  0x540EUL
#define TIOCNOTTY  0x5422UL
#define FIONREAD   0x541BUL
#define TIOCGPGRP  0x540FUL
#define TIOCSPGRP  0x5410UL
#define TIOCGSID   0x5429UL

#define POLLIN  0x001
#define POLLOUT 0x004
#define POLLHUP 0x010

typedef struct pty_endpoint {
    struct pty_pair* pair;
    bool is_master;
} pty_endpoint_t;

typedef struct pty_pair {
    bool used;
    bool locked;
    int index;

    pty_endpoint_t master_ep;
    pty_endpoint_t slave_ep;

    char in_buf[PTY_BUF_SIZE];
    size_t in_head, in_tail;

    char out_buf[PTY_BUF_SIZE];
    size_t out_head, out_tail;

    char line_buf[PTY_BUF_SIZE];
    size_t line_len;

    struct termios termios;
    uint16_t winsz_row, winsz_col;
} pty_pair_t;

static pty_pair_t ptys[MAX_PTYS];
static vfs_node_t pty_master_nodes[MAX_PTYS];
static vfs_node_t pty_slave_nodes[MAX_PTYS];
static vfs_node_t* ptmx_node = NULL;
static vfs_ops_t pty_master_ops;
static vfs_ops_t pty_slave_ops;
static vfs_ops_t ptmx_ops;

static bool ring_empty(size_t head, size_t tail) { return head == tail; }
static bool ring_full(size_t head, size_t tail) { return ((head + 1) % PTY_BUF_SIZE) == tail; }

static void ring_put(char* buf, size_t* head, size_t tail, char c) {
    if (ring_full(*head, tail)) return;
    buf[*head] = c;
    *head = (*head + 1) % PTY_BUF_SIZE;
}

static char ring_get(char* buf, size_t* tail) {
    char c = buf[*tail];
    *tail = (*tail + 1) % PTY_BUF_SIZE;
    return c;
}

static inline vfs_node_t* pty_master_node(pty_pair_t* p) { return &pty_master_nodes[p->index]; }
static inline vfs_node_t* pty_slave_node(pty_pair_t* p) { return &pty_slave_nodes[p->index]; }

static void wake_channel(vfs_node_t* node) {
    if (!node) return;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t* p = processes[i];
        if (!p || p->is_kthread) continue;
        if (p->state != TASK_WAITING) continue;
        if (p->wait_channel != node) continue;
        p->state = TASK_READY;
        p->wait_reason = WAIT_NONE;
        p->wait_channel = NULL;
        p->wait_pid = -1;
    }
}

static void pty_out_put(pty_pair_t* p, char c) {
    ring_put(p->out_buf, &p->out_head, p->out_tail, c);
}

static void pty_out_write(pty_pair_t* p, const char* buf, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char c = buf[i];
        if ((p->termios.c_oflag & OPOST) && (p->termios.c_oflag & ONLCR) && c == '\n')
            pty_out_put(p, '\r');
        pty_out_put(p, c);
    }
    wake_channel(pty_master_node(p));
}

static void pty_in_deliver(pty_pair_t* p, const char* buf, size_t n) {
    for (size_t i = 0; i < n; i++)
        ring_put(p->in_buf, &p->in_head, p->in_tail, buf[i]);
    wake_channel(pty_slave_node(p));
}

static bool file_is_nonblock(vfs_node_t* node) {
    if (!current_process) return false;
    for (int i = 0; i < MAX_FILES; i++) {
        vfs_file_t* f = current_process->files[i];
        if (f && f->node == node)
            return (f->flags & O_NONBLOCK) != 0;
    }
    return false;
}

static int pty_master_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    (void)offset;
    pty_endpoint_t* ep = (pty_endpoint_t*)node->internal_data;
    if (!ep || !ep->pair) return -ENODEV;
    pty_pair_t* p = ep->pair;
    if (size == 0) return 0;
    if (ring_empty(p->out_head, p->out_tail)) {
        if (file_is_nonblock(node)) return -EAGAIN;
        return -EAGAIN;
    }
    size_t n = 0;
    char* dst = (char*)buf;
    while (n < size && !ring_empty(p->out_head, p->out_tail))
        dst[n++] = ring_get(p->out_buf, &p->out_tail);
    return (int)n;
}

static int pty_slave_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    (void)offset;
    pty_endpoint_t* ep = (pty_endpoint_t*)node->internal_data;
    if (!ep || !ep->pair) return -ENODEV;
    pty_pair_t* p = ep->pair;
    if (size == 0) return 0;
    if (ring_empty(p->in_head, p->in_tail)) return -EAGAIN;
    size_t n = 0;
    char* dst = (char*)buf;
    while (n < size && !ring_empty(p->in_head, p->in_tail))
        dst[n++] = ring_get(p->in_buf, &p->in_tail);
    wake_channel(pty_slave_node(p));
    return (int)n;
}

static int pty_master_write(vfs_node_t* node, const void* buf, size_t size, size_t offset) {
    (void)offset;
    pty_endpoint_t* ep = (pty_endpoint_t*)node->internal_data;
    if (!ep || !ep->pair) return -ENODEV;
    pty_pair_t* p = ep->pair;
    const char* src = (const char*)buf;

    for (size_t i = 0; i < size; i++) {
        char c = src[i];
        if ((p->termios.c_iflag & ICRNL) && c == '\r')
            c = '\n';

        if (p->termios.c_lflag & ICANON) {
            if (c == 127 || c == '\b') {
                if (p->line_len > 0) {
                    p->line_len--;
                    if (p->termios.c_lflag & ECHO) {
                        pty_out_put(p, '\b');
                        pty_out_put(p, ' ');
                        pty_out_put(p, '\b');
                    }
                }
                continue;
            }
            if (p->line_len < PTY_BUF_SIZE - 1)
                p->line_buf[p->line_len++] = c;
            if (p->termios.c_lflag & ECHO) {
                if (c == '\n') {
                    pty_out_put(p, '\r');
                    pty_out_put(p, '\n');
                } else {
                    pty_out_put(p, c);
                }
            }
            if (c == '\n') {
                pty_in_deliver(p, p->line_buf, p->line_len);
                p->line_len = 0;
            }
        } else {
            if (p->termios.c_lflag & ECHO)
                pty_out_put(p, c);
            pty_in_deliver(p, &c, 1);
        }
    }
    wake_channel(pty_master_node(p));
    return (int)size;
}

static int pty_slave_write(vfs_node_t* node, const void* buf, size_t size, size_t offset) {
    (void)offset;
    pty_endpoint_t* ep = (pty_endpoint_t*)node->internal_data;
    if (!ep || !ep->pair) return -ENODEV;
    pty_pair_t* p = ep->pair;
    pty_out_write(p, (const char*)buf, size);
    return (int)size;
}

static int pty_ioctl_common(pty_endpoint_t* ep, unsigned long request, void* argp) {
    pty_pair_t* p = ep->pair;
    if (!p) return -ENODEV;
    if (!argp) return -EINVAL;

    switch (request) {
        case TCGETS:
            memcpy(argp, &p->termios, sizeof(struct termios));
            return 0;
        case TCSETS:
        case TCSETSW:
        case TCSETSF:
            memcpy(&p->termios, argp, sizeof(struct termios));
            return 0;
        case TIOCGWINSZ: {
            uint16_t* ws = (uint16_t*)argp;
            ws[0] = p->winsz_row ? p->winsz_row : 25;
            ws[1] = p->winsz_col ? p->winsz_col : 80;
            ws[2] = 0;
            ws[3] = 0;
            return 0;
        }
        case TIOCSWINSZ: {
            uint16_t* ws = (uint16_t*)argp;
            p->winsz_row = ws[0];
            p->winsz_col = ws[1];
            return 0;
        }
        case FIONREAD: {
            int* n = (int*)argp;
            size_t head = ep->is_master ? p->out_head : p->in_head;
            size_t tail = ep->is_master ? p->out_tail : p->in_tail;
            *n = (int)((head + PTY_BUF_SIZE - tail) % PTY_BUF_SIZE);
            return 0;
        }
        case TIOCSCTTY:
        case TIOCNOTTY:
        case TIOCGPGRP:
        case TIOCSPGRP:
        case TIOCGSID:
            return 0;
        default:
            break;
    }
    return -ENOTTY;
}

static int pty_master_ioctl(vfs_node_t* node, unsigned long request, void* argp) {
    pty_endpoint_t* ep = (pty_endpoint_t*)node->internal_data;
    if (!ep || !ep->pair) return -ENODEV;
    pty_pair_t* p = ep->pair;
    if (request == TIOCGPTN) {
        if (!argp) return -EFAULT;
        *(unsigned int*)argp = (unsigned int)p->index;
        return 0;
    }
    if (request == TIOCSPTLCK) {
        if (!argp) return -EFAULT;
        int val = *(int*)argp;
        p->locked = (val != 0);
        return 0;
    }
    return pty_ioctl_common(ep, request, argp);
}

static int pty_slave_ioctl(vfs_node_t* node, unsigned long request, void* argp) {
    pty_endpoint_t* ep = (pty_endpoint_t*)node->internal_data;
    if (!ep || !ep->pair) return -ENODEV;
    if (request == TIOCGPTN) {
        if (!argp) return -EFAULT;
        *(unsigned int*)argp = (unsigned int)ep->pair->index;
        return 0;
    }
    return pty_ioctl_common(ep, request, argp);
}

static void pty_init_pair(pty_pair_t* p, int index) {
    bool was_used = p->used;
    memset(p, 0, sizeof(*p));
    p->used = true;
    p->locked = true;
    p->index = index;
    p->master_ep.pair = p;
    p->master_ep.is_master = true;
    p->slave_ep.pair = p;
    p->slave_ep.is_master = false;
    p->termios.c_lflag = ICANON | ECHO | ISIG;
    p->termios.c_iflag = ICRNL;
    p->termios.c_oflag = OPOST | ONLCR;
    p->termios.c_cflag = CS8;
    p->termios.c_cc[VMIN] = 1;
    p->termios.c_cc[VTIME] = 0;
    p->winsz_row = 25;
    p->winsz_col = 80;
    (void)was_used;
}

static inline pty_pair_t* pair_from_node(vfs_node_t* node) {
    pty_endpoint_t* ep = node ? (pty_endpoint_t*)node->internal_data : NULL;
    return ep ? ep->pair : NULL;
}

short pty_poll_node(vfs_node_t* node) {
    pty_pair_t* p = pair_from_node(node);
    if (!p) return 0;
    pty_endpoint_t* ep = (pty_endpoint_t*)node->internal_data;
    short r = POLLOUT;
    if (ep->is_master) {
        if (!ring_empty(p->out_head, p->out_tail)) r |= POLLIN;
    } else {
        if (!ring_empty(p->in_head, p->in_tail)) r |= POLLIN;
    }
    return r;
}

bool pty_is_ptmx(vfs_node_t* node) {
    return node != NULL && node == ptmx_node;
}

vfs_node_t* pty_open_master(void) {
    for (int i = 0; i < MAX_PTYS; i++) {
        pty_pair_t* p = &ptys[i];
        if (!p->used) {
            pty_init_pair(p, i);
            return pty_master_node(p);
        }
    }
    /* All in use: fall back to the first pair. */
    pty_init_pair(&ptys[0], 0);
    return pty_master_node(&ptys[0]);
}

void pty_init(void) {
    memset(ptys, 0, sizeof(ptys));

    pty_master_ops.read = pty_master_read;
    pty_master_ops.write = pty_master_write;
    pty_master_ops.ioctl = pty_master_ioctl;
    pty_slave_ops.read = pty_slave_read;
    pty_slave_ops.write = pty_slave_write;
    pty_slave_ops.ioctl = pty_slave_ioctl;

    vfs_node_t* dev_root = vfs_path_to_node("/dev");

    ptmx_node = vfs_create_node("ptmx", VFS_DEVICE);
    if (ptmx_node) {
        ptmx_node->ops = &ptmx_ops;
        ptmx_node->mode = 0666;
        if (dev_root) vfs_add_child(dev_root, ptmx_node);
    }

    vfs_node_t* pts_dir = vfs_create_node("pts", VFS_DIRECTORY);
    if (pts_dir && dev_root) {
        pts_dir->mode = 0755;
        vfs_add_child(dev_root, pts_dir);
        for (int i = 0; i < MAX_PTYS; i++) {
            pty_pair_t* p = &ptys[i];
            p->index = i;
            p->master_ep.pair = p;
            p->master_ep.is_master = true;
            p->slave_ep.pair = p;
            p->slave_ep.is_master = false;

            vfs_node_t* mn = &pty_master_nodes[i];
            snprintf(mn->name, sizeof(mn->name), "ptm%d", i);
            mn->type = VFS_DEVICE;
            mn->ops = &pty_master_ops;
            mn->internal_data = &p->master_ep;

            vfs_node_t* sn = &pty_slave_nodes[i];
            snprintf(sn->name, sizeof(sn->name), "%d", i);
            sn->type = VFS_DEVICE;
            sn->ops = &pty_slave_ops;
            sn->internal_data = &p->slave_ep;
            sn->mode = 0666;
            vfs_add_child(pts_dir, sn);
        }
    }
}
