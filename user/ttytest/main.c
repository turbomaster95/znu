#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <help.h>

static const char *HELP =
    "ttytest\t\texercise tty read/write and ioctl\n"
    "-h, --help\t\tShow this help and exit\n";

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("ttytest"); return 0; }
    (void)argc; (void)argv;
    printf("ttytest: fd 0=%d 1=%d 2=%d\n", isatty(0), isatty(1), isatty(2));
    printf("Type a line (will echo back):\n");
    char buf[128];
    int n = read(0, buf, sizeof(buf) - 1);
    if (n < 0) { printf("ttytest: read failed %d\n", n); return 1; }
    buf[n] = '\0';
    printf("got %d bytes: %s\n", n, buf);

    struct termios t;
    if (ioctl(0, TCGETS, &t) == 0) {
        printf("termios: iflag=%x oflag=%x cflag=%x lflag=%x\n", t.c_iflag, t.c_oflag, t.c_cflag, t.c_lflag);
    } else {
        printf("TCGETS ioctl failed\n");
    }
    return 0;
}
