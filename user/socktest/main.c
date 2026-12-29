#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/uio.h>
#include <poll.h>
#include <errno.h>
#include <fcntl.h>

static int failures = 0;

#define CHECK(cond, name) do { \
    if (cond) printf("socktest: PASS %s\n", name); \
    else { printf("socktest: FAIL %s\n", name); failures++; } \
} while (0)

static int make_listener(const char* path) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
    unlink(path);
    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) return -1;
    if (listen(fd, 8) < 0) return -1;
    return fd;
}

static int make_client(const char* path) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int main(void) {
    printf("socktest: starting\n");

    int listener = make_listener("/tmp/socktest.sock");
    CHECK(listener >= 0, "socket+bind+listen");

    int c1 = make_client("/tmp/socktest.sock");
    CHECK(c1 >= 0, "connect #1");
    int c2 = make_client("/tmp/socktest.sock");
    CHECK(c2 >= 0, "connect #2 (queue)");

    int s1 = accept(listener, NULL, NULL);
    CHECK(s1 >= 0, "accept #1");
    int s2 = accept(listener, NULL, NULL);
    CHECK(s2 >= 0, "accept #2");

    if (c1 >= 0 && s1 >= 0) {
        const char* msg = "hello";
        write(c1, msg, 5);
        char buf[16] = {0};
        ssize_t n = read(s1, buf, sizeof(buf));
        CHECK(n == 5 && memcmp(buf, "hello", 5) == 0, "stream data c->s");
        write(s1, "world", 5);
        memset(buf, 0, sizeof(buf));
        n = read(c1, buf, sizeof(buf));
        CHECK(n == 5 && memcmp(buf, "world", 5) == 0, "stream data s->c");
    }

    if (c2 >= 0 && s2 >= 0) {
        struct iovec wiov[2] = {
            { .iov_base = "abc", .iov_len = 3 },
            { .iov_base = "defg", .iov_len = 4 },
        };
        struct msghdr wmsg;
        memset(&wmsg, 0, sizeof(wmsg));
        wmsg.msg_iov = wiov;
        wmsg.msg_iovlen = 2;
        ssize_t n = sendmsg(c2, &wmsg, 0);
        CHECK(n == 7, "sendmsg iov");

        char rbuf[8] = {0};
        struct iovec riov = { .iov_base = rbuf, .iov_len = sizeof(rbuf) };
        struct msghdr rmsg;
        memset(&rmsg, 0, sizeof(rmsg));
        rmsg.msg_iov = &riov;
        rmsg.msg_iovlen = 1;
        n = recvmsg(s2, &rmsg, 0);
        CHECK(n == 7 && memcmp(rbuf, "abcdefg", 7) == 0, "recvmsg reassembly");
    }

    {
        struct pollfd pf[2];
        pf[0].fd = c1; pf[0].events = POLLIN;
        pf[1].fd = c2; pf[1].events = POLLIN;
        write(s1, "x", 1);
        int r = poll(pf, 2, 100);
        CHECK(r == 1 && (pf[0].revents & POLLIN) && !(pf[1].revents & POLLIN), "poll read readiness");
        char b;
        read(c1, &b, 1);
    }

    {
        int sv[2] = { -1, -1 };
        int r = socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
        CHECK(r == 0, "socketpair");
        if (r == 0) {
            write(sv[0], "sp", 2);
            char b[4] = {0};
            ssize_t n = read(sv[1], b, 2);
            CHECK(n == 2 && memcmp(b, "sp", 2) == 0, "socketpair data");
            close(sv[0]);
            close(sv[1]);
        }
    }

    if (c2 >= 0 && s2 >= 0) {
        shutdown(c2, SHUT_WR);
        char b[4];
        ssize_t n = read(s2, b, sizeof(b));
        CHECK(n == 0, "EOF after shutdown(SHUT_WR)");
    }

    if (s1 >= 0) {
        close(c1);
        char b[4];
        ssize_t n = read(s1, b, sizeof(b));
        CHECK(n == 0, "EOF after peer close");
    }

    {
        int flags = fcntl(listener, 3, 0);
        fcntl(listener, 4, flags | O_NONBLOCK);
        int r = accept(listener, NULL, NULL);
        CHECK(r < 0, "nonblock accept empty queue");
    }

    if (c1 >= 0) close(c1);
    if (c2 >= 0) close(c2);
    if (s1 >= 0) close(s1);
    if (s2 >= 0) close(s2);
    close(listener);
    unlink("/tmp/socktest.sock");

    printf("socktest: %s (%d failures)\n", failures ? "FAILURES" : "ALL PASS", failures);
    return failures ? 1 : 0;
}
