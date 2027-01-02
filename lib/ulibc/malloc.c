#include <stdlib.h>
#include <syscall.h>

#define ALIGN16(x) ((x + 15) & ~15)

static uintptr_t heap_end = 0;

// Allocation header: stores the original (unaligned) size before the user ptr.
typedef struct {
    size_t size;
} malloc_hdr;

void* malloc(size_t size) {
    if (size == 0) return NULL;

    size_t total = ALIGN16(sizeof(malloc_hdr) + size);
    uintptr_t current_brk;
    __asm__ volatile ("syscall" : "=a"(current_brk) : "a"(12), "D"(0) : "rcx", "r11", "memory");

    // If brk(0) returns 0, the process heap hasn't been initialized
    // (brk_start was never set). Try to establish an initial break to
    // avoid a NULL pointer dereference below.
    if (current_brk == 0) {
        uintptr_t initial_brk = 0x10000000ULL;  // 256MB, stays clear of NULL page
        __asm__ volatile ("syscall" : "=a"(current_brk) : "a"(12), "D"(initial_brk)
                          : "rcx", "r11", "memory");
        if (current_brk == (uintptr_t)-1 || current_brk == 0)
            return NULL;
    }

    uintptr_t next_brk = current_brk + total;
    uintptr_t ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"(12), "D"(next_brk) : "rcx", "r11", "memory");
    if (ret == (uintptr_t)-1) return NULL;

    malloc_hdr *hdr = (malloc_hdr*)current_brk;
    hdr->size = size;
    return (void*)(current_brk + sizeof(malloc_hdr));
}

void free(void* ptr) {
    // Stub: bump allocator doesn't support free
}

void* calloc(size_t nmemb, size_t size) {
    size_t total = nmemb * size;
    void* ptr = malloc(total);
    if (ptr) {
        for (size_t i = 0; i < total; i++) ((char*)ptr)[i] = 0;
    }
    return ptr;
}

void* realloc(void* ptr, size_t size) {
    if (!ptr) return malloc(size);
    if (size == 0) {
        free(ptr);
        return NULL;
    }

    malloc_hdr *hdr = (malloc_hdr*)((uintptr_t)ptr - sizeof(malloc_hdr));
    size_t old_size = hdr->size;

    if (size <= old_size) {
        // Shrink: just update the header, keep the same pointer
        hdr->size = size;
        return ptr;
    }

    // Grow: allocate new, copy min(old_size, size), free old (no-op for bump)
    void* new_ptr = malloc(size);
    if (new_ptr) {
        size_t copy = (old_size < size) ? old_size : size;
        __builtin_memcpy(new_ptr, ptr, copy);
    }
    return new_ptr;
}
