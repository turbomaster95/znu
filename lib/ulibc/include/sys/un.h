#ifndef _USERLIBC_SYS_UN_H
#define _USERLIBC_SYS_UN_H

#include <stddef.h>
#include <stdint.h>

#define UNIX_PATH_MAX 108

struct sockaddr_un {
    uint16_t sun_family;
    char     sun_path[UNIX_PATH_MAX];
};

#endif /* _USERLIBC_SYS_UN_H */
