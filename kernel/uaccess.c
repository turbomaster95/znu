#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <znu/uaccess.h>

static int uaccess_range_valid(uintptr_t addr, size_t len) {
        if (len == 0)
                return 1;
        if (addr > UINTPTR_MAX - len)
                return 0;
        return arch_user_range_ok(addr, len);
}

int __attribute__((weak)) arch_user_range_ok(uintptr_t addr, size_t len) {
        (void)len;
        if (addr == 0)
                return 0;
        if ((addr >> 47) != 0)
                return 0;
        return 1;
}

int __attribute__((weak)) arch_takein(void *kdst, const void *usrc, size_t len) {
        memcpy(kdst, usrc, len);
        return 0;
}

int __attribute__((weak)) arch_takeout(void *udst, const void *ksrc, size_t len) {
        memcpy(udst, ksrc, len);
        return 0;
}

// Brings userspace data into kernelspace
int takein(void *kdst, const void *usrc, size_t len) {
        if (len == 0)
                return 0;
        if (!kdst || !usrc)
                return -EFAULT;
        if (!uaccess_range_valid((uintptr_t)usrc, len))
                return -EFAULT;
        if (arch_takein(kdst, usrc, len) != 0)
                return -EFAULT;
        return 0;
}

// Returns kernelspace data into userspace
int takeout(void *udst, const void *ksrc, size_t len) {
        if (len == 0)
                return 0;
        if (!udst || !ksrc)
                return -EFAULT;
        if (!uaccess_range_valid((uintptr_t)udst, len))
                return -EFAULT;
        if (arch_takeout(udst, ksrc, len) != 0)
                return -EFAULT;
        return 0;
}
