#include <stdint.h>
#include <string.h>
#include <syscall.h>
#include <help.h>

static const char *HELP =
    "dahmon\t\tsystem monitor daemon (prints ticks/mem/procs)\n"
    "-h, --help\t\tShow this help and exit\n";

static void print_num(uint64_t n) {
    char buf[32]; int i = 0;
    if (n == 0) { buf[i++] = '0'; }
    else { char t[32]; int j = 0; while (n > 0) { t[j++] = '0' + (n % 10); n /= 10; } while (j > 0) buf[i++] = t[--j]; }
    sys_write(1, buf, i);
}

static void print(const char *s) { sys_write(1, s, strlen(s)); }

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("dahmon"); return 0; }
    (void)argc; (void)argv;
    print("[dahmon] started\n");
    int iter = 0;
    while (1) {
        struct sysinfo info;
        sys_sysinfo(&info);
        print("[dahmon] #"); print_num(iter++);
        print(" ticks="); print_num(info.uptime);
        print("s mem="); print_num(info.freeram / 1024 / 1024);
        print("/"); print_num(info.totalram / 1024 / 1024);
        print("MB procs="); print_num(info.procs);
        print("\n");
        for (volatile int i = 0; i < 50000000; i++);
    }
    return 0;
}
