#include <syscall.h>
#include <stdio.h>
#include <help.h>

static const char *HELP =
    "poweroff\t\tpower off the machine\n"
    "-h, --help\t\tShow this help and exit\n";

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("poweroff"); return 0; }
    (void)argc; (void)argv;
    printf("Powering off...\n");
    sys_shutdown();
    return 0;
}
