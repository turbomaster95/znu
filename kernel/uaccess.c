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

int user_range_ok(const void *uaddr, size_t len) {
        return uaccess_range_valid((uintptr_t)uaddr, len);
}

int takein_str(char *kdst, const char *usrc, size_t max_len) {
        if (!kdst || !usrc || max_len == 0)
                return -EFAULT;
        for (size_t i = 0; i < max_len; i++) {
                char c;
                int r = takein(&c, usrc + i, 1);
                if (r < 0) return r;
                kdst[i] = c;
                if (c == '\0') return 0;
        }
        kdst[max_len - 1] = '\0';
        return -ENAMETOOLONG;
}

int takeout_str(char *udst, const char *ksrc, size_t max_len) {
        if (!udst || !ksrc || max_len == 0)
                return -EFAULT;
        for (size_t i = 0; i < max_len; i++) {
                int r = takeout(udst + i, ksrc + i, 1);
                if (r < 0) return r;
                if (ksrc[i] == '\0') return 0;
        }
        return -ENAMETOOLONG;
}
