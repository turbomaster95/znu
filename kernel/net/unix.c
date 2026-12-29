#include <socket.h>
#include <string.h>
#include <prelude.h>
#include <vfs.h>
#include <fcntl.h>
#include <znu/uaccess.h>
#include <ipc.h>

#define UNIX_BUF_SIZE 65536

extern void wake_chan(void* ch);

static struct sock* unix_sk_alloc(void) {
    struct sock* sk = kzalloc(sizeof(*sk));
    if (!sk) return NULL;
    sk->family = AF_UNIX;
    spinlock_init(&sk->lock);
    sk->buf_size = UNIX_BUF_SIZE;
    sk->buf = kmalloc(sk->buf_size);
    if (!sk->buf) {
        kfree(sk);
        return NULL;
    }
    return sk;
}

static void unix_sk_free(struct sock* sk) {
    if (!sk) return;
    if (sk->buf) kfree(sk->buf);
    kfree(sk);
}

static int unix_release(struct socket* sock) {
    struct sock* sk = sock->sk;
    if (!sk) return 0;

    spinlock_acquire(&sk->lock);
    struct sock* peer = sk->peer;
    sk->peer = NULL;
    spinlock_release(&sk->lock);

    if (peer) {
        spinlock_acquire(&peer->lock);
        peer->eof = 1;
        if (peer->peer == sk) peer->peer = NULL;
        spinlock_release(&peer->lock);
        wake_chan(peer);
        wake_chan(peer->socket);
    }

    if (sk->listening) {
        struct sock* p = sk->pending_head;
        while (p) {
            struct sock* next = p->pending_next;
            spinlock_acquire(&p->lock);
            struct sock* pp = p->peer;
            p->peer = NULL;
            p->eof = 1;
            spinlock_release(&p->lock);
            if (pp) {
                spinlock_acquire(&pp->lock);
                pp->eof = 1;
                if (pp->peer == p) pp->peer = NULL;
                spinlock_release(&pp->lock);
                wake_chan(pp);
                wake_chan(pp->socket);
            }
            unix_sk_free(p);
            p = next;
        }
    }

    if (sk->bound && sk->path[0] == '/') {
        char dirpath[4096];
        strncpy(dirpath, sk->path, sizeof(dirpath) - 1);
        dirpath[sizeof(dirpath) - 1] = '\0';
        char* slash = strrchr(dirpath, '/');
        if (slash && slash != dirpath) {
            const char* leaf = slash + 1;
            *slash = '\0';
            vfs_node_t* parent = vfs_path_to_node(dirpath);
            if (parent) vfs_unlink_node(parent, leaf, false);
        } else if (slash == dirpath) {
            vfs_node_t* parent = vfs_path_to_node("/");
            if (parent) vfs_unlink_node(parent, slash + 1, false);
        }
    }

    wake_chan(sk);
    unix_sk_free(sk);
    sock->sk = NULL;
    return 0;
}

static int unix_autobind(struct socket* sock) {
    static volatile uint64_t counter = 0;
    struct sock* sk = sock->sk;
    uint64_t n = __sync_add_and_fetch(&counter, 1);
    int len = 0;
    sk->path[len++] = '\0';
    memcpy(sk->path + len, "znu", 3);
    len += 3;
    char digits[20];
    int nd = 0;
    uint64_t v = n;
    do { digits[nd++] = '0' + (v % 10); v /= 10; } while (v);
    for (int i = nd - 1; i >= 0; i--) sk->path[len++] = digits[i];
    sk->bound = 2;
    return 0;
}

static int unix_bind(struct socket* sock, const struct sockaddr* addr, int addrlen) {
    struct sock* sk = sock->sk;
    if (addrlen < (int)sizeof(uint16_t)) return -EINVAL;
    if (addr->sa_family != AF_UNIX) return -EINVAL;

    spinlock_acquire(&sk->lock);
    if (sk->bound) {
        spinlock_release(&sk->lock);
        return -EINVAL;
    }
    spinlock_release(&sk->lock);

    const struct sockaddr_un* un = (const struct sockaddr_un*)addr;
    int pathlen = addrlen - (int)sizeof(uint16_t);
    if (pathlen <= 0) return -EINVAL;
    if (pathlen > 108) return -ENAMETOOLONG;

    int abstract = un->sun_path[0] == '\0';
    int len = 0;
    if (abstract) {
        len = pathlen;
    } else {
        while (len < pathlen && un->sun_path[len] != '\0') len++;

    }

    if (!abstract) {
        vfs_node_t* node = vfs_path_to_node(un->sun_path);
        if (node) return -EADDRINUSE;

        char dirpath[4096];
        if (strlen(un->sun_path) >= sizeof(dirpath)) return -ENAMETOOLONG;
        strcpy(dirpath, un->sun_path);
        char* slash = strrchr(dirpath, '/');
        vfs_node_t* parent = NULL;
        const char* leaf = un->sun_path;
        if (slash) {
            leaf = slash + 1;
            *slash = '\0';
            parent = vfs_path_to_node(dirpath[0] ? dirpath : "/");
        } else {
            parent = vfs_path_to_node("/");
        }
        if (!parent || parent->type != VFS_DIRECTORY) return -ENOENT;
        if (!*leaf) return -EINVAL;

        vfs_node_t* snode = vfs_create_node(leaf, VFS_SOCKET);
        if (!snode) return -ENOMEM;
        snode->data = (uintptr_t)sk;
        snode->mode = 0777;
        vfs_add_child(parent, snode);
    }

    spinlock_acquire(&sk->lock);
    memcpy(sk->path, un->sun_path, len);
    if (!abstract) sk->path[len] = '\0';
    sk->bound = abstract ? 2 : 1;
    spinlock_release(&sk->lock);
    return 0;
}

static struct sock* unix_find_listener(const struct sockaddr_un* un, int pathlen) {
    if (un->sun_path[0] == '/') {
        char pathbuf[109];
        int len = 0;
        while (len < pathlen && un->sun_path[len]) len++;
        if (len > 108) return NULL;
        memcpy(pathbuf, un->sun_path, len);
        pathbuf[len] = '\0';
        vfs_node_t* node = vfs_path_to_node(pathbuf);
        if (!node || node->type != VFS_SOCKET) return NULL;
        struct sock* sk = (struct sock*)node->data;
        if (sk && sk->listening) return sk;
        return NULL;
    }
    return NULL;
}

static int unix_listen(struct socket* sock, int backlog) {
    struct sock* sk = sock->sk;
    if (sock->type != SOCK_STREAM) return -EOPNOTSUPP;
    if (!sk->bound) return -EINVAL;
    spinlock_acquire(&sk->lock);
    sk->listening = 1;
    sk->backlog_max = backlog < 1 ? 1 : backlog;
    sock->state = SS_LISTENING;
    spinlock_release(&sk->lock);
    return 0;
}

static int unix_accept(struct socket* sock, struct socket* newsock, int flags) {
    struct sock* sk = sock->sk;
    if (sock->type != SOCK_STREAM) return -EOPNOTSUPP;
    if (!sk->listening) return -EINVAL;

    for (;;) {
        spinlock_acquire(&sk->lock);
        struct sock* pend = sk->pending_head;
        if (pend) {
            sk->pending_head = pend->pending_next;
            if (!sk->pending_head) sk->pending_tail = NULL;
            sk->pending_count--;
            pend->pending_next = NULL;
            spinlock_release(&sk->lock);
            newsock->sk = pend;
            newsock->ops = sock->ops;
            newsock->type = sock->type;
            newsock->state = SS_CONNECTED;
            pend->socket = newsock;
            return 0;
        }
        spinlock_release(&sk->lock);

        if (flags & O_NONBLOCK) return -EAGAIN;
        sock_block_on(sk);
    }
}

static int unix_connect(struct socket* sock, const struct sockaddr* addr, int addrlen, int flags) {
    (void)flags;
    struct sock* sk = sock->sk;
    if (addrlen < (int)sizeof(uint16_t) + 1) return -EINVAL;
    if (addr->sa_family != AF_UNIX) return -EINVAL;

    const struct sockaddr_un* un = (const struct sockaddr_un*)addr;
    int pathlen = addrlen - (int)sizeof(uint16_t);
    if (pathlen > 108) pathlen = 108;

    struct sock* listener = unix_find_listener(un, pathlen);
    if (!listener) return -ECONNREFUSED;

    struct sock* server = unix_sk_alloc();
    if (!server) return -ENOMEM;

    spinlock_acquire(&listener->lock);
    if (!listener->listening || listener->pending_count >= listener->backlog_max) {
        spinlock_release(&listener->lock);
        unix_sk_free(server);
        return -ECONNREFUSED;
    }
    if (!sk->bound) unix_autobind(sock);

    server->peer = sk;
    sk->peer = server;

    server->pending_next = NULL;
    if (listener->pending_tail)
        listener->pending_tail->pending_next = server;
    else
        listener->pending_head = server;
    listener->pending_tail = server;
    listener->pending_count++;
    spinlock_release(&listener->lock);

    sock->state = SS_CONNECTED;
    wake_chan(listener);
    wake_chan(listener->socket);
    return 0;
}

static int unix_shutdown(struct socket* sock, int how) {
    struct sock* sk = sock->sk;
    if (how < SHUT_RD || how > SHUT_RDWR) return -EINVAL;
    int bits = (how == SHUT_RDWR) ? (RCV_SHUTDOWN | SEND_SHUTDOWN)
             : (how == SHUT_RD) ? RCV_SHUTDOWN : SEND_SHUTDOWN;

    spinlock_acquire(&sk->lock);
    sk->shutdown |= bits;
    struct sock* peer = sk->peer;
    if ((bits & SEND_SHUTDOWN) && peer) {
        spinlock_acquire(&peer->lock);
        peer->eof = 1;
        spinlock_release(&peer->lock);
    }
    spinlock_release(&sk->lock);

    if ((bits & SEND_SHUTDOWN) && peer) {
        wake_chan(peer);
        wake_chan(peer->socket);
    }
    wake_chan(sk);
    return 0;
}

static size_t unix_ring_write(struct sock* sk, const uint8_t* src, size_t n) {
    size_t written = 0;
    while (written < n && sk->len < sk->buf_size) {
        size_t tailpos = (sk->pos + sk->len) % sk->buf_size;
        size_t chunk = sk->buf_size - tailpos;
        size_t space = sk->buf_size - sk->len;
        if (chunk > space) chunk = space;
        if (chunk > n - written) chunk = n - written;
        memcpy(sk->buf + tailpos, src + written, chunk);
        sk->len += chunk;
        written += chunk;
    }
    return written;
}

static size_t unix_ring_read(struct sock* sk, uint8_t* dst, size_t n) {
    size_t read = 0;
    while (read < n && sk->len > 0) {
        size_t chunk = sk->buf_size - sk->pos;
        if (chunk > sk->len) chunk = sk->len;
        if (chunk > n - read) chunk = n - read;
        memcpy(dst + read, sk->buf + sk->pos, chunk);
        sk->pos = (sk->pos + chunk) % sk->buf_size;
        sk->len -= chunk;
        read += chunk;
    }
    return read;
}

static size_t unix_ring_read_user(struct sock* sk, uint64_t udst, size_t n, bool peek, int* fault) {
    size_t read = 0;
    size_t pos = sk->pos;
    size_t len = sk->len;
    while (read < n && len > 0) {
        size_t chunk = sk->buf_size - pos;
        if (chunk > len) chunk = len;
        if (chunk > n - read) chunk = n - read;
        if (takeout((void*)(udst + read), sk->buf + pos, chunk) < 0) {
            *fault = 1;
            break;
        }
        pos = (pos + chunk) % sk->buf_size;
        len -= chunk;
        read += chunk;
    }
    if (!peek) {
        sk->pos = pos;
        sk->len = len;
    }
    return read;
}

static int unix_stream_sendmsg(struct socket* sock, struct msghdr* msg, size_t total) {
    struct sock* sk = sock->sk;
    bool nonblock = msg->msg_flags & MSG_DONTWAIT;

    if (sk->shutdown & SEND_SHUTDOWN) goto epipe;

    spinlock_acquire(&sk->lock);
    struct sock* peer = sk->peer;
    spinlock_release(&sk->lock);
    if (!peer) {
        if (sk->eof) goto epipe;
        return -ENOTCONN;
    }

    size_t sent = 0;
    const struct iovec* iovtab = (const struct iovec*)msg->msg_iov;
    for (size_t i = 0; i < msg->msg_iovlen; i++) {
        struct iovec iov = iovtab[i];
        size_t off = 0;
        while (off < iov.iov_len) {
            spinlock_acquire(&peer->lock);
            if (peer->eof || peer->shutdown & RCV_SHUTDOWN) {
                spinlock_release(&peer->lock);
                if (!sent) goto epipe;
                return (int)sent;
            }
            size_t space = peer->buf_size - peer->len;
            spinlock_release(&peer->lock);

            if (!space) {
                if (sent) return (int)sent;
                if (nonblock) return -EAGAIN;
                sock_block_on(peer);
                continue;
            }

            uint8_t kbuf[4096];
            size_t chunk = iov.iov_len - off;
            if (chunk > sizeof(kbuf)) chunk = sizeof(kbuf);
            if (chunk > space) chunk = space;
            if (takein(kbuf, (const void*)(iov.iov_base + off), chunk) < 0)
                return sent ? (int)sent : -EFAULT;

            spinlock_acquire(&peer->lock);
            size_t n = unix_ring_write(peer, kbuf, chunk);
            spinlock_release(&peer->lock);
            wake_chan(peer);
            wake_chan(peer->socket);

            off += n;
            sent += n;
        }
    }
    (void)total;
    return (int)sent;

epipe:
    if (!(msg->msg_flags & MSG_NOSIGNAL) && current_process) {
        extern long sys_kill(int pid, int sig);
        sys_kill((int)current_process->pid, SIGPIPE);
    }
    return -EPIPE;
}

static int unix_stream_recvmsg(struct socket* sock, struct msghdr* msg, size_t total, int flags) {
    (void)total;
    struct sock* sk = sock->sk;
    bool nonblock = flags & MSG_DONTWAIT;
    bool peek = flags & MSG_PEEK;

    for (;;) {
        spinlock_acquire(&sk->lock);
        if (sk->len > 0) break;
        if (sk->eof) {
            spinlock_release(&sk->lock);
            return 0;
        }
        if (!sk->peer) {
            if (sk->eof) {
                spinlock_release(&sk->lock);
                return 0;
            }
            spinlock_release(&sk->lock);
            return -ENOTCONN;
        }
        spinlock_release(&sk->lock);

        if (nonblock) return -EAGAIN;
        sock_block_on(sk);
    }

    size_t done = 0;
    int fault = 0;
    const struct iovec* iovtab = (const struct iovec*)msg->msg_iov;
    for (size_t i = 0; i < msg->msg_iovlen && !fault; i++) {
        struct iovec iov = iovtab[i];
        if (!iov.iov_len) continue;
        size_t n = unix_ring_read_user(sk, iov.iov_base, iov.iov_len, peek, &fault);
        done += n;
        if (n < iov.iov_len) break;
    }
    spinlock_release(&sk->lock);

    if (done && !peek) {
        spinlock_acquire(&sk->lock);
        struct sock* peer = sk->peer;
        spinlock_release(&sk->lock);
        if (peer) {
            wake_chan(peer);
            wake_chan(peer->socket);
        }
    }

    if (fault && !done) return -EFAULT;
    return (int)done;
}

static unsigned int unix_poll(struct socket* sock) {
    struct sock* sk = sock->sk;
    unsigned int mask = 0;
    if (!sk) return EPOLLHUP;

    spinlock_acquire(&sk->lock);
    if (sk->listening) {
        if (sk->pending_head) mask |= EPOLLIN;
    } else {
        if (sk->len > 0) mask |= EPOLLIN;
        if (sk->eof && sk->len == 0) mask |= EPOLLIN | EPOLLHUP | EPOLLRDHUP;
        if (!(sk->shutdown & SEND_SHUTDOWN)) {
            struct sock* peer = sk->peer;
            if (peer && !peer->eof && peer->len < peer->buf_size)
                mask |= EPOLLOUT;
        }
    }
    spinlock_release(&sk->lock);
    return mask;
}

static int unix_getname(struct socket* sock, struct sockaddr* addr, int* addrlen, int peer) {
    struct sock* sk = sock->sk;
    struct sock* which = peer ? sk->peer : sk;
    if (!which) return -ENOTCONN;
    if (!which->bound && !peer) {
        addr->sa_family = AF_UNIX;
        *addrlen = (int)sizeof(uint16_t);
        return 0;
    }
    struct sockaddr_un* un = (struct sockaddr_un*)addr;
    un->sun_family = AF_UNIX;
    memset(un->sun_path, 0, sizeof(un->sun_path));
    memcpy(un->sun_path, which->path, sizeof(un->sun_path));
    int len = sizeof(uint16_t) + (int)strlen(which->path) + 1;
    if (which->path[0] == '\0' && which->bound == 2) {
        len = sizeof(uint16_t) + 8;
    }
    *addrlen = len;
    return 0;
}

static int unix_setsockopt(struct socket* sock, int level, int optname, const void* optval, unsigned int optlen) {
    (void)sock; (void)level; (void)optname; (void)optval; (void)optlen;
    return 0;
}

static int unix_getsockopt(struct socket* sock, int level, int optname, void* optval, unsigned int* optlen) {
    if (level != SOL_SOCKET) return -EOPNOTSUPP;
    switch (optname) {
        case SO_TYPE:
            if (*optlen < sizeof(int)) return -EINVAL;
            *(int*)optval = sock->type;
            *optlen = sizeof(int);
            return 0;
        case SO_ERROR:
            if (*optlen < sizeof(int)) return -EINVAL;
            *(int*)optval = sock->sk ? sock->sk->error : 0;
            if (sock->sk) sock->sk->error = 0;
            *optlen = sizeof(int);
            return 0;
        case SO_ACCEPTCONN:
            if (*optlen < sizeof(int)) return -EINVAL;
            *(int*)optval = sock->sk ? sock->sk->listening : 0;
            *optlen = sizeof(int);
            return 0;
        case SO_SNDBUF:
        case SO_RCVBUF:
            if (*optlen < sizeof(int)) return -EINVAL;
            *(int*)optval = (int)UNIX_BUF_SIZE;
            *optlen = sizeof(int);
            return 0;
        default:
            if (*optlen >= sizeof(int)) {
                *(int*)optval = 0;
                *optlen = sizeof(int);
            }
            return 0;
    }
}

static const struct proto_ops unix_stream_ops = {
    .family = AF_UNIX,
    .release = unix_release,
    .bind = unix_bind,
    .connect = unix_connect,
    .listen = unix_listen,
    .accept = unix_accept,
    .sendmsg = unix_stream_sendmsg,
    .recvmsg = unix_stream_recvmsg,
    .setsockopt = unix_setsockopt,
    .getsockopt = unix_getsockopt,
    .shutdown = unix_shutdown,
    .poll = unix_poll,
    .getname = unix_getname,
};

int unix_create(int type, struct socket** res) {
    if (type != SOCK_STREAM) return -EOPNOTSUPP;

    struct socket* sock = kzalloc(sizeof(*sock));
    if (!sock) return -ENOMEM;
    struct sock* sk = unix_sk_alloc();
    if (!sk) {
        kfree(sock);
        return -ENOMEM;
    }
    sock->type = type;
    sock->state = SS_UNCONNECTED;
    sock->refcount = 1;
    sock->ops = &unix_stream_ops;
    sock->sk = sk;
    sk->socket = sock;
    *res = sock;
    return 0;
}
