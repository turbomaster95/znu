#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <zipc.h>
#include <help.h>

static const char *HELP =
    "ipcdemo\t\tdemo: zipc calc service (forks client/server)\n"
    "-h, --help\t\tShow this help and exit\n";

enum { OP_ADD = 1, OP_UPPER = 2, OP_QUIT = 3 };

static int handle(void *ctx, const struct zipc_msg *req, struct zipc_msg *rep)
{
    (void)ctx;
    rep->label = 0;
    switch (req->label) {
    case OP_ADD:   rep->w[0] = req->w[0] + req->w[1]; return 0;
    case OP_UPPER: {
        static char out[64];
        uint32_t n = req->data_len < sizeof out ? req->data_len : sizeof out;
        const char *in = (const char *)req->data;
        for (uint32_t i = 0; i < n; i++) out[i] = (in[i] >= 'a' && in[i] <= 'z') ? in[i] - 32 : in[i];
        rep->data = (uint64_t)out; rep->data_len = n;
        return 0;
    }
    case OP_QUIT:  return 1;
    default:       rep->label = (uint64_t)-1; return 0;
    }
}

int main(int argc, char **argv)
{
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("ipcdemo"); return 0; }
    (void)argc; (void)argv;
    long port = zipc_port();
    if (port < 0 || zipc_register(port, "demo.calc") < 0) { printf("ipcdemo: setup failed\n"); return 1; }
    if (fork() == 0) {
        long svc = zipc_lookup("demo.calc");
        if (svc < 0) { printf("client: lookup failed (%ld)\n", svc); return 1; }
        struct zipc_msg m = ZIPC_MSG(OP_ADD);
        m.w[0] = 40; m.w[1] = 2;
        long r = zipc_call(svc, &m, &m, ZIPC_FOREVER);
        printf("client: 40 + 2 = %lu (r=%ld)\n", (unsigned long)m.w[0], r);
        char text[] = "hello zipc", back[32];
        struct zipc_msg u = ZIPC_MSG(OP_UPPER);
        u.data = (uint64_t)text; u.data_len = sizeof text;
        struct zipc_msg ur = ZIPC_MSG(0);
        ur.data = (uint64_t)back; ur.data_len = sizeof back;
        r = zipc_call(svc, &u, &ur, ZIPC_FOREVER);
        printf("client: upper -> \"%s\" (r=%ld)\n", back, r);
        struct zipc_msg q = ZIPC_MSG(OP_QUIT);
        zipc_call(svc, &q, &q, ZIPC_FOREVER);
        return 0;
    }
    char buf[ZIPC_MAX_DATA];
    zipc_serve(port, handle, NULL, buf, sizeof buf);
    wait(NULL);
    printf("ipcdemo: done\n");
    return 0;
}
