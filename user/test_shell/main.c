#include <stdint.h>
#include <string.h>
#include <syscall.h>
#include <stdio.h>
#include <help.h>

static const char *HELP =
    "test_shell\t\ttiny built-in command loop (debug shell)\n"
    "-h, --help\t\tShow this help and exit\n";

static void handle_command(char *cmd) {
    if (strcmp(cmd, "help") == 0) {
        printf("Commands:\n  help     - show this\n  clear    - clear screen\n  echo ... - print text\n  reboot   - reboot\n  exit     - exit\n");
    } else if (strcmp(cmd, "clear") == 0) {
        printf("\033[2J\033[H");
    } else if (strncmp(cmd, "echo ", 5) == 0) {
        printf("%s\n", cmd + 5);
    } else if (strcmp(cmd, "reboot") == 0) {
        printf("Rebooting...\n");
        sys_reboot();
    } else if (strcmp(cmd, "exit") == 0) {
        sys_exit(0);
    } else if (cmd[0] != '\0') {
        printf("Unknown command: %s\n", cmd);
    }
}

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("test_shell"); return 0; }
    (void)argc; (void)argv;
    char cmd[256];
    int pos = 0;
    printf("\n  znu debug shell - type 'help'\n\nznu> ");
    while (1) {
        char c = 0;
        if (sys_read(0, &c, 1) == 1) {
            if (c == '\n' || c == '\r') {
                printf("\n");
                cmd[pos] = '\0';
                handle_command(cmd);
                pos = 0;
                printf("znu> ");
            } else if (c == '\b' || c == 127) {
                if (pos > 0) { pos--; printf("\b \b"); }
            } else if (pos < (int)sizeof(cmd) - 1 && c >= 32) {
                cmd[pos++] = c;
                char s[2] = {c, 0}; printf("%s", s);
            }
        }
    }
    return 0;
}
