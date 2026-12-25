#include <syscall.h>
#include <string.h>
#include <stdio.h>
#include <input.h>
#include <help.h>

static const char *HELP =
    "evtest\t\tprint input events from /dev/input/event0\n"
    "-h, --help\t\tShow this help and exit\n";

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("evtest"); return 0; }
    (void)argc; (void)argv;
    int fd = sys_open("/dev/input/event0", 0);
    if (fd < 0) { printf("evtest: failed to open /dev/input/event0\n"); return 1; }
    struct input_event ev;
    while (1) {
        int n = sys_read(fd, &ev, sizeof(ev));
        if (n == (int)sizeof(ev)) printf("type=%d code=%d value=%d\n", ev.type, ev.code, ev.value);
    }
    return 0;
}
