//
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
#define PT_DYNAMIC     2
#define PT_INTERP      3
#define PT_TLS         4
#define PT_PHDR        6
#define PT_GNU_RELRO   0x6474e552u
#define PF_X           1
#define PF_W           2
#define PF_R           4

/* ELF64 dynamic entry. */
typedef struct {
    int64_t d_tag;
    union {
        uint64_t d_val;
        uint64_t d_ptr;
    } d_un;
} Dyn;

#define DT_NULL            0
#define DT_INIT_ARRAY     25
#define DT_INIT_ARRAYSZ   27
#define DT_PREINIT_ARRAY  32
#define DT_PREINIT_ARRAYSZ 33

typedef struct {
    uint64_t init_array;       /* virtual address of DT_INIT_ARRAY */
    uint64_t init_array_sz;    /* byte size of DT_INIT_ARRAYSZ */
    uint64_t preinit_array;    /* virtual address of DT_PREINIT_ARRAY */
    uint64_t preinit_array_sz; /* byte size of DT_PREINIT_ARRAYSZ */
    int      has_dynamic;      /* PT_DYNAMIC was found and parsed */
} dynamic_info_t;

/* Translate a virtual address from the loaded image back into a pointer
 * into elfd's own `data` buffer. NULL if not backed by a mapped segment. */
static uint8_t *vaddr_to_file(const uint8_t *data, uint64_t size, Ehdr *eh,
                              Phdr *ph, uint64_t bias, uint64_t vaddr)
{
    int i;
    for (i = 0; i < eh->e_phnum; i++) {
        Phdr *p = (Phdr *)((uint8_t *)ph + (uint64_t)i * eh->e_phentsize);
        if (p->p_type != PT_LOAD) continue;
        uint64_t seg_vaddr = bias + p->p_vaddr;
        if (vaddr < seg_vaddr || vaddr >= seg_vaddr + p->p_memsz)
            continue;
        if (p->p_offset + p->p_filesz > size)
            return NULL;
        /* Only the file-backed portion is readable in elfd's buffer. */
        if (vaddr >= seg_vaddr + p->p_filesz)
            return NULL;
        return (uint8_t *)data + p->p_offset + (vaddr - seg_vaddr);
    }
    return NULL;
}

static int parse_dynamic(const uint8_t *data, uint64_t size, Ehdr *eh,
                         Phdr *ph, uint64_t bias, dynamic_info_t *dyn)
{
    memset(dyn, 0, sizeof(*dyn));

    int i;
    for (i = 0; i < eh->e_phnum; i++) {
        Phdr *p = (Phdr *)((uint8_t *)ph + (uint64_t)i * eh->e_phentsize);
        if (p->p_type != PT_DYNAMIC) continue;
        if (p->p_offset + p->p_filesz > size) return -1;
        uint8_t *dynv = (uint8_t *)data + p->p_offset;
        uint64_t n = p->p_filesz / sizeof(Dyn);
        if (n == 0 || n > size / sizeof(Dyn)) return -1;

        for (uint64_t j = 0; j < n; j++) {
            Dyn *d = (Dyn *)(dynv + j * sizeof(Dyn));
            if (d->d_tag == DT_NULL) break;
            switch (d->d_tag) {
            case DT_INIT_ARRAY:
                dyn->init_array = d->d_un.d_ptr;
                break;
            case DT_INIT_ARRAYSZ:
                dyn->init_array_sz = d->d_un.d_val;
                break;
            case DT_PREINIT_ARRAY:
                dyn->preinit_array = d->d_un.d_ptr;
                break;
            case DT_PREINIT_ARRAYSZ:
                dyn->preinit_array_sz = d->d_un.d_val;
                break;
            }
        }
        dyn->has_dynamic = 1;
        return 0;
    }
    return 0; /* no dynamic section is not an error (static PIE) */
}

static int validate_init_array(const uint8_t *data, uint64_t size, Ehdr *eh,
                               Phdr *ph, uint64_t bias, uint64_t arr,
                               uint64_t arr_sz)
{
    if (!arr || !arr_sz) return 0;
    uint64_t n = arr_sz / sizeof(uint64_t);
    if (n == 0 || n > 4096) return -1; /* absurd size -> corrupt */
    for (uint64_t i = 0; i < n; i++) {
        uint8_t *ent = vaddr_to_file(data, size, eh, ph, bias, arr + i * 8);
        if (!ent) return -1; /* entry not backed by mapped image */
        uint64_t func = *(uint64_t *)ent;
        if (func) {
            uint8_t *f = vaddr_to_file(data, size, eh, ph, bias, func);
            if (!f) return -1; /* init func outside mapped image */
        }
    }
    return 0;
}

#define STACK_BASE  0x00007ffff0000000ULL
#define STACK_PAGES 256
#define STACK_TOP   (STACK_BASE + ((uint64_t)STACK_PAGES << 12))
#define TLS_BASE    0x00007ffff6000000ULL
#define MAIN_BASE   0x0000555555540000ULL
#define INTERP_BASE 0x00007f0000000000ULL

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

static uintptr_t build_stack(int h, char **argv, char **envp,
                             uintptr_t entry, uintptr_t phdr,
                             uint16_t phentsize, uint16_t phnum,
                             const char *execfn,
                             uintptr_t at_base, uintptr_t at_entry)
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
    int total_slots = n_auxv * 2 + (envc + 1) + (argc + 1) + 1;
    sp &= ~0xFULL;
    if (total_slots & 1) sp -= 8;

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
    PUSH_AUXV(buf, sp, AT_BASE,    at_base);
    PUSH_AUXV(buf, sp, AT_HWCAP,   0);
    PUSH_AUXV(buf, sp, AT_PAGESZ,  4096);
    PUSH_AUXV(buf, sp, AT_ENTRY,   at_entry);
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

typedef struct {
    uint64_t relro_start, relro_end;
    uint64_t tls_off, tls_filesz, tls_memsz;
    uint64_t brk;
    uint64_t entry;
} image_info_t;

static int valid_ehdr(const uint8_t *data, uint64_t size, Ehdr **out_eh,
                      Phdr **out_ph, uint64_t *out_end)
{
    if (size < sizeof(Ehdr)) return -ENOEXEC;
    Ehdr *eh = (Ehdr *)data;
    if (memcmp(eh->e_ident, "\177ELF", 4) || eh->e_ident[4] != 2 ||
        eh->e_machine != EM_X86_64 ||
        (eh->e_type != ET_EXEC && eh->e_type != ET_DYN))
        return -ENOEXEC;
    if (!eh->e_phnum || eh->e_phentsize < sizeof(Phdr)) return -ENOEXEC;
    uint64_t phend = eh->e_phoff + (uint64_t)eh->e_phnum * eh->e_phentsize;
    if (phend < eh->e_phoff || phend > size) return -ENOEXEC;
    *out_eh = eh;
    *out_ph = (Phdr *)(data + eh->e_phoff);
    *out_end = phend;
    return 0;
}

static int map_image(int h, const uint8_t *data, uint64_t size, Ehdr *eh,
                     uint64_t bias, int apply_relro, image_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->entry = bias + eh->e_entry;
    Phdr *ph = (Phdr *)(data + eh->e_phoff);
    uint64_t max_end = 0;

    for (int i = 0; i < eh->e_phnum; i++) {
        Phdr *p = (Phdr *)((uint8_t *)ph + (uint64_t)i * eh->e_phentsize);
        if (p->p_type == PT_GNU_RELRO) {
            info->relro_start = bias + p->p_vaddr;
            info->relro_end = info->relro_start + p->p_memsz;
            continue;
        }
        if (p->p_type == PT_TLS) {
            info->tls_off = p->p_offset;
            info->tls_filesz = p->p_filesz;
            info->tls_memsz = p->p_memsz;
            continue;
        }
        if (p->p_type != PT_LOAD) continue;
        if (p->p_filesz > p->p_memsz || p->p_offset + p->p_filesz > size)
            return -ENOEXEC;

        uint64_t prot = PROC_PROT_READ;
        if (p->p_flags & PF_W) prot |= PROC_PROT_WRITE;
        if (p->p_flags & PF_X) prot |= PROC_PROT_EXEC;

        uint64_t vaddr = bias + p->p_vaddr;
        uint64_t map_start = vaddr & ~0xFFFULL;
        uint64_t end = bias + p->p_vaddr + p->p_memsz;
        if (end > max_end) max_end = end;
        uint64_t map_len = ((end + 0xFFFULL) & ~0xFFFULL) - map_start;

        if (proc_map(h, map_start, map_len, prot, NULL, 0) < 0)
            return -ENOMEM;
        if (p->p_filesz &&
            proc_map(h, vaddr, p->p_filesz, prot, data + p->p_offset,
                     p->p_filesz) < 0)
            return -ENOMEM;
    }

    if (apply_relro && info->relro_end > info->relro_start &&
        proc_protect(h, info->relro_start, info->relro_end - info->relro_start,
                     PROC_PROT_READ) < 0)
        return -ENOMEM;

    info->brk = (max_end + 0xFFFULL) & ~0xFFFULL;
    return 0;
}

static void map_tls(int h, const uint8_t *data, image_info_t *info)
{
    if (!info->tls_memsz) return;
    uint64_t total = (info->tls_memsz + 16 + 0xFFFULL) & ~0xFFFULL;
    if (proc_map(h, TLS_BASE, total, PROC_PROT_READ | PROC_PROT_WRITE,
                 NULL, 0) < 0) return;
    if (info->tls_filesz)
        proc_map(h, TLS_BASE, info->tls_filesz, PROC_PROT_READ | PROC_PROT_WRITE,
                 data + info->tls_off, info->tls_filesz);
    uint64_t tcb = TLS_BASE + ((info->tls_memsz + 7) & ~7ULL);
    uint64_t self[2] = { tcb, 0 };
    proc_map(h, tcb, 16, PROC_PROT_READ | PROC_PROT_WRITE, self, 16);
    proc_set_tls(h, tcb);
}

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
    uint8_t *idata = NULL;

    Ehdr *eh;
    Phdr *ph;
    uint64_t phend;
    if (valid_ehdr(data, size, &eh, &ph, &phend) < 0) goto done;

    char interp[256];
    interp[0] = '\0';
    for (int i = 0; i < eh->e_phnum; i++) {
        Phdr *p = (Phdr *)((uint8_t *)ph + (uint64_t)i * eh->e_phentsize);
        if (p->p_type != PT_INTERP) continue;
        if (p->p_offset + p->p_filesz > size || p->p_filesz >= sizeof(interp))
            goto done;
        memcpy(interp, data + p->p_offset, (size_t)p->p_filesz);
        interp[p->p_filesz] = '\0';
        break;
    }

    uint64_t bias = (eh->e_type == ET_DYN) ? MAIN_BASE : 0;
    h = proc_new();
    if (h < 0) { ret = h; goto done; }

    image_info_t info;
    int mr = map_image(h, data, size, eh, bias, !interp[0], &info);
    if (mr < 0) { ret = mr; goto fail; }

    dynamic_info_t dinfo;
    if (parse_dynamic(data, size, eh, ph, bias, &dinfo) < 0) {
        printf("elfd: corrupt dynamic section in %s\n", path);
        ret = -ENOEXEC;
        goto fail;
    }
    if (dinfo.has_dynamic &&
        (validate_init_array(data, size, eh, ph, bias,
                             dinfo.init_array, dinfo.init_array_sz) < 0 ||
         validate_init_array(data, size, eh, ph, bias,
                             dinfo.preinit_array, dinfo.preinit_array_sz) < 0)) {
        printf("elfd: corrupt init array in %s\n", path);
        ret = -ENOEXEC;
        goto fail;
    }

    uint64_t phdr_addr = bias + eh->e_phoff;
    for (int i = 0; i < eh->e_phnum; i++) {
        Phdr *p = (Phdr *)((uint8_t *)ph + (uint64_t)i * eh->e_phentsize);
        if (p->p_type == PT_PHDR) {
            phdr_addr = bias + p->p_vaddr;
            break;
        }
    }

    int phdr_mapped = 0;
    uint64_t phdr_len = (uint64_t)eh->e_phnum * eh->e_phentsize;
    for (int i = 0; i < eh->e_phnum; i++) {
        Phdr *p = (Phdr *)((uint8_t *)ph + (uint64_t)i * eh->e_phentsize);
        if (p->p_type == PT_LOAD &&
            phdr_addr >= bias + p->p_vaddr &&
            phdr_addr + phdr_len <= bias + p->p_vaddr + p->p_filesz) {
            phdr_mapped = 1;
            break;
        }
    }
    if (!phdr_mapped) {
        uint64_t page = phdr_addr & ~0xFFFULL;
        uint64_t len = ((phdr_addr + phdr_len + 0xFFFULL) & ~0xFFFULL) - page;
        if (proc_map(h, page, len, PROC_PROT_READ | PROC_PROT_WRITE, NULL, 0) < 0 ||
            proc_map(h, phdr_addr, phdr_len, PROC_PROT_READ | PROC_PROT_WRITE,
                     (uint8_t *)ph + eh->e_phoff, phdr_len) < 0) {
            ret = -ENOMEM;
            goto fail;
        }
    }
    uint64_t at_entry = bias + eh->e_entry;
    uint64_t start_entry = at_entry;
    uint64_t at_base = 0;

    if (interp[0]) {
        uint64_t isize = 0;
        idata = read_whole_file(interp, &isize);
        if (!idata) {
            printf("elfd: interpreter not found: %s\n", interp);
            ret = -ENOENT;
            goto fail;
        }
        Ehdr *ieh;
        Phdr *iph;
        uint64_t iphend;
        if (valid_ehdr(idata, isize, &ieh, &iph, &iphend) < 0) {
            printf("elfd: bad interpreter ELF: %s\n", interp);
            ret = -ENOEXEC;
            goto fail;
        }
        uint64_t ibias = (ieh->e_type == ET_DYN) ? INTERP_BASE : 0;
        image_info_t iinfo;
        int ir = map_image(h, idata, isize, ieh, ibias, 0, &iinfo);
        if (ir < 0) { ret = ir; goto fail; }

        dynamic_info_t idinfo;
        if (parse_dynamic(idata, isize, ieh, iph, ibias, &idinfo) < 0) {
            printf("elfd: corrupt dynamic section in interpreter %s\n", interp);
            ret = -ENOEXEC;
            goto fail;
        }
        if (idinfo.has_dynamic &&
            (validate_init_array(idata, isize, ieh, iph, ibias,
                                 idinfo.init_array, idinfo.init_array_sz) < 0 ||
             validate_init_array(idata, isize, ieh, iph, ibias,
                                 idinfo.preinit_array, idinfo.preinit_array_sz) < 0)) {
            printf("elfd: corrupt init array in interpreter %s\n", interp);
            ret = -ENOEXEC;
            goto fail;
        }
        at_base = ibias;
        start_entry = ibias + ieh->e_entry;
    } else {
        map_tls(h, data, &info);
    }

    uintptr_t rsp = build_stack(h, argv, envp,
                                at_entry, phdr_addr,
                                eh->e_phentsize, eh->e_phnum,
                                (argv && argv[0]) ? argv[0] : path,
                                at_base, at_entry);
    if (!rsp) { ret = -ENOMEM; goto fail; }

    if (proc_set_meta(h, start_entry, (uint64_t)rsp, info.brk,
                      (argv && argv[0]) ? argv[0] : path) < 0) {
        ret = -ENOMEM;
        goto fail;
    }

    if (for_exec) {
        *out = (uint64_t)h;
    } else {
        long pid = proc_start(h);
        if (pid < 0) { ret = (int)pid; goto fail; }
        *out = (uint64_t)pid;
    }
    h = -1;
    ret = 0;
    goto done;

fail:
    if (h >= 0) proc_destroy(h);
done:
    free(idata);
    free(data);
    return ret;
}
