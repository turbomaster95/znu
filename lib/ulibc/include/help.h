#ifndef _HELP_H
#define _HELP_H

#include <string.h>
#include <zipc.h>
#include <stdio.h>


static inline void help_register(const char *spec)
{
    long h = zipc_lookup("helpd");
    if (h < 0) return;
    struct zipc_msg m = ZIPC_MSG(1);
    m.data = (uint64_t)spec;
    m.data_len = (uint32_t)strlen(spec) + 1;
    struct zipc_msg r = ZIPC_MSG(0);
    (void)zipc_call((zipc_t)h, &m, &r, 500);
    zipc_close((zipc_t)h);
}

static inline int help_show(const char *name)
{
    long h = zipc_lookup("helpd");
    if (h < 0) { printf("%s: helpd not running\n", name); return -1; }
    static char out[ZIPC_MAX_DATA];
    struct zipc_msg m = ZIPC_MSG(2);
    m.data = (uint64_t)name;
    m.data_len = (uint32_t)strlen(name) + 1;
    struct zipc_msg r = ZIPC_MSG(0);
    r.data = (uint64_t)out;
    r.data_len = (uint32_t)sizeof(out) - 1;
    long rc = zipc_call((zipc_t)h, &m, &r, 1000);
    zipc_close((zipc_t)h);
    if (rc < 0 || r.label != 0) { printf("%s: no help page\n", name); return -1; }
    uint32_t n = r.data_len;
    if (n >= sizeof(out)) n = sizeof(out) - 1;
    out[n] = '\0';
    printf("%s", out);
    return 0;
}

static inline int help_wants(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) return 1;
    }
    return 0;
}

#endif
