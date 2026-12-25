/*
 * elfd - userspace ELF loader daemon.
 *
 * The kernel keeps only the jell-o loader. For ELF images sys_spawn/sys_execve
 * send a zipc request here; we parse the ELF, build the image with proc_*
 * syscalls, then either start it (spawn) or reply with a staged handle for the
 * kernel to commit over the exec'ing process.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <zipc.h>
#include <znu_syscalls.h>

extern int elfd_load_elf(const char *path, char **argv, char **envp,
                         int for_exec, uint64_t *out);

/* Packed request: path\0 argv\0..\0 \0 envp\0..\0 \0 */
static int unpack_args(uint8_t *b, uint32_t len,
                       char **path, char ***argv, char ***envp)
{
    uint32_t off = 0;
    *path = (char *)b;
    while (off < len && b[off]) off++;
    if (off >= len) return -1;
    off++;

    char **av = malloc(sizeof(char *) * 64);
    char **ev = malloc(sizeof(char *) * 64);
    if (!av || !ev) { free(av); free(ev); return -1; }

    int argc = 0;
    while (off < len && b[off]) {
        if (argc >= 62) goto bad;
        av[argc++] = (char *)(b + off);
        while (off < len && b[off]) off++;
        if (off >= len) goto bad;
        off++;
    }
    if (off >= len) goto bad;
    av[argc] = NULL;
    off++;

    int envc = 0;
    while (off < len && b[off]) {
        if (envc >= 62) goto bad;
        ev[envc++] = (char *)(b + off);
        while (off < len && b[off]) off++;
        if (off >= len) goto bad;
        off++;
    }
    ev[envc] = NULL;

    *argv = av;
    *envp = ev;
    return 0;
bad:
    free(av); free(ev);
    return -1;
}

static int handle(void *ctx, const struct zipc_msg *req, struct zipc_msg *rep)
{
    (void)ctx;
    uint64_t out = 0;
    long result = -22; /* -EINVAL */

    if ((req->label == ZNU_ELFD_SPAWN || req->label == ZNU_ELFD_EXEC) &&
        req->data_len && req->data) {
        char *path = NULL, **argv = NULL, **envp = NULL;
        if (unpack_args((uint8_t *)(uintptr_t)req->data, req->data_len,
                        &path, &argv, &envp) == 0) {
            result = elfd_load_elf(path, argv, envp,
                                   req->label == ZNU_ELFD_EXEC, &out);
            free(argv);
            free(envp);
        } else {
            result = -7;
        }
    } else {
        printf("elfd: invalid request\n");
    }

    rep->label = (uint64_t)result;
    rep->w[0] = out;
    rep->w[1] = 0;
    printf("elfd: handle: sending reply label=%llu w[0]=%llu data_len=%u\n", (unsigned long long)rep->label, (unsigned long long)rep->w[0], rep->data_len);
    return 0;
}

int main(void)
{
    /* Daemonize: fork and let parent exit so zinit can continue. */
    pid_t pid = fork();
    if (pid < 0) {
        printf("elfd: fork failed\n");
        return 1;
    }
    if (pid != 0) {
        while (zipc_lookup("elfd") < 0) { }
        printf("elfd: ready (ELF loader service), daemon pid=%d\n", pid);
        return 0;
    }

    printf("elfd: daemon started (pid=%d)\n", getpid());

    long port = zipc_port();
    if (port < 0) {
        printf("elfd: zipc_port failed (%ld)\n", port);
        return 1;
    }
    if (zipc_register(port, "elfd") < 0) {
        printf("elfd: failed to register name\n");
        return 1;
    }
    printf("elfd: registered port\n");

    static char buf[ZIPC_MAX_DATA];
    zipc_serve((zipc_t)port, handle, NULL, buf, sizeof buf);
    return 0;
}
