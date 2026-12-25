#include <signal.h>
#include <errno.h>

extern int errno;

int sigprocmask(int how, const sigset_t *set, sigset_t *oldset) {
    long ret;
    register uint64_t r10 asm("r10") = 8;
    __asm__ volatile ("syscall" : "=a"(ret)
                      : "a"(14), "D"(how), "S"(set), "d"(oldset), "r"(r10)
                      : "rcx", "r11", "memory");
    if (ret < 0) { errno = (int)-ret; return -1; }
    return 0;
}

__asm__(".globl __sigreturn_trampoline\n"
        ".type __sigreturn_trampoline, @function\n"
        "__sigreturn_trampoline:\n"
        "mov $15, %eax\n"
        "syscall\n"
        "ret\n");
