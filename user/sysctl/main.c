// mib
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sysctl.h>

enum { VAL_STR, VAL_U32, VAL_U64 };

static const struct {
    const char *name;
    int oid[2];
    int kind;
} mib[] = {
    {"kern.ostype",    {CTL_KERN, KERN_OSTYPE},    VAL_STR},
    {"kern.osrelease", {CTL_KERN, KERN_OSRELEASE}, VAL_STR},
    {"kern.version",   {CTL_KERN, KERN_VERSION},   VAL_STR},
    {"kern.maxproc",   {CTL_KERN, KERN_MAXPROC},   VAL_U32},
    {"kern.hostname",  {CTL_KERN, KERN_HOSTNAME},  VAL_STR},
    {"kern.nprocs",    {CTL_KERN, KERN_NPROCS},    VAL_U32},
    {"vm.totalram",    {CTL_VM,   VM_TOTALRAM},    VAL_U64},
    {"vm.freeram",     {CTL_VM,   VM_FREERAM},     VAL_U64},
    {"hw.ncpu",        {CTL_HW,   HW_NCPU},        VAL_U32},
    {"hw.physmem",     {CTL_HW,   HW_PHYSMEM},     VAL_U64},
    {"hw.usermem",     {CTL_HW,   HW_USERMEM},     VAL_U64},
};

#define MIB_COUNT (sizeof(mib) / sizeof(mib[0]))

static void show(int idx) {
    char buf[256];
    size_t len = sizeof(buf);
    long r = sysctl(mib[idx].oid, 2, buf, &len, NULL, 0);
    if (r < 0) {
        printf("sysctl: %s: failed (%ld)\n", mib[idx].name, r);
        return;
    }
    if (len > 0 && len < sizeof(buf)) buf[len] = '\0';
    if (mib[idx].kind == VAL_STR) {
        printf("%s = %s\n", mib[idx].name, buf);
    } else if (mib[idx].kind == VAL_U32) {
        uint32_t v = 0;
        if (len >= sizeof(v)) memcpy(&v, buf, sizeof(v));
        printf("%s = %u\n", mib[idx].name, v);
    } else {
        uint64_t v = 0;
        if (len >= sizeof(v)) memcpy(&v, buf, sizeof(v));
        printf("%s = %llu\n", mib[idx].name, (unsigned long long)v);
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        for (unsigned i = 0; i < MIB_COUNT; i++) show(i);
        return 0;
    }

    char *eq = strchr(argv[1], '=');
    if (eq) *eq = '\0';

    int idx = -1;
    for (unsigned i = 0; i < MIB_COUNT; i++) {
        if (!strcmp(mib[i].name, argv[1])) { idx = (int)i; break; }
    }
    if (idx < 0) {
        printf("sysctl: unknown oid '%s'\n", argv[1]);
        return 1;
    }

    if (eq) {
        const char *val = eq + 1;
        size_t len = strlen(val) + 1;
        long r = sysctlbyname(mib[idx].name, NULL, NULL, val, len);
        if (r < 0) {
            printf("sysctl: %s: cannot set (%ld)\n", mib[idx].name, r);
            return 1;
        }
    }
    show(idx);
    return 0;
}
