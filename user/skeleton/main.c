#include <stdio.h>
#include <syscall.h>
#include <help.h>

static const char *HELP =
    "skeleton\t\ttemplate example user program\n"
    "-h, --help\t\tShow this help and exit\n";

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("skeleton"); return 0; }
    (void)argc; (void)argv;
    printf("This is an example app, u could technically copy this whole skeleton/ folder and make a new app in c using this!\n");
    return 0;
}
