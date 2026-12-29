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

#define PF_UNIX AF_UNIX
#define PF_INET AF_INET

#define SOCK_STREAM   1
#define SOCK_DGRAM    2
#define SOCK_CLOEXEC  0x80000
#define SOCK_NONBLOCK 0x800

#define SOL_SOCKET 1

#define SO_DEBUG       1
#define SO_REUSEADDR   2
#define SO_TYPE        3
#define SO_ERROR       4
#define SO_DONTROUTE   5
#define SO_BROADCAST   6
#define SO_SNDBUF      7
#define SO_RCVBUF      8
#define SO_KEEPALIVE   9
#define SO_OOBINLINE   10
#define SO_NO_CHECK    11
#define SO_PRIORITY    12
#define SO_LINGER      13
#define SO_BSDCOMPAT   14
#define SO_REUSEPORT   15
#define SO_PASSCRED    16
#define SO_PEERCRED    17
#define SO_RCVLOWAT    18
#define SO_SNDLOWAT    19
#define SO_RCVTIMEO    20
#define SO_SNDTIMEO    21
#define SO_ACCEPTCONN  30

#define SHUT_RD   0
#define SHUT_WR   1
#define SHUT_RDWR 2

#define RCV_SHUTDOWN    1
#define SEND_SHUTDOWN   2

#define MSG_OOB         0x01
#define MSG_PEEK        0x02
#define MSG_DONTROUTE   0x04
#define MSG_DONTWAIT    0x40
#define MSG_WAITALL     0x100
#define MSG_NOSIGNAL    0x4000

#define SS_FREE           0
#define SS_UNCONNECTED    1
#define SS_CONNECTING     2
#define SS_CONNECTED      3
#define SS_LISTENING      4
#define SS_DISCONNECTING  5

typedef uint32_t socklen_t;

struct sockaddr {
    uint16_t sa_family;
    char sa_data[14];
};

struct sockaddr_un {
    uint16_t sun_family;
    char sun_path[108];
};

struct iovec {
    uint64_t iov_base;
    uint64_t iov_len;
};

struct msghdr {
    uint64_t msg_name;
    uint32_t msg_namelen;
    uint32_t _pad0;
    uint64_t msg_iov;
    uint32_t msg_iovlen;
    uint32_t _pad1;
    uint64_t msg_control;
    uint32_t msg_controllen;
    uint32_t _pad2;
    uint32_t msg_flags;
    uint32_t _pad3;
};

struct socket;

struct proto_ops {
    int family;
    int (*release)(struct socket* sock);
    int (*bind)(struct socket* sock, const struct sockaddr* addr, int addrlen);
    int (*connect)(struct socket* sock, const struct sockaddr* addr, int addrlen, int flags);
    int (*listen)(struct socket* sock, int backlog);
    int (*accept)(struct socket* sock, struct socket* newsock, int flags);
    int (*sendmsg)(struct socket* sock, struct msghdr* msg, size_t total);
    int (*recvmsg)(struct socket* sock, struct msghdr* msg, size_t total, int flags);
    int (*setsockopt)(struct socket* sock, int level, int optname, const void* optval, unsigned int optlen);
    int (*getsockopt)(struct socket* sock, int level, int optname, void* optval, unsigned int* optlen);
    int (*shutdown)(struct socket* sock, int how);
    unsigned int (*poll)(struct socket* sock);
    int (*getname)(struct socket* sock, struct sockaddr* addr, int* addrlen, int peer);
};

struct socket {
    int state;
    int type;
    int refcount;
    const struct proto_ops* ops;
    struct sock* sk;
};

struct sock {
    int family;
    struct socket* socket;
    int shutdown;
    int error;
    spinlock_t lock;

    char path[108];
    int bound;

    struct sock* peer;

    uint8_t* buf;
    size_t buf_size;
    size_t len;
    size_t pos;
    int eof;

    int listening;
    int backlog_max;
    struct sock* pending_head;
    struct sock* pending_tail;
    struct sock* pending_next;
    int pending_count;
};

int sock_create(int domain, int type, int protocol, struct socket** res);
void sock_hold(struct socket* sock);
int sock_release(struct socket* sock);
int sock_bind(struct socket* sock, const struct sockaddr* addr, int addrlen);
int sock_listen(struct socket* sock, int backlog);
int sock_accept(struct socket* sock, struct socket** res, int flags);
int sock_connect(struct socket* sock, const struct sockaddr* addr, int addrlen, int flags);
int sock_shutdown(struct socket* sock, int how);
int sock_sendmsg(struct socket* sock, struct msghdr* msg, size_t total);
int sock_recvmsg(struct socket* sock, struct msghdr* msg, size_t total, int flags);
unsigned int sock_poll(struct socket* sock);

int unix_create(int type, struct socket** res);

void sock_block_on(void* chan);
long sock_io(struct socket* sock, void* buf, size_t len, bool write, bool nonblock);

long sys_sock_socket(int domain, int type, int protocol);
long sys_sock_bind(int fd, const void* addr, int addrlen);
long sys_sock_listen(int fd, int backlog);
long sys_sock_accept(int fd, void* addr, void* addrlen, int flags);
long sys_sock_connect(int fd, const void* addr, int addrlen);
long sys_sock_sendto(int fd, const void* buf, size_t len, int flags, const void* addr, int addrlen);
long sys_sock_recvfrom(int fd, void* buf, size_t len, int flags, void* addr, void* addrlen);
long sys_sock_sendmsg(int fd, const void* msg, int flags);
long sys_sock_recvmsg(int fd, void* msg, int flags);
long sys_sock_shutdown(int fd, int how);
long sys_sock_setsockopt(int fd, int level, int optname, const void* optval, unsigned int optlen);
long sys_sock_getsockopt(int fd, int level, int optname, void* optval, void* optlen);
long sys_sock_getsockname(int fd, void* addr, void* addrlen);
long sys_sock_getpeername(int fd, void* addr, void* addrlen);
long sys_sock_socketpair(int domain, int type, int protocol, void* sv);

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
