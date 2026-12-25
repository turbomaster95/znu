#include <stdio.h>
#include <help.h>

static const char *HELP =
    "hello\t\tprint a friendly greeting\n"
    "-h, --help\t\tShow this help and exit\n";

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("hello"); return 0; }
    (void)argc; (void)argv;
    printf("Hello!\n");
    return 0;
}
