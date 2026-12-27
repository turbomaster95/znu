#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <stdbool.h>
#include <syscall.h>
#include <termios.h>
#include <unistd.h>
#include <stdlib.h>

#define ZL_FREESTANDING
#define ZL_MALLOC malloc
#define ZL_FREE free
#define ZL_WRITE write
#define ZL_READ read
#include <zline.h>
#include "csexp.h"

static zline_t *zl;

void shell_completion(const char *buf, zl_completions_t *lc) {
    static const char *commands[] = {
        "help","ls","cat","reboot","shutdown","touch","clear","mem","echo","exit","mount","rand",NULL
    };
    for (int i = 0; commands[i]; i++) {
        if (zl_startswith(commands[i], buf)) zl_add_completion(lc, commands[i]);
    }
}

void spawn_and_wait(const char *path, char **argv) {
    int pid = sys_spawn(path, argv, NULL);
    if (pid >= 0) { int status = 0; sys_wait(pid, &status); }
    else printf("?: %s\n", path);
}

static const char b64_table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
int generate_random_b64_string(char *out_str, size_t out_length) {
    if (!out_str || out_length == 0) return -1;
    size_t raw_bytes_needed = ((out_length + 3) / 4) * 3;
    uint8_t raw_buf[256];
    if (raw_bytes_needed > sizeof(raw_buf)) raw_bytes_needed = sizeof(raw_buf);
    ssize_t ret = getrandom(raw_buf, raw_bytes_needed, 0);
    if (ret < 0) return -1;
    size_t str_idx = 0, byte_idx = 0;
    while (str_idx < out_length) {
        uint32_t b0 = (byte_idx < (size_t)ret) ? raw_buf[byte_idx++] : 0;
        uint32_t b1 = (byte_idx < (size_t)ret) ? raw_buf[byte_idx++] : 0;
        uint32_t b2 = (byte_idx < (size_t)ret) ? raw_buf[byte_idx++] : 0;
        uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        if (str_idx < out_length) out_str[str_idx++] = b64_table[(triple >> 18) & 0x3F];
        if (str_idx < out_length) out_str[str_idx++] = b64_table[(triple >> 12) & 0x3F];
        if (str_idx < out_length) out_str[str_idx++] = b64_table[(triple >> 6) & 0x3F];
        if (str_idx < out_length) out_str[str_idx++] = b64_table[triple & 0x3F];
    }
    out_str[out_length] = '\0';
    for (size_t i = 0; i < sizeof(raw_buf); i++) raw_buf[i] = 0;
    return 0;
}

static int split_args(char *line, char **argv, int max_args);

void try_spawn_program(const char *line) {
    char *line_copy = strdup(line);
    if (!line_copy) return;
    char **args = malloc(sizeof(char*) * 16);
    if (!args) { free(line_copy); return; }
    int argc = split_args(line_copy, args, 16);
    if (argc == 0) { free(line_copy); free(args); return; }
    int pid = -1;
    const char *prefixes[] = {"", "/bin/", "/sbin/"};
    char *orig_arg0 = args[0];
    for (int i = 0; i < 3; i++) {
        char path[256];
        snprintf(path, sizeof(path), "%s%s", prefixes[i], orig_arg0);
        char *path_copy = strdup(path);
        args[0] = path_copy;
        pid = sys_spawn(args[0], args, NULL);
        if (pid >= 0) { sys_wait(pid, NULL); free(path_copy); break; }
        free(path_copy);
        args[0] = orig_arg0;
    }
    free(line_copy);
    free(args);
}


static int atom_streq(const csexp_node *n, const char *s) {
    return n && n->type == CSEXP_ATOM && csexp_atom_eq(n, s);
}

static void atom_to_cstr(const csexp_node *n, char *out, size_t cap) {
    size_t len = 0;
    if (!n || n->type != CSEXP_ATOM || cap == 0) { if (cap) out[0]=0; return; }
    len = n->length < cap - 1 ? n->length : cap - 1;
    if (len && n->data) memcpy(out, n->data, len);
    out[len] = '\0';
}

static const csexp_node *list_get(const csexp_node *list, const char *key) {
    if (!list || list->type != CSEXP_LIST) return NULL;
    for (csexp_node *c = list->first_child; c; c = c->next) {
        if (c->type == CSEXP_LIST && c->first_child && atom_streq(c->first_child, key))
            return c;
    }
    return NULL;
}

static void get_field_str(const csexp_node *list, const char *key, char *out, size_t cap, const char *def) {
    const csexp_node *e = list_get(list, key);
    if (e && e->first_child && e->first_child->next && e->first_child->next->type == CSEXP_ATOM) {
        atom_to_cstr(e->first_child->next, out, cap);
    } else {
        strncpy(out, def, cap-1); out[cap-1]=0;
    }
}

static int get_field_bool(const csexp_node *list, const char *key, int def) {
    const csexp_node *e = list_get(list, key);
    if (!e || !e->first_child || !e->first_child->next) return def;
    const csexp_node *v = e->first_child->next;
    int b = def;
    if (csexp_as_bool(v, &b)) return b;
    if (atom_streq(v, "true") || atom_streq(v, "yes") || atom_streq(v, "1")) return 1;
    if (atom_streq(v, "false") || atom_streq(v, "no") || atom_streq(v, "0")) return 0;
    return def;
}

static void spawn_service(const char *exec, const char *arg1) {
    char *argv[4];
    argv[0] = (char*)exec;
    int argc = 1;
    if (arg1 && arg1[0]) argv[argc++] = (char*)arg1;
    argv[argc] = NULL;
    int pid = sys_spawn(exec, argv, NULL);
    int status = 0;
    if (pid >= 0) {
        int waited = sys_wait(pid, &status);
        printf("[zinit] %s (pid %d) exited %d\n", exec, waited, status);
    } else {
        printf("[zinit] failed to spawn %s: %s\n", exec, strerror(-pid));
    }
}

static void run_config(void) {
    int fd = sys_open("/etc/zinit.ccb", 0);
    if (fd < 0) fd = sys_open("/etc/zinit.conf", 0);
    if (fd < 0) return;

    static uint8_t buf[4096];
    int n = sys_read(fd, buf, sizeof(buf) - 1);
    sys_close(fd);
    if (n <= 0) return;

    if (buf[0] != '(') {
        buf[n] = '\0';
        char *line = (char*)buf;
        while (*line) {
            char *end = line; while (*end && *end != '\n') end++;
            bool has_next = (*end == '\n'); *end = '\0';
            if (*line && *line != '#') {
                printf("zinit: spawn %s\n", line);
                char *argv[] = { line, "-i", NULL };
                int pid = sys_spawn(line, argv, NULL);
                int status = 0; int waited = sys_wait(pid, &status);
                printf("[zinit] %d exited %d\n", waited, status);
            }
            if (!has_next) break;
            line = end + 1;
        }
        return;
    }

    static csexp_node nodes[256];
    static csexp_node *stack[64];
    csexp_result r;
    if (csexp_parse(buf, (size_t)n, nodes, 256, stack, 64, &r) != CSEXP_OK || !r.root) {
        printf("zinit: bad config (%s at %u)\n", csexp_error_string(r.error), (unsigned)r.error_offset);
        return;
    }

    csexp_node *root = r.root;
    csexp_node *iter = root;
    if (root->type == CSEXP_LIST && root->first_child && atom_streq(root->first_child, "zinit")) {
        iter = root->first_child->next;
        for (csexp_node *s = iter; s; s = s->next) {
            if (s->type != CSEXP_LIST || !s->first_child) continue;
            if (!atom_streq(s->first_child, "service")) continue;
            char name[64], execp[128], args[64];
            get_field_str(s, "name", name, sizeof(name), "?");
            get_field_str(s, "exec", execp, sizeof(execp), "");
            get_field_str(s, "args", args, sizeof(args), "");
            int critical = get_field_bool(s, "critical", 0);
            if (!execp[0]) { printf("zinit: service %s missing exec\n", name); continue; }
            printf("zinit: start %s (%s)%s\n", name, execp, critical ? " [critical]" : "");
            spawn_service(execp, args[0] ? args : NULL);
        }
    } else {
        printf("zinit: unknown config root\n");
    }
}

void cmd_ls(const char *line) {
    char path[256];

    const char *input_path = line + 2;

    while (*input_path == ' ')
        input_path++;

    if (*input_path == '\0') {
        strcpy(path, "/");
    } else if (*input_path != '/') {
        path[0] = '/';
        strcpy(path + 1, input_path);
    } else {
        strcpy(path, input_path);
    }

    int fd = sys_open(path, 0);

    if (fd < 0) {
        printf("ls: could not open '%s'\n", path);
        return;
    }

    uint8_t dents[4096];

    int bytes_read =
        sys_getdents(fd, dents, sizeof(dents));

    if (bytes_read > 0) {
        for (int off = 0; off < bytes_read; ) {
            struct linux_dirent64* d = (struct linux_dirent64*)(dents + off);
            if (d->d_reclen < 19 || off + d->d_reclen > bytes_read) break;

            if (d->d_type == DT_DIR) {
                printf("\033[1;34m%s\033[0m (dir)\n", d->d_name);
            } else if (d->d_type == DT_LNK) {
                printf("\033[1;36m%s\033[0m (symlink)\n", d->d_name);
            } else {
                printf("\033[1;32m%s\033[0m\n", d->d_name);
            }
            off += d->d_reclen;
        }
    }

    sys_close(fd);
}

void cmd_touch(const char *line) {
    const char *path = line + 5; // Move pointer past "touch "

    // Skip any extra spaces between "touch" and the path
    while (*path == ' ') {
        path++;
    }

    if (*path == '\0') {
        printf("touch: missing file operand\n");
        return;
    }

    /* * In standard systems:
     * 0x0001 = O_WRONLY
     * 0x0040 = O_CREAT
     * Adjust these hex bitmasks if your custom kernel defines O_CREAT differently!
     */
    int fd = sys_open(path, 0x0001 | 0x0040); 
    
    if (fd < 0) {
        printf("touch: cannot create '%s' (error: %d)\n", path, fd);
        return;
    }

    // A standard touch on an empty or existing file finishes by closing the handle immediately
    sys_close(fd);
}

void cmd_cat(const char *path) {
    int fd = sys_open(path, 0);

    if (fd < 0) {
        printf("Could not open %s\n", path);
        return;
    }

    /* Dynamically sized buffer so files of any size are printed in full. */
    size_t cap = 4096;
    size_t len = 0;
    char *buf = malloc(cap);
    if (!buf) {
        printf("cat: out of memory\n");
        sys_close(fd);
        return;
    }

    int n;
    while ((n = sys_read(fd, buf + len, cap - len - 1)) > 0) {
        len += (size_t)n;
        if (len + 1 >= cap) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) {
                printf("cat: out of memory\n");
                free(buf);
                sys_close(fd);
                return;
            }
            buf = nb;
        }
    }

    buf[len] = '\0';
    printf("%s", buf);
    printf("\n");

    free(buf);
    sys_close(fd);
}

void cmd_mem(void) {
    struct sysinfo info;

    if (sys_sysinfo(&info) != 0) {
        printf("sysinfo failed\n");
        return;
    }

    printf("Memory usage:\n");
    printf(
        "  Total: %ld MB\n",
        info.totalram / 1024 / 1024
    );

    printf(
        "  Free:  %ld MB\n",
        info.freeram / 1024 / 1024
    );

    printf(
        "  Used:  %ld MB\n",
        (info.totalram - info.freeram)
            / 1024 / 1024
    );

    printf(
        "  Procs: %d\n",
        info.procs
    );
}

static int split_args(char *line, char **argv, int max_args) {
    int argc = 0;
    while (*line && argc < max_args) {
        while (*line == ' ') line++; // Skip leading spaces
        if (*line == '\0') break;

        argv[argc++] = line; // Pointer to start of arg

        while (*line && *line != ' ') line++; // Find end of arg

        if (*line == ' ') {
            *line = '\0'; // Terminate the arg
            line++;
        }
    }
    argv[argc] = NULL; // IMPORTANT: Always null-terminate your argv array!
    return argc;
}


static void cmd_mount(int argc, char** argv) {
    if (argc < 4) {
        printf("usage: mount <device> <fstype> <mountpoint>\n");
        printf("example: mount /dev/ahci0 fat32 /mnt\n");
        return;
    }

    const char* device = argv[1];
    const char* fstype = argv[2];
    const char* path   = argv[3];

    printf("[shell] mounting %s (%s) -> %s\n",
        device, fstype, path);

    if (mount(device, path, fstype) == -22) {
        printf("[shell] mount failed\n");
        return;
    }

    printf("[shell] mount ok\n");
}


static void cmd_rand(void) {
    char session_token[33];

    if (generate_random_b64_string(session_token, 32) != 0) {
        printf("[shell] error: failed to generate secure random string\n");
        return;
    }

    printf("%s\n", session_token);
}


int main(void) {

    printf("Hello!\n");
    printf("---------------------------------\n");
    printf("      Starting zInit v0.1.0      \n");
    printf("---------------------------------\n");

    run_config();

    zl = zline_init(
        "\033[1;34mznu\033[0m "
        "\033[1;36m/\033[0m > "
    );

    zline_set_completion_callback(
        zl,
        shell_completion
    );

    while (1) {

        char *line = zline_read(zl);

        if (!line) {
            printf("^C\n");
            continue;
        }

        while (*line == ' ')
            line++;

        if (*line == '\0')
            continue;

        if (strcmp(line, "help") == 0) {

            printf(
                "Commands:\n"
                "  help\n"
                "  ls [dir]\n"
                "  cat <file>\n"
                "  reboot\n"
                "  shutdown\n"
                "  touch <file>\n"
                "  clear\n"
                "  mem\n"
                "  echo <text>\n"
                "  exit\n"
            );

        } else if (strcmp(line, "reboot") == 0) {

            sys_reboot();

        } else if (strcmp(line, "shutdown") == 0) {

            sys_shutdown();

        } else if (strcmp(line, "clear") == 0) {

            printf("\033[2J\033[H");

        } else if (strncmp(line, "ls", 2) == 0) {

            cmd_ls(line);

        } else if (strncmp(line, "cat ", 4) == 0) {

            cmd_cat(line + 4);

        } else if (strncmp(line, "touch ", 6) == 0) { 

            cmd_touch(line);

        } else if (strcmp(line, "mem") == 0) {

            cmd_mem();

        } else if (strncmp(line, "echo ", 5) == 0) {

            printf("%s\n", line + 5);

        } else if (strcmp(line, "exit") == 0) {

            sys_shutdown();
            sys_exit(0);

        } else if (strncmp(line, "mount", 5) == 0) {
	    
	    char *argv[8];
            int argc = split_args(line, argv, 8);
	    cmd_mount(argc, argv);

        } else if (strcmp(line, "rand") == 0) {
	    
	    cmd_rand();

        } else {

            try_spawn_program(line);
        }
    }

    return 0;
}
