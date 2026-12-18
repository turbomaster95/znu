#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static void daemonize(void) {
    pid_t pid = fork();
    if (pid < 0) _exit(1);
    if (pid > 0) _exit(0);

    signal(SIGHUP, SIG_IGN);

    pid = fork();
    if (pid < 0) _exit(1);
    if (pid > 0) _exit(0);

    umask(022);
    if (chdir("/") < 0) _exit(1);

    int fd = open("/dev/null", O_RDWR);
    if (fd >= 0) {
        dup2(fd, STDIN_FILENO);
        dup2(fd, STDOUT_FILENO);
        dup2(fd, STDERR_FILENO);
        if (fd > 2) close(fd);
    }
}

int main(void) {
    daemonize();

    int log_fd = open("/tmp/dahmon.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    for (int i = 0; i < 5; i++) {
        if (log_fd >= 0) {
            (void)write(log_fd, "tick\n", 5);
        }
    }
    if (log_fd >= 0) close(log_fd);
    return 0;
}
