#ifndef _USERLIBC_SYS_SOCKET_H
#define _USERLIBC_SYS_SOCKET_H

#include <stdint.h>
#include <netinet/in.h>
#include <sys/uio.h>
#include <sys/types.h>

// Generic socket address structure used by the system call layer
struct sockaddr {
    uint16_t sa_family;    // Address family (AF_INET, AF_UNIX, etc.)
    char     sa_data[14];  // Direct address data payload bytes
};

// Structure used by sendmsg() and recvmsg() for scatter/gather I/O
struct msghdr {
    void         *msg_name;
    socklen_t     msg_namelen;
    int           _pad0;
    struct iovec *msg_iov;
    int           msg_iovlen;
    int           _pad1;
    void         *msg_control;
    socklen_t     msg_controllen;
    int           _pad2;
    int           msg_flags;
    int           _pad3;
};

// Protocol families (usually identical to address families)
#define PF_UNSPEC AF_UNSPEC
#define PF_UNIX   1
#define PF_INET   AF_INET
#define PF_INET6  AF_INET6

// Local UNIX domain socket identifier
#define AF_UNIX   1 
#define SOCK_STREAM    1
#define SOCK_DGRAM     2
#define SOCK_RAW       3
#define SOCK_RDM       4  // Reliable Delivered Messages (Missing)
#define SOCK_SEQPACKET 5  // Sequential Packet Socket  (Missing)

// Core socket function prototypes for userlibc mapping
int socket(int domain, int type, int protocol);
int bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen);
int connect(int sockfd, const struct sockaddr *addr, socklen_t addrlen);
int listen(int sockfd, int backlog);
int accept(int sockfd, struct sockaddr *restrict addr, socklen_t *restrict addrlen);
int socketpair(int domain, int type, int protocol, int sv[2]);
int shutdown(int sockfd, int how);
ssize_t send(int sockfd, const void *buf, size_t len, int flags);
ssize_t recv(int sockfd, void *buf, size_t len, int flags);
ssize_t sendto(int sockfd, const void *buf, size_t len, int flags, const struct sockaddr *dest_addr, socklen_t addrlen);
ssize_t recvfrom(int sockfd, void *buf, size_t len, int flags, struct sockaddr *src_addr, socklen_t *addrlen);
ssize_t sendmsg(int sockfd, const struct msghdr *msg, int flags);
ssize_t recvmsg(int sockfd, struct msghdr *msg, int flags);
int setsockopt(int sockfd, int level, int optname, const void *optval, socklen_t optlen);
int getsockopt(int sockfd, int level, int optname, void *optval, socklen_t *optlen);

#define SHUT_RD   0
#define SHUT_WR   1
#define SHUT_RDWR 2

#define MSG_DONTWAIT 0x40
#define MSG_NOSIGNAL 0x4000

#endif // _USERLIBC_SYS_SOCKET_H
