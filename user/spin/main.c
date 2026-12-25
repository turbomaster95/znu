#include <stdio.h>
#include <help.h>

static const char *HELP =
    "spin\t\tbusy loop forever (used for scheduler tests)\n"
    "-h, --help\t\tShow this help and exit\n";

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("spin"); return 0; }
    (void)argc; (void)argv;
    int counter = 0;
    while (1) { if (counter++ % 50000000 == 0) printf("A"); }
    return 0;
}
