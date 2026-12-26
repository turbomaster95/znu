#include <socket.h>
#include <string.h>
#include <prelude.h>

static struct socket* socket_table[256];
static int socket_count = 0;
static spinlock_t socket_table_lock = SPINLOCK_INIT;

struct epoll_ctx* epoll_ctxs[MAX_FILES];

int sock_create(int domain, int type, int protocol, struct socket** res) {
    (void)protocol;
    if (domain != AF_UNIX || (type != SOCK_STREAM && type != SOCK_DGRAM))
        return -EAFNOSUPPORT;

    struct socket* sock = kzalloc(sizeof(*sock));
    if (!sock) return -ENOMEM;

    sock->domain = domain;
    sock->type = type;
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

    *res = sock;
    return 0;
}

int sock_bind(struct socket* sock, const void* addr, int addrlen) {
    if (!sock || !addr) return -EINVAL;
    if (sock->domain != AF_UNIX) return -EINVAL;
    if (addrlen < 2) return -EINVAL;

    spinlock_acquire(&sock->lock);
    if (sock->bound) {
        spinlock_release(&sock->lock);
        return -EINVAL;
    }

    /* Copy path from sockaddr_un */
    const char* path = (const char*)addr + 2; /* skip sa_family */
    int pathlen = addrlen - 2;
    if (pathlen > 107) pathlen = 107;
    memcpy(sock->path, path, pathlen);
    sock->path[pathlen] = '\0';
    sock->bound = true;
    spinlock_release(&sock->lock);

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
    newsock->peer = sock;
    sock->peer = newsock;

    *new_sock = newsock;
    return 0;
}

int sock_connect(struct socket* sock, const void* addr, int addrlen) {
    if (!sock || !addr) return -EINVAL;
    if (sock->domain != AF_UNIX) return -EAFNOSUPPORT;
    if (addrlen < 2) return -EINVAL;

    const char* path = (const char*)addr + 2;
    int pathlen = addrlen - 2;
    if (pathlen > 107) pathlen = 107;

    /* Find listening socket at this path */
    spinlock_acquire(&socket_table_lock);
    struct socket* target = NULL;
    for (int i = 0; i < 256; i++) {
        if (!socket_table[i]) continue;
        if (socket_table[i]->listening && socket_table[i]->bound &&
            strcmp(socket_table[i]->path, path) == 0) {
            target = socket_table[i];
            break;
        }
    }
    spinlock_release(&socket_table_lock);

    if (!target) return -ECONNREFUSED;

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
