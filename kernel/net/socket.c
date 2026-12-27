#include <socket.h>
#include <string.h>
#include <prelude.h>
#include <vfs.h>
#include <znu/uaccess.h>

static struct socket* socket_table[256];
static int socket_count = 0;
static spinlock_t socket_table_lock = SPINLOCK_INIT;

struct epoll_ctx* epoll_ctxs[MAX_FILES];

int sock_create(int domain, int type, int protocol, struct socket** res) {
    (void)protocol;
    /* Strip Linux SOCK_CLOEXEC / SOCK_NONBLOCK flags before validating type */
    int socktype = type & ~(SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (domain != AF_UNIX || (socktype != SOCK_STREAM && socktype != SOCK_DGRAM))
        return -EAFNOSUPPORT;

    struct socket* sock = kzalloc(sizeof(*sock));
    if (!sock) return -ENOMEM;

    sock->domain = domain;
    sock->type = socktype;
    sock->protocol = protocol;
    sock->state = SS_UNCONNECTED;
    semaphore_init(&sock->recv_sem, 0);
    semaphore_init(&sock->send_sem, 0);
    semaphore_init(&sock->accept_sem, 0);
    spinlock_init(&sock->lock);

    sock->recv_size = 4096;
    sock->recv_buf = kmalloc(sock->recv_size);
    if (!sock->recv_buf) {
        kfree(sock);
        return -ENOMEM;
    }

    spinlock_acquire(&socket_table_lock);
    int slot = -1;
    for (int i = 0; i < 256; i++) {
        if (!socket_table[i]) { slot = i; break; }
    }
    if (slot < 0) {
        spinlock_release(&socket_table_lock);
        kfree(sock->recv_buf);
        kfree(sock);
        return -ENFILE;
    }
    socket_table[slot] = sock;
    socket_count++;
    spinlock_release(&socket_table_lock);

    p_debug("net", "socket: created domain=%d type=%d -> table[%d] sock=%p pid=%d", domain, socktype, slot, sock, current_process ? current_process->pid : 0);

    *res = sock;
    return 0;
}

int sock_bind(struct socket* sock, const void* addr, int addrlen) {
    if (!sock || !addr) return -EINVAL;
    if (sock->domain != AF_UNIX) return -EINVAL;
    if (addrlen < 2) return -EINVAL;

    /* Copy sockaddr from user space (takein handles SMAP) */
    char kaddr[128];
    if (addrlen > (int)sizeof(kaddr)) addrlen = sizeof(kaddr);
    if (takein(kaddr, addr, addrlen) < 0) return -EFAULT;

    spinlock_acquire(&sock->lock);
    if (sock->bound) {
        spinlock_release(&sock->lock);
        return -EINVAL;
    }

    /* Copy path from sockaddr_un (stop at first null terminator) */
    const char* path = kaddr + 2; /* skip sa_family */
    int pathlen = addrlen - 2;
    if (pathlen > 107) pathlen = 107;
    size_t actual_len = 0;
    while (actual_len < (size_t)pathlen && path[actual_len] != '\0') actual_len++;
    memcpy(sock->path, path, actual_len);
    sock->path[actual_len] = '\0';
    sock->bound = true;
    spinlock_release(&sock->lock);

    p_debug("net", "bind: path='%s' addrlen=%d pid=%d", sock->path, addrlen, current_process ? current_process->pid : 0);

    /* Create a VFS file node at the socket path, like Linux does.
     * This makes the socket visible in the filesystem (e.g. ls /tmp/.X11-unix/). */
    char abspath[4096];
    if (sock->path[0] == '/') {
        strncpy(abspath, sock->path, sizeof(abspath) - 1);
        abspath[sizeof(abspath) - 1] = '\0';
    } else {
        strncpy(abspath, sock->path, sizeof(abspath) - 1);
        abspath[sizeof(abspath) - 1] = '\0';
    }

    char* last_slash = strrchr(abspath, '/');
    if (last_slash) {
        *last_slash = '\0';
        vfs_node_t* parent = vfs_path_to_node(abspath);
        *last_slash = '/';
        if (parent && parent->type == VFS_DIRECTORY) {
            const char* leaf = last_slash + 1;
            if (!vfs_find_child(parent, leaf)) {
                vfs_node_t* node = vfs_create_node(leaf, VFS_SOCKET);
                if (node) {
                    node->data = (uintptr_t)sock;
                    node->mode = 0666;
                    vfs_add_child(parent, node);
                }
            }
        }
    }

    return 0;
}

int sock_listen(struct socket* sock, int backlog) {
    (void)backlog;
    if (!sock) return -EINVAL;
    if (sock->domain != AF_UNIX) return -EINVAL;
    if (!sock->bound) return -EINVAL;
    if (sock->type != SOCK_STREAM) return -EINVAL;

    spinlock_acquire(&sock->lock);
    sock->listening = true;
    sock->state = SS_LISTENING;
    spinlock_release(&sock->lock);

    p_debug("net", "listen: path='%s' listening=%d state=%d pid=%d", sock->path, sock->listening, sock->state, current_process ? current_process->pid : 0);

    return 0;
}

int sock_accept(struct socket* sock, struct socket** new_sock) {
    if (!sock || !new_sock) return -EINVAL;
    if (!sock->listening) return -EINVAL;

    spinlock_acquire(&sock->lock);
    if (!sock->accept_head) {
        spinlock_release(&sock->lock);
        semaphore_wait(&sock->accept_sem);
        spinlock_acquire(&sock->lock);
        if (!sock->accept_head) {
            spinlock_release(&sock->lock);
            return -EAGAIN;
        }
    }

    struct socket* newsock = sock->accept_head;
    sock->accept_head = newsock->accept_tail ? newsock->accept_tail : NULL;
    /* Simple linked list: accept_head points to first, accept_tail to last */
    if (sock->accept_head == newsock) sock->accept_head = NULL;
    sock->accept_tail = NULL;
    spinlock_release(&sock->lock);

    newsock->state = SS_CONNECTED;
    /* The peer relationship was already established by sock_connect()
     * (newsock->peer = client socket). Don't overwrite it, and don't
     * give the listening socket a peer. */

    *new_sock = newsock;
    return 0;
}

int sock_connect(struct socket* sock, const void* addr, int addrlen) {
    if (!sock || !addr) return -EINVAL;
    if (sock->domain != AF_UNIX) return -EAFNOSUPPORT;
    if (addrlen < 2) return -EINVAL;

    /* Copy sockaddr from user space (takein handles SMAP) */
    char kaddr[128];
    if (addrlen > (int)sizeof(kaddr)) addrlen = sizeof(kaddr);
    if (takein(kaddr, addr, addrlen) < 0) return -EFAULT;

    const char* path = kaddr + 2;
    int pathlen = addrlen - 2;
    if (pathlen > 107) pathlen = 107;

    /* Copy path to a null-terminated buffer for VFS lookup (stop at null terminator) */
    char pathbuf[108];
    size_t actual_len = 0;
    while (actual_len < (size_t)pathlen && path[actual_len] != '\0') actual_len++;
    if (actual_len > 107) actual_len = 107;
    memcpy(pathbuf, path, actual_len);
    pathbuf[actual_len] = '\0';

    p_debug("net", "connect: path='%s' addrlen=%d pid=%d", pathbuf, addrlen, current_process ? current_process->pid : 0);

    /* First try VFS lookup (Linux resolves socket paths through the filesystem) */
    struct socket* target = NULL;
    if (pathbuf[0] == '/') {
        vfs_node_t* node = vfs_path_to_node(pathbuf);
        p_debug("net", "connect: vfs_path_to_node(%s) = %p pid=%d", pathbuf, node, current_process ? current_process->pid : 0);
        if (node && node->type == VFS_SOCKET) {
            struct socket* cand = (struct socket*)node->data;
            p_debug("net", "connect: node type=VFS_SOCKET, cand=%p listening=%d pid=%d", cand, cand ? cand->listening : -1, current_process ? current_process->pid : 0);
            if (cand && cand->listening) target = cand;
        } else if (node) {
            p_debug("net", "connect: node type=%d (not VFS_SOCKET) pid=%d", node->type, current_process ? current_process->pid : 0);
        }
    }

    /* Fall back to in-memory socket table lookup */
    if (!target) {
        p_debug("net", "connect: VFS lookup failed, trying socket table pid=%d", current_process ? current_process->pid : 0);
        spinlock_acquire(&socket_table_lock);
        for (int i = 0; i < 256; i++) {
            if (!socket_table[i]) continue;
            if (socket_table[i]->listening && socket_table[i]->bound) {
                p_debug("net", "connect: table[%d] path='%s' listening=%d bound=%d pid=%d", i, socket_table[i]->path, socket_table[i]->listening, socket_table[i]->bound, current_process ? current_process->pid : 0);
                if (strcmp(socket_table[i]->path, pathbuf) == 0) {
                    target = socket_table[i];
                    break;
                }
            }
        }
        spinlock_release(&socket_table_lock);
    }

    if (!target) {
        p_debug("net", "connect: no target found for path '%s', returning ECONNREFUSED pid=%d", pathbuf, current_process ? current_process->pid : 0);
        spinlock_acquire(&socket_table_lock);
        for (int i = 0; i < 256; i++) {
            if (socket_table[i])
                p_debug("net", "connect: table[%d] path='%s' domain=%d type=%d listening=%d bound=%d state=%d pid=%d",
                    i, socket_table[i]->path, socket_table[i]->domain, socket_table[i]->type,
                    socket_table[i]->listening, socket_table[i]->bound, socket_table[i]->state,
                    current_process ? current_process->pid : 0);
        }
        spinlock_release(&socket_table_lock);
        return -ECONNREFUSED;
    }

    spinlock_acquire(&target->lock);
    if (!target->accept_head) {
        /* Create a new socket for the connection */
        struct socket* newsock = kzalloc(sizeof(*newsock));
        if (!newsock) {
            spinlock_release(&target->lock);
            return -ENOMEM;
        }
        newsock->domain = AF_UNIX;
        newsock->type = SOCK_STREAM;
        newsock->protocol = 0;
        newsock->state = SS_CONNECTED;
        semaphore_init(&newsock->recv_sem, 0);
        semaphore_init(&newsock->send_sem, 0);
        semaphore_init(&newsock->accept_sem, 0);
        spinlock_init(&newsock->lock);
        newsock->recv_size = 4096;
        newsock->recv_buf = kmalloc(newsock->recv_size);
        if (!newsock->recv_buf) {
            kfree(newsock);
            spinlock_release(&target->lock);
            return -ENOMEM;
        }

        target->accept_head = newsock;
        target->accept_tail = newsock;
        spinlock_release(&target->lock);
        semaphore_signal(&target->accept_sem);

        sock->peer = newsock;
        newsock->peer = sock;
        spinlock_acquire(&sock->lock);
        sock->state = SS_CONNECTED;
        spinlock_release(&sock->lock);

        return 0;
    }

    struct socket* newsock = target->accept_head;
    target->accept_head = NULL;
    target->accept_tail = NULL;
    spinlock_release(&target->lock);

    newsock->state = SS_CONNECTED;
    newsock->peer = sock;
    sock->peer = newsock;

    spinlock_acquire(&sock->lock);
    sock->state = SS_CONNECTED;
    spinlock_release(&sock->lock);

    return 0;
}

int sock_recv(struct socket* sock, void* buf, size_t len, int flags) {
    (void)flags;
    if (!sock || !buf) return -EINVAL;
    if (sock->state != SS_CONNECTED && sock->state != SS_LISTENING)
        return -ENOTCONN;

    spinlock_acquire(&sock->lock);
    if (sock->recv_len == 0) {
        spinlock_release(&sock->lock);
        semaphore_wait(&sock->recv_sem);
        spinlock_acquire(&sock->lock);
    }

    size_t n = 0;
    uint8_t* dst = (uint8_t*)buf;
    while (n < len && sock->recv_pos < sock->recv_len) {
        dst[n++] = sock->recv_buf[sock->recv_pos++];
    }
    if (sock->recv_pos >= sock->recv_len) {
        sock->recv_pos = 0;
        sock->recv_len = 0;
    }
    spinlock_release(&sock->lock);

    semaphore_signal(&sock->send_sem);
    return (int)n;
}

int sock_send(struct socket* sock, const void* buf, size_t len, int flags) {
    (void)flags;
    if (!sock || !buf) return -EINVAL;
    if (!sock->peer) return -ENOTCONN;

    struct socket* peer = sock->peer;

    spinlock_acquire(&peer->lock);
    if (peer->recv_len + len > peer->recv_size) {
        spinlock_release(&peer->lock);
        semaphore_wait(&peer->send_sem);
        spinlock_acquire(&peer->lock);
    }

    size_t space = peer->recv_size - peer->recv_len;
    size_t n = len < space ? len : space;
    if (peer->recv_pos + peer->recv_len + n > peer->recv_size) {
        /* Wrap around: memmove to compact */
        memmove(peer->recv_buf, peer->recv_buf + peer->recv_pos, peer->recv_len);
        peer->recv_pos = 0;
    }
    memcpy(peer->recv_buf + peer->recv_pos + peer->recv_len, buf, n);
    peer->recv_len += n;
    spinlock_release(&peer->lock);

    semaphore_signal(&peer->recv_sem);
    return (int)n;
}

void sock_release(struct socket* sock) {
    if (!sock) return;

    p_debug("net", "release: sock=%p path='%s' bound=%d listening=%d state=%d pid=%d",
        sock, sock->path, sock->bound, sock->listening, sock->state, current_process ? current_process->pid : 0);

    spinlock_acquire(&socket_table_lock);
    for (int i = 0; i < 256; i++) {
        if (socket_table[i] == sock) {
            socket_table[i] = NULL;
            socket_count--;
            break;
        }
    }
    spinlock_release(&socket_table_lock);

    if (sock->peer) {
        struct socket* peer = sock->peer;
        spinlock_acquire(&peer->lock);
        peer->peer = NULL;
        spinlock_release(&peer->lock);
    }

    /* Unlink the VFS socket node if this was a bound socket (like Linux unlinks on close) */
    if (sock->bound && sock->path[0]) {
        char abspath[4096];
        if (sock->path[0] == '/') {
            strncpy(abspath, sock->path, sizeof(abspath) - 1);
            abspath[sizeof(abspath) - 1] = '\0';
            char* last_slash = strrchr(abspath, '/');
            if (last_slash) {
                *last_slash = '\0';
                vfs_node_t* parent = vfs_path_to_node(abspath);
                *last_slash = '/';
                if (parent) {
                    vfs_unlink_node(parent, last_slash + 1, false);
                }
            }
        }
    }

    if (sock->recv_buf) kfree(sock->recv_buf);
    kfree(sock);
}

int sock_poll(struct socket* sock, bool* readable, bool* writable) {
    if (!sock || !readable || !writable) return -EINVAL;

    *readable = false;
    *writable = false;

    spinlock_acquire(&sock->lock);
    if (sock->state == SS_LISTENING) {
        if (sock->accept_head) *readable = true;
    } else if (sock->state == SS_CONNECTED) {
        if (sock->recv_len > 0) *readable = true;
        if (sock->peer && sock->peer->recv_len < sock->peer->recv_size)
            *writable = true;
    }
    spinlock_release(&sock->lock);

    return 0;
}
