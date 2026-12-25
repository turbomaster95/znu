#include <stdint.h>
#include <stddef.h>
#include <prelude.h>
#include <proc.h>
#include <page.h>

#define USER_ADDR_LIMIT 0x0000800000000000ULL

int arch_user_range_ok(uintptr_t addr, size_t len) {
    if (!addr || !len) return 0;
    if (addr >= USER_ADDR_LIMIT || len > USER_ADDR_LIMIT - addr) return 0;
    if (!current_process || !current_process->pml4) return 1;
    uintptr_t end = addr + len;
    for (uintptr_t p = addr & ~(uintptr_t)0xFFF; p < end; p += 4096) {
        if (!vmm_virt_to_phys(current_process->pml4, p)) return 0;
    }
    return 1;
}

static void x86_user_copy(void *dst, const void *src, size_t len) {
    stac();
    asm volatile("cld\n\trep movsb"
                 : "+D"(dst), "+S"(src), "+c"(len)
                 : : "memory", "cc");
    clac();
}

int arch_takein(void *kdst, const void *usrc, size_t len) {
    x86_user_copy(kdst, usrc, len);
    return 0;
}

int arch_takeout(void *udst, const void *ksrc, size_t len) {
    x86_user_copy(udst, ksrc, len);
    return 0;
}
