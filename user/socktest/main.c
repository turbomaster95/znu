#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <errno.h>

int main(void) {
    int server_fd, client_fd;
    struct sockaddr_un addr;
    char buf[64];
    ssize_t n;

    printf("socktest: starting socket test\n");

    /* Create a UNIX domain stream socket */
    server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd < 0) {
        printf("socktest: socket() failed: %s\n", strerror(-server_fd));
        return 1;
    }
    printf("socktest: socket() ok, fd=%d\n", server_fd);

    /* Bind to a path */
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, "/tmp/socktest.sock", sizeof(addr.sun_path) - 1);
    unlink("/tmp/socktest.sock");

    if (bind(server_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        printf("socktest: bind() failed: %s\n", strerror(-server_fd));
        close(server_fd);
        return 1;
    }
    printf("socktest: bind() ok on /tmp/socktest.sock\n");

    /* Listen */
    if (listen(server_fd, 4) < 0) {
        printf("socktest: listen() failed: %s\n", strerror(-server_fd));
        close(server_fd);
        return 1;
    }
    printf("socktest: listen() ok\n");

    /* Fork so we have both sides */
    pid_t pid = fork();
    if (pid < 0) {
        printf("socktest: fork() failed\n");
        close(server_fd);
        return 1;
    }

    if (pid == 0) {
        /* Child: connect to server */
        usleep(200000); /* give server time to listen */

        client_fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (client_fd < 0) {
            printf("socktest[child]: socket() failed\n");
            return 1;
        }
        printf("socktest[child]: socket() ok, fd=%d\n", client_fd);

        if (connect(client_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            printf("socktest[child]: connect() failed: %s\n", strerror(-client_fd));
            close(client_fd);
            return 1;
        }
        printf("socktest[child]: connect() ok\n");

        const char *msg = "hello from child";
        n = write(client_fd, msg, strlen(msg));
        printf("socktest[child]: wrote %ld bytes\n", (long)n);

        n = read(client_fd, buf, sizeof(buf) - 1);
        if (n > 0) {
            buf[n] = '\0';
            printf("socktest[child]: read '%s'\n", buf);
        }

        close(client_fd);
        printf("socktest[child]: done\n");
        return 0;
    } else {
        /* Parent: accept connection */
        client_fd = accept(server_fd, NULL, NULL);
        if (client_fd < 0) {
            printf("socktest[parent]: accept() failed: %s\n", strerror(-client_fd));
            close(server_fd);
            return 1;
        }
        printf("socktest[parent]: accept() ok, fd=%d\n", client_fd);

        n = read(client_fd, buf, sizeof(buf) - 1);
        if (n > 0) {
            buf[n] = '\0';
            printf("socktest[parent]: read '%s'\n", buf);
        }

        const char *reply = "pong from parent";
        n = write(client_fd, reply, strlen(reply));
        printf("socktest[parent]: wrote %ld bytes\n", (long)n);

        close(client_fd);
        close(server_fd);
        unlink("/tmp/socktest.sock");
        printf("socktest[parent]: done\n");
        return 0;
    }
}
