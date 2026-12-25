#ifndef _UACCESS_H
#define _UACCESS_H

#include <stddef.h>
#include <stdint.h>

// MI, 0 on success, -EFAULT on failure.
int takein(void *kdst, const void *usrc, size_t len); // take into the kernel
int takeout(void *udst, const void *ksrc, size_t len); // take out into userspace
int user_range_ok(const void *uaddr, size_t len);

// Bounded NUL-terminated string helpers.
int takein_str(char *kdst, const char *usrc, size_t max_len);
int takeout_str(char *udst, const char *ksrc, size_t max_len);

#endif
