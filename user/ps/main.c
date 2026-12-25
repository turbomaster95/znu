#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <znu_syscalls.h>
#include <help.h>

static const char *HELP =
    "ps\t\treport a snapshot of live processes\n"
    "-h, --help\t\tShow this help and exit\n";

typedef struct {
    uint64_t pid;
    uint64_t ppid;
    int32_t state;
    uint32_t flags;
    char name[32];
} znu_procinfo_t;

static inline long znu_proc_list(znu_procinfo_t *buf, size_t maxn) {
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(ZNU_SYS_proc_list), "D"(buf), "S"(maxn) : "rcx", "r11", "memory");
    return ret;
}

static char state_char(int32_t s) {
    switch (s) {
        case 0: return 'R';
        case 1: return 'R';
        case 2: return 'S';
        case 3: return 'D';
        case 4: return 'Z';
        default: return '?';
    }
}

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("ps"); return 0; }
    (void)argc; (void)argv;

    znu_procinfo_t procs[256];
    long n = znu_proc_list(procs, 256);
    if (n < 0) { printf("ps: proc_list failed (%ld)\n", n); return 1; }

    for (long i = 0; i < n; i++) {
        for (long j = i + 1; j < n; j++) {
            if (procs[j].pid < procs[i].pid) { znu_procinfo_t t = procs[i]; procs[i] = procs[j]; procs[j] = t; }
        }
    }

    printf("  PID  PPID S COMMAND\n");
    for (long i = 0; i < n; i++) {
        const char *name = procs[i].name[0] ? procs[i].name : "unknown";
        const char *prefix = (procs[i].flags & ZNU_PROC_F_KTHREAD) ? "[K] " : "";
        printf("%5llu %5llu %c %s%s\n",
               (unsigned long long)procs[i].pid,
               (unsigned long long)procs[i].ppid,
               state_char(procs[i].state), prefix, name);
    }
    return 0;
}
