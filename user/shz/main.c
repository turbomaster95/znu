#include <stdint.h>
#include <string.h>
#include <syscall.h>
#include <stdio.h>
#include <sys/wait.h>
#include <help.h>

static const char *HELP =
    "shz\t\tminimal znu shell\n"
    "builtins: cd, pwd, exit, help\n"
    "-h, --help\t\tShow this help and exit\n";

static char cwd[256] = "/";

static void prompt(void) { printf("znu %s > ", cwd); }

static int read_line(char *buf, int max) {
    int pos = 0;
    while (pos < max - 1) {
        char c = 0;
        if (sys_read(0, &c, 1) != 1) continue;
        if (c == '\r') continue;
        if (c == '\n') { printf("\n"); buf[pos] = '\0'; return pos; }
        if (c == 127 || c == '\b') { if (pos > 0) { pos--; printf("\b \b"); } continue; }
        if (c >= 32 && c < 127) { buf[pos++] = c; char e[2] = {c, 0}; printf("%s", e); }
    }
    buf[pos] = '\0';
    return pos;
}

static int tokenize(char *line, char **argv, int max) {
    int argc = 0;
    char *p = line;
    while (*p && argc < max - 1) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0') break;
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) { *p = '\0'; p++; }
    }
    argv[argc] = NULL;
    return argc;
}

static void resolve_path(const char *input, char *out, int out_size) {
    char tmp[256];
    if (input[0] == '/') { strncpy(tmp, input, sizeof(tmp) - 1); tmp[sizeof(tmp)-1] = '\0'; }
    else { if (strcmp(cwd, "/") == 0) snprintf(tmp, sizeof(tmp), "/%s", input); else snprintf(tmp, sizeof(tmp), "%s/%s", cwd, input); }
    int olen = 0; out[olen++] = '/'; char *p = tmp;
    while (*p) { while (*p == '/') p++; if (*p == '\0') break; char *seg = p; while (*p && *p != '/') p++; int slen = p - seg;
        if (slen == 1 && seg[0] == '.') continue;
        if (slen == 2 && seg[0] == '.' && seg[1] == '.') { if (olen > 1) { olen--; while (olen > 1 && out[olen-1] != '/') olen--; } continue; }
        if (olen > 1) out[olen++] = '/';
        for (int i = 0; i < slen && olen < out_size - 1; i++) out[olen++] = seg[i];
    }
    if (olen == 0) out[olen++] = '/'; out[olen] = '\0';
}

static void builtin_cd(int argc, char **argv) {
    const char *target = (argc < 2) ? "/" : argv[1];
    char resolved[256]; resolve_path(target, resolved, sizeof(resolved));
    int fd = sys_open(resolved, 0);
    if (fd < 0) { printf("cd: %s: no such directory\n", resolved); return; }
    sys_close(fd);
    strncpy(cwd, resolved, sizeof(cwd) - 1); cwd[sizeof(cwd)-1] = '\0';
}

static void run_command(int argc, char **argv) {
    char path[256];
    if (strchr(argv[0], '/')) { strncpy(path, argv[0], sizeof(path) - 1); path[sizeof(path)-1]='\0'; }
    else { snprintf(path, sizeof(path), "/bin/%s", argv[0]); }
    path[sizeof(path)-1] = '\0';
    int fd = sys_open(path, 0);
    if (fd < 0) { printf("%s: command not found\n", argv[0]); return; }
    sys_close(fd);
    int pid = sys_spawn(path, argv, NULL);
    if (pid < 0) { printf("shz: failed to spawn %s (err %d)\n", path, pid); return; }
    int status = 0; sys_wait(pid, &status);
}

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("shz"); return 0; }
    (void)argc; (void)argv;
    printf("shz: type 'help' for commands\n\n");
    char line[256]; char *av[32];
    while (1) {
        prompt();
        if (read_line(line, sizeof(line)) <= 0) continue;
        int ac = tokenize(line, av, 32);
        if (ac == 0) continue;
        if (strcmp(av[0], "exit") == 0) { printf("bye\n"); sys_exit(0); }
        else if (strcmp(av[0], "cd") == 0) builtin_cd(ac, av);
        else if (strcmp(av[0], "pwd") == 0) printf("%s\n", cwd);
        else if (strcmp(av[0], "help") == 0) printf("builtins: cd pwd exit help\ncommands: /bin/<name> or just <name>\n");
        else run_command(ac, av);
    }
    return 0;
}
