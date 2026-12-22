//
// * elf_load.c - userspace ELF loader for elfd.
// *
// * No kernel headers, no direct PML4/HHDM access: the image is assembled in a
// * staged process through the proc_* syscalls, then either started (spawn) or
// * handed back to the kernel as a handle (exec).
//
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#include <proc.h>

// Minimal ELF64 definitions (keep independent of the kernel's elf.h).
typedef struct {
    unsigned char e_ident[16];
    uint16_t e_type, e_machine;
    uint32_t e_version;
    uint64_t e_entry, e_phoff, e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
} Ehdr;

typedef struct {
    uint32_t p_type, p_flags;
    uint64_t p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align;
} Phdr;

#define ET_EXEC        2
#define ET_DYN         3
#define EM_X86_64      62
#define PT_LOAD        1
#define PT_TLS         4
#define PT_GNU_RELRO   0x6474e552u
#define PF_X           1
#define PF_W           2
#define PF_R           4

#define STACK_BASE  0x00007ffff0000000ULL
#define STACK_PAGES 64
#define STACK_TOP   (STACK_BASE + ((uint64_t)STACK_PAGES << 12))
#define TLS_BASE    0x00007ffff6000000ULL

#ifndef AT_NULL
#define AT_NULL 0
#endif
#define AT_PHDR      3
#define AT_PHENT     4
#define AT_PHNUM     5
#define AT_PAGESZ    6
#define AT_BASE      7
#define AT_FLAGS     8
#define AT_ENTRY     9
#define AT_UID      11
#define AT_EUID     12
#define AT_GID      13
#define AT_EGID     14
#define AT_CLKTCK   17
#define AT_HWCAP    16
#define AT_PLATFORM 15
#define AT_SECURE   23
#define AT_RANDOM   25
#define AT_EXECFN   31

#define PUSH_AUXV(buf, sp, t, v) do {       \
    (sp) -= 8; *(uint64_t*)((buf) + (sp)) = (uint64_t)(v); \
    (sp) -= 8; *(uint64_t*)((buf) + (sp)) = (uint64_t)(t); \
} while (0)


static uint8_t *read_whole_file(const char *path, uint64_t *size_out)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;

    struct stat st;
    if (fstat(fd, &st) < 0 || st.st_size <= 0) {
        close(fd);
        return NULL;
    }

    uint64_t cap = (uint64_t)st.st_size;
    uint8_t *buf = malloc((size_t)cap);
    if (!buf) {
        close(fd);
        return NULL;
    }

    uint64_t len = 0;
    while (len < cap) {
        uint64_t remaining = cap - len;
        size_t chunk = remaining < 4096 ? (size_t)remaining : 4096;
        long n = read(fd, buf + len, chunk);
        if (n < 0) { free(buf); close(fd); return NULL; }
        if (n == 0) break;
        len += (uint64_t)n;
    }

    close(fd);
    *size_out = len;
    return buf;
}


static void push_bytes(uint8_t *buf, uintptr_t *sp, const void *src, size_t n)
{
    *sp -= n;
    *sp &= ~7ULL;
    memcpy(buf + *sp, src, n);
}

static void push_u64(uint8_t *buf, uintptr_t *sp, uint64_t v)
{
    push_bytes(buf, sp, &v, sizeof v);
}

// Build the initial process stack in a local buffer, then copy it into the
// * staged process with proc_map(). Returns the final user-space RSP.
static uintptr_t build_stack(int h, char **argv, char **envp,
                             uintptr_t entry, uintptr_t phdr,
                             uint16_t phentsize, uint16_t phnum,
                             const char *execfn)
{
    enum { BUFSIZE = 32768 };
    uint8_t *buf = malloc(BUFSIZE);
    if (!buf) {
        printf("elfd: build_stack malloc failed\n");
        return 0;
    }
    uintptr_t sp = BUFSIZE;

    int argc = 0, envc = 0;
    if (argv) while (argv[argc]) argc++;
    if (envp) while (envp[envc]) envc++;

    uint64_t *uenvp = malloc(sizeof(uint64_t) * (envc + 1));
    uint64_t *uargv = malloc(sizeof(uint64_t) * (argc + 1));
    if (!uenvp || !uargv) { free(buf); free(uenvp); free(uargv); printf("elfd: build_stack uargv malloc failed\n"); return 0; }

    for (int i = envc - 1; i >= 0; i--) {
        size_t len = strlen(envp[i]) + 1;
        push_bytes(buf, &sp, envp[i], len);
        uenvp[i] = STACK_TOP - (BUFSIZE - sp);
    }
    uenvp[envc] = 0;

    for (int i = argc - 1; i >= 0; i--) {
        size_t len = strlen(argv[i]) + 1;
        push_bytes(buf, &sp, argv[i], len);
        uargv[i] = STACK_TOP - (BUFSIZE - sp);
    }
    uargv[argc] = 0;

    uint64_t u_execfn = 0;
    if (execfn) {
        size_t len = strlen(execfn) + 1;
        push_bytes(buf, &sp, execfn, len);
        u_execfn = STACK_TOP - (BUFSIZE - sp);
    }

    const char platform[] = "x86_64";
    push_bytes(buf, &sp, platform, sizeof platform);
    uint64_t u_platform = STACK_TOP - (BUFSIZE - sp);

    uint64_t random[2] = { 0x123456789abcdef0ULL, 0xfedcba9876543210ULL };
    push_bytes(buf, &sp, random, sizeof random);
    uint64_t u_random = STACK_TOP - (BUFSIZE - sp);

    int n_auxv = 17 + (u_execfn ? 1 : 0);
    int total_slots = n_auxv + (envc + 1) + (argc + 1) + 1;
    if (total_slots & 1) sp -= 8;
    sp &= ~0xFULL;

    PUSH_AUXV(buf, sp, AT_NULL,    0);
    PUSH_AUXV(buf, sp, AT_PLATFORM, u_platform);
    if (u_execfn) PUSH_AUXV(buf, sp, AT_EXECFN, u_execfn);
    PUSH_AUXV(buf, sp, AT_RANDOM,  u_random);
    PUSH_AUXV(buf, sp, AT_SECURE,  0);
    PUSH_AUXV(buf, sp, AT_EGID,    0);
    PUSH_AUXV(buf, sp, AT_GID,     0);
    PUSH_AUXV(buf, sp, AT_EUID,    0);
    PUSH_AUXV(buf, sp, AT_UID,     0);
    PUSH_AUXV(buf, sp, AT_CLKTCK,  100);
    PUSH_AUXV(buf, sp, AT_FLAGS,   0);
    PUSH_AUXV(buf, sp, AT_BASE,    0);
    PUSH_AUXV(buf, sp, AT_HWCAP,   0);
    PUSH_AUXV(buf, sp, AT_PAGESZ,  4096);
    PUSH_AUXV(buf, sp, AT_ENTRY,   entry);
    PUSH_AUXV(buf, sp, AT_PHENT,   phentsize);
    PUSH_AUXV(buf, sp, AT_PHNUM,   phnum);
    PUSH_AUXV(buf, sp, AT_PHDR,    phdr);

    push_u64(buf, &sp, 0);
    for (int i = envc - 1; i >= 0; i--) push_u64(buf, &sp, uenvp[i]);
    push_u64(buf, &sp, 0);
    for (int i = argc - 1; i >= 0; i--) push_u64(buf, &sp, uargv[i]);
    push_u64(buf, &sp, (uint64_t)argc);

    uint64_t rsp = STACK_TOP - (BUFSIZE - sp);
    uint64_t bytes = BUFSIZE - sp;

    if (proc_map(h, STACK_BASE, (uint64_t)STACK_PAGES * 4096,
                 PROC_PROT_READ | PROC_PROT_WRITE, NULL, 0) < 0) {
        rsp = 0;
    } else if (proc_map(h, rsp, bytes, PROC_PROT_READ | PROC_PROT_WRITE,
                      buf + sp, bytes) < 0) {
        rsp = 0;
    }

    free(uenvp); free(uargv); free(buf);
    return (uintptr_t)rsp;
}

//
// * Load an ELF file into a staged process.
// * for_exec == 0: start it, *out = pid.
// * for_exec != 0: leave staged, *out = proc handle for kernel exec handoff.
// * Returns 0 or -errno.
//
int elfd_load_elf(const char *path, char **argv, char **envp,
                  int for_exec, uint64_t *out)
{
    uint64_t size = 0;
    uint8_t *data = read_whole_file(path, &size);
    if (!data) {
        printf("elfd: read_whole_file failed\n");
        return -ENOENT;
    }

    int ret = -ENOEXEC;
    int h = -1;

    if (size < sizeof(Ehdr)) {
        goto done;
    }
    Ehdr *eh = (Ehdr *)data;
    if (memcmp(eh->e_ident, "\177ELF", 4) || eh->e_ident[4] != 2 ||
        eh->e_machine != EM_X86_64 ||
        (eh->e_type != ET_EXEC && eh->e_type != ET_DYN)) {
        goto done;
    }
    if (!eh->e_phnum || eh->e_phentsize < sizeof(Phdr)) {
        goto done;
    }

    Phdr *ph = (Phdr *)(data + eh->e_phoff);
    if ((uint64_t)eh->e_phoff + (uint64_t)eh->e_phnum * eh->e_phentsize > size) {
        goto done;
    }

    uint64_t bias = (eh->e_type == ET_DYN) ? 0x0000555555540000ULL : 0;
    h = proc_new();
    if (h < 0) { 
        ret = h; 
        goto done; 
    }

    uint64_t relro_start = 0, relro_end = 0;
    uint64_t tls_off = 0, tls_filesz = 0, tls_memsz = 0;

    for (int i = 0; i < eh->e_phnum; i++) {
        Phdr *p = (Phdr *)((uint8_t *)ph + i * eh->e_phentsize);
        if (p->p_type == PT_GNU_RELRO) {
            relro_start = bias + p->p_vaddr;
            relro_end = relro_start + p->p_memsz;
            continue;
        }
        if (p->p_type == PT_TLS) {
            tls_off = p->p_offset;
            tls_filesz = p->p_filesz;
            tls_memsz = p->p_memsz;
            continue;
        }
        if (p->p_type != PT_LOAD) continue;
        if (p->p_filesz > p->p_memsz || p->p_offset + p->p_filesz > size) {
            goto fail;
        }

        uint64_t prot = PROC_PROT_READ;
        if (p->p_flags & PF_W) prot |= PROC_PROT_WRITE;
        if (p->p_flags & PF_X) prot |= PROC_PROT_EXEC;

        uint64_t vaddr = bias + p->p_vaddr;
        uint64_t map_start = vaddr & ~0xFFFULL;
        uint64_t map_len = ((vaddr + p->p_memsz + 0xFFFULL) & ~0xFFFULL) - map_start;

        if (proc_map(h, map_start, map_len, prot, NULL, 0) < 0) {
            goto fail;
        }
        if (p->p_filesz &&
            proc_map(h, vaddr, p->p_filesz, prot, data + p->p_offset,
                     p->p_filesz) < 0) {
            goto fail;
        }
    }

    if (relro_end > relro_start &&
        proc_protect(h, relro_start, relro_end - relro_start,
                     PROC_PROT_READ) < 0) {
        goto fail;
    }

    if (tls_memsz) {
        uint64_t total = (tls_memsz + 16 + 0xFFFULL) & ~0xFFFULL;
        if (proc_map(h, TLS_BASE, total, PROC_PROT_READ | PROC_PROT_WRITE,
                     NULL, 0) < 0) {
            goto fail;
        }
        if (tls_filesz &&
            proc_map(h, TLS_BASE, tls_filesz, PROC_PROT_READ | PROC_PROT_WRITE,
                     data + tls_off, tls_filesz) < 0) {
            goto fail;
        }
        uint64_t tcb = TLS_BASE + ((tls_memsz + 7) & ~7ULL);
        uint64_t self[2] = { tcb, 0 };
        if (proc_map(h, tcb, 16, PROC_PROT_READ | PROC_PROT_WRITE,
                     self, 16) < 0) {
            goto fail;
        }
        if (proc_set_tls(h, tcb) < 0) {
            goto fail;
        }
    }

    uintptr_t rsp = build_stack(h, argv, envp,
                                bias + eh->e_entry,
                                bias + eh->e_phoff,
                                eh->e_phentsize, eh->e_phnum,
                                (argv && argv[0]) ? argv[0] : path);
    if (!rsp) {
        goto fail;
    }

    uint64_t brk = 0;
    for (int i = 0; i < eh->e_phnum; i++) {
        Phdr *p = (Phdr *)((uint8_t *)ph + i * eh->e_phentsize);
        if (p->p_type == PT_LOAD) {
            uint64_t end = bias + p->p_vaddr + p->p_memsz;
            if (end > brk) brk = end;
        }
    }
    brk = (brk + 0xFFFULL) & ~0xFFFULL;

    if (proc_set_meta(h, bias + eh->e_entry, (uint64_t)rsp, brk,
                      (argv && argv[0]) ? argv[0] : path) < 0) {
        goto fail;
    }

    if (for_exec) {
        *out = (uint64_t)h;           // kernel commits this handle
    } else {
        long pid = proc_start(h);
        if (pid < 0) { 
            ret = (int)pid; 
            goto fail; 
        }
        *out = (uint64_t)pid;
    }
    ret = 0;
    goto done;

fail:
    if (h >= 0) {
        proc_destroy(h);
    }
done:
    free(data);
    return ret;
}
