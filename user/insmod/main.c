#include <stdio.h>
#include <syscall.h>
#include <help.h>

static const char *HELP =
    "insmod\tFILE\tload a kernel module from a file\n"
    "-h, --help\t\tShow this help and exit\n";

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("insmod"); return 0; }
    if (argc < 2) { printf("usage: insmod <module.zkm>\n"); return 1; }
    const char *path = argv[1];
    int fd = sys_open(path, 0);
    if (fd < 0) { printf("insmod: cannot open %s\n", path); return 1; }
    char buf[256 * 1024];
    int n = sys_read(fd, buf, sizeof(buf));
    sys_close(fd);
    if (n <= 0) { printf("insmod: cannot read %s\n", path); return 1; }
    int ret = sys_insmod(buf, n);
    if (ret < 0) { printf("insmod: failed to load %s (err %d)\n", path, ret); return 1; }
    printf("insmod: loaded %s\n", path);
    return 0;
}
