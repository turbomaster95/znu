#include <stdio.h>
#include <string.h>
#include <syscall.h>
#include <help.h>

static const char *HELP =
    "ls\t[FILE]\tlist directory contents\n"
    "-h, --help\t\tShow this help and exit\n";

int main(int argc, char** argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("ls"); return 0; }

    char path[256];
    if (argc < 2) strcpy(path, "/");
    else strcpy(path, argv[1]);

    int fd = sys_open(path, 0);
    if (fd < 0) { printf("ls: cannot access '%s': No such file or directory\n", path); return 1; }

    uint8_t dents[4096];
    int bytes_read;
    while ((bytes_read = sys_getdents(fd, dents, sizeof(dents))) > 0) {
        for (int off = 0; off < bytes_read; ) {
            struct linux_dirent64* d = (struct linux_dirent64*)(dents + off);
            if (d->d_reclen < 19 || off + d->d_reclen > bytes_read) break;
            if (d->d_type == DT_DIR) printf("\033[1;34m%s\033[0m (dir)\n", d->d_name);
            else if (d->d_type == DT_LNK) printf("\033[1;36m%s\033[0m (symlink)\n", d->d_name);
            else printf("\033[1;32m%s\033[0m\n", d->d_name);
            off += d->d_reclen;
        }
    }
    return 0;
}
