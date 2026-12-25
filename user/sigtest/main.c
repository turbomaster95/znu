#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <time.h>

extern void __sigreturn_trampoline(void);

static volatile int got = 0;

static void handler(int sig) { got = sig; }

int main(void) {
    struct sigaction a = {0};
    a.sa_handler = handler;
    a.sa_flags = SA_RESTORER;
    a.sa_restorer = __sigreturn_trampoline;
    if (sigaction(SIGUSR1, &a, NULL) < 0) {
        printf("sigtest: sigaction: %s\n", strerror(errno));
        return 1;
    }

    sigset_t block, pend;
    sigemptyset(&block);
    sigaddset(&block, SIGUSR1);
    if (sigprocmask(SIG_BLOCK, &block, NULL) < 0) {
        printf("sigtest: sigprocmask: %s\n", strerror(errno));
        return 1;
    }
    if (raise(SIGUSR1) < 0 || sigpending(&pend) < 0 || !sigismember(&pend, SIGUSR1)) {
        printf("sigtest: pending check failed\n");
        return 1;
    }
    if (sigprocmask(SIG_UNBLOCK, &block, NULL) < 0) {
        printf("sigtest: unblock: %s\n", strerror(errno));
        return 1;
    }

    struct timespec ts = { 0, 1000000 };
    for (int i = 0; i < 50 && !got; i++) nanosleep(&ts, NULL);

    if (got != SIGUSR1) {
        printf("sigtest: handler not called\n");
        return 1;
    }
    if (strcmp(strerror(ENOENT), "No such file or directory")) {
        printf("sigtest: strerror mismatch\n");
        return 1;
    }
    printf("sigtest: ok (caught SIGUSR1)\n");
    return 0;
}
