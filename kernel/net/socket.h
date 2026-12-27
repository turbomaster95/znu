#ifndef _KERNEL_NET_SOCKET_H
#define _KERNEL_NET_SOCKET_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <sync.h>
#include <page.h>
#include <errno.h>
#include <proc.h>

#define AF_UNSPEC 0
#define AF_UNIX   1
#define AF_INET   2

#define SOCK_STREAM   1
#define SOCK_DGRAM    2
#define SOCK_CLOEXEC  0x80000
#define SOCK_NONBLOCK 0x800

#define SOL_SOCKET 1
#define SO_REUSEADDR 2
#define SO_KEEPALIVE 9

#define SS_FREE           0
#define SS_UNCONNECTED    1
#define SS_CONNECTING     2
#define SS_CONNECTED      3
#define SS_LISTENING      4
#define SS_DISCONNECTING  5

struct socket {
    int domain;
    int type;
    int protocol;
    int state;
    struct socket* peer;
    char path[108];
    bool bound;
    bool listening;

    uint8_t* recv_buf;
    size_t recv_size;
    size_t recv_len;
    size_t recv_pos;
    semaphore_t recv_sem;
    semaphore_t send_sem;
    spinlock_t lock;

    struct socket* accept_head;
    struct socket* accept_tail;
    semaphore_t accept_sem;
};

int sock_create(int domain, int type, int protocol, struct socket** res);
int sock_bind(struct socket* sock, const void* addr, int addrlen);
int sock_listen(struct socket* sock, int backlog);
int sock_accept(struct socket* sock, struct socket** new_sock);
int sock_connect(struct socket* sock, const void* addr, int addrlen);
int sock_recv(struct socket* sock, void* buf, size_t len, int flags);
int sock_send(struct socket* sock, const void* buf, size_t len, int flags);
void sock_release(struct socket* sock);
int sock_poll(struct socket* sock, bool* readable, bool* writable);

/* epoll */
#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define EPOLL_CTL_MOD 3

#define EPOLLIN  0x001
#define EPOLLOUT 0x004
#define EPOLLERR 0x008
#define EPOLLHUP 0x010
#define EPOLLRDHUP 0x2000

struct epoll_event {
    uint32_t events;
    int64_t data;
} __attribute__((packed));

#define MAX_EPOLL_WATCH 64

struct epoll_watch {
    int fd;
    uint32_t events;
    uint64_t data;
    bool active;
};

struct epoll_ctx {
    struct epoll_watch watches[MAX_EPOLL_WATCH];
    int watch_count;
    uint64_t owner_pid;
};

extern struct epoll_ctx* epoll_ctxs[MAX_FILES];

#endif
