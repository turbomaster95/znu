/* jell-o: Just Enough Long Longs - Object. Flat, position-fixed executable.
 * All fields are little-endian u64 ("long longs"), header = 8 * 8 = 64 bytes. */
#ifndef JO_H
#define JO_H
#include <stdint.h>

#define JO_MAGIC   0x4F4C4C454A5A4E55ULL /* bytes: "UNZJELLO" little-endian */
#define JO_VERSION 1

#define JO_F_NX_STACK  (1ULL << 0)  /* 0 = stack is NX (default) */
#define JO_F_SERVER    (1ULL << 1)  /* may register as a system server */

typedef struct jo_header {
    uint64_t magic;       /* JO_MAGIC */
    uint64_t version;     /* JO_VERSION */
    uint64_t flags;       /* JO_F_* */
    uint64_t load_vaddr;  /* page-aligned user VA the image is mapped at */
    uint64_t entry_off;   /* entry point, offset from load_vaddr */
    uint64_t image_size;  /* bytes of payload following header */
    uint64_t mem_size;    /* total mapped bytes (image + bss), >= image_size */
    uint64_t stack_size;  /* user stack bytes, 0 = kernel default */
} jo_header_t;

#define JO_MAX_IMAGE (64ULL << 20)

/* Sniff: is this buffer a jell-o image? (magic only, never the filename) */
static inline int jo_is_image(const void *buf, uint64_t size) {
    return buf && size >= sizeof(jo_header_t) &&
           ((const jo_header_t *)buf)->magic == JO_MAGIC;
}

static inline int jo_validate(const jo_header_t *h, uint64_t file_size) {
    if (file_size < sizeof *h)                    return -1;
    if (h->magic != JO_MAGIC || h->version != JO_VERSION) return -1;
    if (h->load_vaddr & 0xFFF)                    return -1;
    if (h->load_vaddr == 0 || h->mem_size > (256ULL << 20)) return -1;
    if (h->load_vaddr + h->mem_size < h->load_vaddr) return -1; /* overflow */
    if (h->load_vaddr + h->mem_size >= 0x00007FFFFFFFF000ULL) return -1;
    if (h->stack_size > (16ULL << 20)) return -1;
    if (h->image_size > JO_MAX_IMAGE || h->mem_size < h->image_size) return -1;
    if (h->image_size != file_size - sizeof *h)   return -1;
    if (h->entry_off >= h->image_size)            return -1;
    return 0;
}
#endif

