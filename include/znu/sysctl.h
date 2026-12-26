#ifndef _ZNU_SYSCTL_H
#define _ZNU_SYSCTL_H

#include <stddef.h>

#define SYSCTL_MAXNAME  4
#define SYSCTL_MAXVAL   128

#define SYSCTL_STR  1
#define SYSCTL_INT  2
#define SYSCTL_U64  3
#define SYSCTL_DYN  4

typedef struct sysctl_entry {
    const int oid[SYSCTL_MAXNAME];
    unsigned oidlen;
    const char *name;
    int kind;
    const void *ptr;
    size_t len;
    size_t (*get)(char *buf, size_t cap);
    int (*set)(char *buf, size_t cap);
} sysctl_entry_t;

const sysctl_entry_t *find_by_oid(const int *oid, unsigned len);
const sysctl_entry_t *find_by_name(const char *name);
ssize_t sysctl_read_by_name(const char *name, void *buf, size_t cap);

#endif
