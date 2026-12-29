#include <socket.h>
#include <string.h>
#include <prelude.h>
#include <vfs.h>
#include <fcntl.h>
#include <znu/uaccess.h>
#include <kernel/arch-fulfills.h>

#ifndef FD_CLOEXEC
#define FD_CLOEXEC 1
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0x80000
#endif

struct epoll_ctx* epoll_ctxs[MAX_FILES];

void sock_block_on(void* chan) {
    if (!current_process) return;
    current_process->wait_reason = WAIT_IPC;
    current_process->wait_channel = chan;
    current_process->wait_pid = -1;
    current_process->state = TASK_WAITING;
    arch_enable_interrupts();
    arch_ret_halt();
    arch_disable_interrupts();
    if (!current_process) return;
    current_process->wait_reason = WAIT_NONE;
    current_process->wait_channel = NULL;
}

int sock_create(int domain, int type, int protocol, struct socket** res) {
    (void)protocol;
    int socktype = type & 0xF;

    switch (domain) {
        case AF_UNIX:
            return unix_create(socktype, res);
        default:
            return -EAFNOSUPPORT;
    }
}

void sock_hold(struct socket* sock) {
    if (sock)
        sock->refcount++;
}

int sock_release(struct socket* sock) {
    if (!sock) return 0;
    if (--sock->refcount > 0)
        return 0;
    int ret = 0;
    if (sock->ops && sock->ops->release)
        ret = sock->ops->release(sock);
    sock->state = SS_FREE;
    kfree(sock);
    return ret;
}

int sock_bind(struct socket* sock, const struct sockaddr* addr, int addrlen) {
    if (!sock->ops->bind) return -EOPNOTSUPP;
    return sock->ops->bind(sock, addr, addrlen);
}

int sock_listen(struct socket* sock, int backlog) {
    if (!sock->ops->listen) return -EOPNOTSUPP;
    return sock->ops->listen(sock, backlog);
}

int sock_accept(struct socket* sock, struct socket** res, int flags) {
    if (!sock->ops->accept) return -EOPNOTSUPP;
    struct socket* newsock = kzalloc(sizeof(*newsock));
    if (!newsock) return -ENOMEM;
    newsock->refcount = 1;
    newsock->type = sock->type;
    newsock->state = SS_UNCONNECTED;
    int ret = sock->ops->accept(sock, newsock, flags);
    if (ret < 0) {
        kfree(newsock);
        return ret;
    }
    *res = newsock;
    return 0;
}

int sock_connect(struct socket* sock, const struct sockaddr* addr, int addrlen, int flags) {
    if (!sock->ops->connect) return -EOPNOTSUPP;
    return sock->ops->connect(sock, addr, addrlen, flags);
}

int sock_shutdown(struct socket* sock, int how) {
    if (!sock->ops->shutdown) return -EOPNOTSUPP;
    return sock->ops->shutdown(sock, how);
}

int sock_sendmsg(struct socket* sock, struct msghdr* msg, size_t total) {
    if (!sock->ops->sendmsg) return -EOPNOTSUPP;
    return sock->ops->sendmsg(sock, msg, total);
}

int sock_recvmsg(struct socket* sock, struct msghdr* msg, size_t total, int flags) {
    if (!sock->ops->recvmsg) return -EOPNOTSUPP;
    return sock->ops->recvmsg(sock, msg, total, flags);
}

unsigned int sock_poll(struct socket* sock) {
    if (!sock->ops || !sock->ops->poll) return EPOLLERR;
    return sock->ops->poll(sock);
}

long sock_io(struct socket* sock, void* buf, size_t len, bool write, bool nonblock) {
    struct iovec iov = { (uint64_t)buf, len };
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = (uint64_t)&iov;
    msg.msg_iovlen = 1;

    int flags = nonblock ? MSG_DONTWAIT : 0;
    msg.msg_flags = flags;
    return write ? sock_sendmsg(sock, &msg, len) : sock_recvmsg(sock, &msg, len, flags);
}

static vfs_file_t* sock_file_lookup(int fd) {
    if (!current_process || fd < 0 || fd >= MAX_FILES) return NULL;
    vfs_file_t* file = current_process->files[fd];
    if (!file || !file->socket) return NULL;
    return file;
}

static int sock_alloc_fd(struct socket* sock, int flags) {
    int fd = -1;
    for (int i = 0; i < MAX_FILES; i++) {
        if (!current_process->files[i]) { fd = i; break; }
    }
    if (fd < 0) return -EMFILE;
    vfs_file_t* file = kzalloc(sizeof(*file));
    if (!file) return -ENOMEM;
    file->flags = O_RDWR;
    if (flags & O_NONBLOCK) file->flags |= O_NONBLOCK;
    if (flags & O_CLOEXEC) file->fd_flags = FD_CLOEXEC;
    file->socket = sock;
    current_process->files[fd] = file;
    return fd;
}

long sys_sock_socket(int domain, int type, int protocol) {
    if (!current_process) return -ESRCH;
    int typeflags = type & ~(SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (typeflags != SOCK_STREAM && typeflags != SOCK_DGRAM)
        return -EINVAL;

    struct socket* sock = NULL;
    int ret = sock_create(domain, type, protocol, &sock);
    if (ret < 0) return ret;

    int flags = 0;
    if (type & SOCK_CLOEXEC) flags |= O_CLOEXEC;
    if (type & SOCK_NONBLOCK) flags |= O_NONBLOCK;

    int fd = sock_alloc_fd(sock, flags);
    if (fd < 0) {
        sock_release(sock);
        return fd;
    }
    return fd;
}

long sys_sock_bind(int fd, const void* uaddr, int addrlen) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    if (!uaddr || addrlen < 2 || addrlen > 128) return -EINVAL;

    char kaddr[128];
    if (takein(kaddr, uaddr, addrlen) < 0) return -EFAULT;
    return sock_bind(file->socket, (const struct sockaddr*)kaddr, addrlen);
}

long sys_sock_listen(int fd, int backlog) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    return sock_listen(file->socket, backlog);
}

long sys_sock_accept(int fd, void* uaddr, void* uaddrlen, int flags) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    if (flags & ~(O_CLOEXEC | O_NONBLOCK)) return -EINVAL;

    int nonblock = file->flags & O_NONBLOCK;
    struct socket* newsock = NULL;
    int ret = sock_accept(file->socket, &newsock, nonblock);
    if (ret < 0) return ret;

    int nfd = sock_alloc_fd(newsock, flags);
    if (nfd < 0) {
        sock_release(newsock);
        return nfd;
    }

    if (uaddr && uaddrlen && newsock->ops->getname) {
        char kaddr[128];
        memset(kaddr, 0, sizeof(kaddr));
        int klen = sizeof(kaddr);
        if (newsock->ops->getname(newsock, (struct sockaddr*)kaddr, &klen, 1) == 0) {
            uint32_t ulen = 0;
            if (takein(&ulen, uaddrlen, sizeof(ulen)) == 0) {
                uint32_t copy = ulen < (uint32_t)klen ? ulen : (uint32_t)klen;
                if (copy) takeout(uaddr, kaddr, copy);
                takeout(uaddrlen, &klen, sizeof(uint32_t));
            }
        }
    }
    return nfd;
}

long sys_sock_connect(int fd, const void* uaddr, int addrlen) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    if (!uaddr || addrlen < 2 || addrlen > 128) return -EINVAL;

    char kaddr[128];
    if (takein(kaddr, uaddr, addrlen) < 0) return -EFAULT;

    int flags = file->flags & O_NONBLOCK;
    int ret = sock_connect(file->socket, (const struct sockaddr*)kaddr, addrlen, flags);
    if (ret == 0)
        file->socket->state = SS_CONNECTED;
    return ret;
}

long sys_sock_sendto(int fd, const void* buf, size_t len, int flags, const void* uaddr, int addrlen) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    if (len && (!buf || !user_range_ok(buf, len))) return -EFAULT;
    if (flags & ~(MSG_DONTWAIT | MSG_NOSIGNAL | MSG_DONTROUTE)) return -EOPNOTSUPP;

    char kaddr[128];
    struct iovec iov = { (uint64_t)buf, len };
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = (uint64_t)&iov;
    msg.msg_iovlen = 1;
    msg.msg_flags = flags;

    if (uaddr && addrlen > 0) {
        if (addrlen > 128) return -EINVAL;
        if (takein(kaddr, uaddr, addrlen) < 0) return -EFAULT;
        msg.msg_name = (uint64_t)kaddr;
        msg.msg_namelen = addrlen;
    }
    if (file->flags & O_NONBLOCK) msg.msg_flags |= MSG_DONTWAIT;

    return sock_sendmsg(file->socket, &msg, len);
}

long sys_sock_recvfrom(int fd, void* buf, size_t len, int flags, void* uaddr, void* uaddrlen) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    if (len && (!buf || !user_range_ok(buf, len))) return -EFAULT;
    if (flags & ~(MSG_DONTWAIT | MSG_PEEK | MSG_WAITALL)) return -EOPNOTSUPP;

    struct iovec iov = { (uint64_t)buf, len };
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = (uint64_t)&iov;
    msg.msg_iovlen = 1;

    int inflags = flags;
    if (file->flags & O_NONBLOCK) inflags |= MSG_DONTWAIT;

    int ret = sock_recvmsg(file->socket, &msg, len, inflags);

    if (ret >= 0 && uaddr && file->socket->ops->getname) {
        char kaddr[128];
        memset(kaddr, 0, sizeof(kaddr));
        int klen = sizeof(kaddr);
        if (file->socket->ops->getname(file->socket, (struct sockaddr*)kaddr, &klen, 1) == 0) {
            uint32_t ulen = klen;
            if (uaddrlen && takein(&ulen, uaddrlen, sizeof(ulen)) == 0) {
                uint32_t copy = ulen < (uint32_t)klen ? ulen : (uint32_t)klen;
                if (copy) takeout(uaddr, kaddr, copy);
                takeout(uaddrlen, &klen, sizeof(uint32_t));
            } else if (!uaddrlen) {
                takeout(uaddr, kaddr, klen);
            }
        }
    }
    return ret;
}

static long sock_copyin_msghdr(struct msghdr* kmsg, struct iovec** kiov_out, const void* umsg) {
    if (takein(kmsg, umsg, sizeof(*kmsg)) < 0) return -EFAULT;
    if (kmsg->msg_iovlen == 0) return -EINVAL;
    if (kmsg->msg_iovlen > 1024) return -EMSGSIZE;

    size_t iovsz = kmsg->msg_iovlen * sizeof(struct iovec);
    struct iovec* kiov = kmalloc(iovsz);
    if (!kiov) return -ENOMEM;
    if (takein(kiov, (const void*)kmsg->msg_iov, iovsz) < 0) {
        kfree(kiov);
        return -EFAULT;
    }

    size_t total = 0;
    for (size_t i = 0; i < kmsg->msg_iovlen; i++) {
        if (kiov[i].iov_len && !user_range_ok((const void*)kiov[i].iov_base, kiov[i].iov_len)) {
            kfree(kiov);
            return -EFAULT;
        }
        total += kiov[i].iov_len;
    }

    kmsg->msg_iov = (uint64_t)kiov;
    *kiov_out = kiov;
    return (long)total;
}

long sys_sock_sendmsg(int fd, const void* umsg, int flags) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    if (!umsg) return -EFAULT;
    if (flags & ~(MSG_DONTWAIT | MSG_NOSIGNAL | MSG_DONTROUTE)) return -EOPNOTSUPP;

    struct msghdr msg;
    struct iovec* kiov = NULL;
    long total = sock_copyin_msghdr(&msg, &kiov, umsg);
    if (total < 0) return total;

    msg.msg_flags = flags;
    if (file->flags & O_NONBLOCK) msg.msg_flags |= MSG_DONTWAIT;

    int ret = sock_sendmsg(file->socket, &msg, total);
    kfree(kiov);
    return ret;
}

long sys_sock_recvmsg(int fd, void* umsg, int flags) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    if (!umsg) return -EFAULT;
    if (flags & ~(MSG_DONTWAIT | MSG_PEEK | MSG_WAITALL)) return -EOPNOTSUPP;

    struct msghdr msg;
    struct iovec* kiov = NULL;
    long total = sock_copyin_msghdr(&msg, &kiov, umsg);
    if (total < 0) return total;

    int inflags = flags;
    if (file->flags & O_NONBLOCK) inflags |= MSG_DONTWAIT;

    int ret = sock_recvmsg(file->socket, &msg, total, inflags);
    kfree(kiov);

    if (ret >= 0) {
        uint64_t controllen = 0;
        uint32_t retflags = 0;
        takeout((char*)umsg + offsetof(struct msghdr, msg_controllen), &controllen, sizeof(controllen));
        takeout((char*)umsg + offsetof(struct msghdr, msg_flags), &retflags, sizeof(retflags));
    }
    return ret;
}

long sys_sock_shutdown(int fd, int how) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    return sock_shutdown(file->socket, how);
}

long sys_sock_setsockopt(int fd, int level, int optname, const void* optval, unsigned int optlen) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    if (!file->socket->ops->setsockopt) return -EOPNOTSUPP;

    char kbuf[128];
    if (optlen > sizeof(kbuf)) return -EINVAL;
    if (optlen && takein(kbuf, optval, optlen) < 0) return -EFAULT;
    return file->socket->ops->setsockopt(file->socket, level, optname, kbuf, optlen);
}

long sys_sock_getsockopt(int fd, int level, int optname, void* optval, void* uoptlen) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    if (!file->socket->ops->getsockopt) return -EOPNOTSUPP;
    if (!uoptlen) return -EFAULT;

    uint32_t ulen = 0;
    if (takein(&ulen, uoptlen, sizeof(ulen)) < 0) return -EFAULT;
    if (ulen > 128) return -EINVAL;

    char kbuf[128];
    memset(kbuf, 0, sizeof(kbuf));
    unsigned int klen = ulen;
    int ret = file->socket->ops->getsockopt(file->socket, level, optname, kbuf, &klen);
    if (ret < 0) return ret;
    if (klen > ulen) klen = ulen;
    if (takeout(optval, kbuf, klen) < 0) return -EFAULT;
    if (takeout(uoptlen, &klen, sizeof(uint32_t)) < 0) return -EFAULT;
    return 0;
}

static long sock_getname_common(int fd, void* uaddr, void* uaddrlen, int peer) {
    vfs_file_t* file = sock_file_lookup(fd);
    if (!file) return -ENOTSOCK;
    if (!uaddr || !uaddrlen) return -EFAULT;
    if (!file->socket->ops->getname) return -EOPNOTSUPP;

    uint32_t ulen = 0;
    if (takein(&ulen, uaddrlen, sizeof(ulen)) < 0) return -EFAULT;

    char kaddr[128];
    memset(kaddr, 0, sizeof(kaddr));
    int klen = sizeof(kaddr);
    int ret = file->socket->ops->getname(file->socket, (struct sockaddr*)kaddr, &klen, peer);
    if (ret < 0) return ret;

    uint32_t copy = ulen < (uint32_t)klen ? ulen : (uint32_t)klen;
    if (copy && takeout(uaddr, kaddr, copy) < 0) return -EFAULT;
    if (takeout(uaddrlen, &klen, sizeof(uint32_t)) < 0) return -EFAULT;
    return 0;
}

long sys_sock_getsockname(int fd, void* uaddr, void* uaddrlen) {
    return sock_getname_common(fd, uaddr, uaddrlen, 0);
}

long sys_sock_getpeername(int fd, void* uaddr, void* uaddrlen) {
    return sock_getname_common(fd, uaddr, uaddrlen, 1);
}

long sys_sock_socketpair(int domain, int type, int protocol, void* usv) {
    if (!current_process) return -ESRCH;
    if (!usv) return -EFAULT;
    if (domain != AF_UNIX) return -EAFNOSUPPORT;

    struct socket* s1 = NULL;
    struct socket* s2 = NULL;
    int ret = sock_create(domain, type, protocol, &s1);
    if (ret < 0) return ret;
    ret = sock_create(domain, type, protocol, &s2);
    if (ret < 0) {
        sock_release(s1);
        return ret;
    }

    s1->sk->peer = s2->sk;
    s2->sk->peer = s1->sk;
    s1->state = SS_CONNECTED;
    s2->state = SS_CONNECTED;

    int flags = 0;
    if (type & SOCK_CLOEXEC) flags |= O_CLOEXEC;
    if (type & SOCK_NONBLOCK) flags |= O_NONBLOCK;

    int fd1 = sock_alloc_fd(s1, flags);
    if (fd1 < 0) {
        sock_release(s1);
        sock_release(s2);
        return fd1;
    }
    int fd2 = sock_alloc_fd(s2, flags);
    if (fd2 < 0) {
        vfs_file_t* f1 = current_process->files[fd1];
        current_process->files[fd1] = NULL;
        if (f1) kfree(f1);
        sock_release(s1);
        sock_release(s2);
        return fd2;
    }

    int sv[2] = { fd1, fd2 };
    if (takeout(usv, sv, sizeof(sv)) < 0) return -EFAULT;
    return 0;
}
