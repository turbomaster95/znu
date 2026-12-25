#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <sysctl.h>
#include <help.h>

static const char *HELP =
    "sysctl\t[-a] [name[=value] ...]\tget or set kernel state (bsd-style sysctl)\n"
    "-a\t\tList all variables\n"
    "-h, --help\t\tShow this help and exit\n";

enum { VAL_STR, VAL_U32, VAL_U64 };

static const struct {
    const char *name;
    int oid[2];
    int kind;
    int ro;
} mib[] = {
    {"kern.ostype",    {CTL_KERN, KERN_OSTYPE},    VAL_STR, 1},
    {"kern.osrelease", {CTL_KERN, KERN_OSRELEASE}, VAL_STR, 1},
    {"kern.version",   {CTL_KERN, KERN_VERSION},   VAL_STR, 1},
    {"kern.maxproc",   {CTL_KERN, KERN_MAXPROC},   VAL_U32, 1},
    {"kern.hostname",  {CTL_KERN, KERN_HOSTNAME},  VAL_STR, 0},
    {"kern.nprocs",    {CTL_KERN, KERN_NPROCS},    VAL_U32, 1},
    {"vm.totalram",    {CTL_VM,   VM_TOTALRAM},    VAL_U64, 1},
    {"vm.freeram",     {CTL_VM,   VM_FREERAM},     VAL_U64, 1},
    {"hw.ncpu",        {CTL_HW,   HW_NCPU},        VAL_U32, 1},
    {"hw.physmem",     {CTL_HW,   HW_PHYSMEM},     VAL_U64, 1},
    {"hw.usermem",     {CTL_HW,   HW_USERMEM},     VAL_U64, 1},
};
#define MIB_COUNT (sizeof(mib) / sizeof(mib[0]))

static int show_one(int idx) {
    char buf[256];
    size_t len = sizeof(buf);
    long r = sysctl(mib[idx].oid, 2, buf, &len, NULL, 0);
    if (r < 0) {
        printf("sysctl: %s: %s\n", mib[idx].name, strerror((int)-r));
        return 1;
    }
    if (len > 0 && len < sizeof(buf)) buf[len] = '\0';
    if (mib[idx].kind == VAL_STR) {
        printf("%s = %s\n", mib[idx].name, buf);
    } else if (mib[idx].kind == VAL_U32) {
        uint32_t v = 0; if (len >= sizeof(v)) memcpy(&v, buf, sizeof(v));
        printf("%s = %u\n", mib[idx].name, v);
    } else {
        uint64_t v = 0; if (len >= sizeof(v)) memcpy(&v, buf, sizeof(v));
        printf("%s = %llu\n", mib[idx].name, (unsigned long long)v);
    }
    return 0;
}

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("sysctl"); return 0; }

    if (argc < 2 || (argc == 2 && !strcmp(argv[1], "-a"))) {
        for (unsigned i = 0; i < MIB_COUNT; i++) show_one((int)i);
        return 0;
    }

    int rc = 0;
    for (int a = 1; a < argc; a++) {
        char *arg = argv[a];
        char *eq = strchr(arg, '=');
        char name[96];
        if (eq) {
            size_t n = (size_t)(eq - arg);
            if (n >= sizeof(name)) n = sizeof(name) - 1;
            memcpy(name, arg, n); name[n] = '\0';
        } else {
            strncpy(name, arg, sizeof(name)-1); name[sizeof(name)-1] = '\0';
        }

        int idx = -1;
        for (unsigned i = 0; i < MIB_COUNT; i++) {
            if (!strcmp(mib[i].name, name)) { idx = (int)i; break; }
        }
        if (idx < 0) { printf("sysctl: unknown oid '%s'\n", name); rc = 1; continue; }

        if (eq) {
            if (mib[idx].ro) {
                printf("sysctl: %s: read only\n", name);
                rc = 1; continue;
            }
            const char *val = eq + 1;
            size_t len = strlen(val) + 1;
            long r = sysctlbyname(name, NULL, NULL, val, len);
            if (r < 0) {
                printf("sysctl: %s: %s\n", name, strerror((int)-r));
                rc = 1; continue;
            }
        }
        if (show_one(idx)) rc = 1;
    }
    return rc;
}
