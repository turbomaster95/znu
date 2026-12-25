#include <stdio.h>
#include <help.h>

static const char *HELP =
    "argt\t[ARG]...\tprint received arguments (debug)\n"
    "-h, --help\t\tShow this help and exit\n";

int main(int argc, char *argv[]) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("argt"); return 0; }
    printf("argc = %d\n", argc);
    for (int i = 0; i < argc; i++) printf("argv[%d] = %s\n", i, argv[i]);
    return 0;
}
