#include <elf.h>
#include <jo.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <page.h>
#include <proc.h>
#include <kernel/tty.h>
#include <fcntl.h>
#include <gdt.h>
#include <syscall.h>
#include <regs.h>

extern void     jump_to_usermode(uintptr_t entry, uintptr_t stack);
extern uint64_t *kernel_pml4;
extern uint64_t  hhdm_offset;
extern uintptr_t vmm_virt_to_phys(uint64_t *pml4, uintptr_t virt);
extern void      vmm_free_user_pages(uint64_t *pml4);
extern void      vmm_switch(uint64_t *pml4);
extern int       get_cpu_id(void);

#define MSR_FS_BASED   0xC0000100UL
#define MSR_GS_BASE   0xC0000101UL

static inline void wrmsrl(uint32_t msr, uint64_t val)
{
    __asm__ volatile("wrmsr"
        : : "c"(msr), "a"((uint32_t)val), "d"((uint32_t)(val >> 32))
        : "memory");
}

static uint64_t elf_flags_to_pte(uint32_t pflags, int user)
{
    uint64_t pte = PTE_PRESENT;
    if (user)        pte |= PTE_USER;
    if (pflags & PF_W) pte |= PTE_WRITABLE;
    if (nx_supported && !(pflags & PF_X)) {
      pte |= PTE_NX;
    }
    return pte;
}

static inline void hhdm_write64(uint64_t *pml4, uintptr_t uva, uint64_t val) {
    uintptr_t phys = vmm_virt_to_phys(pml4, uva);
    if (!phys) {
        p_error("elf", "hhdm_write64: unmapped user address %p", uva);
        return;
    }
    *(uint64_t *)(phys + hhdm_offset) = val;
}

static void hhdm_copy_to_user(uint64_t *pml4, uintptr_t uva, const void *src, size_t len) {
    const uint8_t *s = src;
    while (len > 0) {
        uintptr_t phys = vmm_virt_to_phys(pml4, uva);
        if (!phys) {
            p_error("elf", "hhdm_copy_to_user: unmapped user address %p", uva);
            return;
        }
        size_t page_off = uva & 0xFFFULL;
        size_t chunk = 0x1000 - page_off;
        if (chunk > len) chunk = len;
        memcpy((void *)(phys + hhdm_offset), s, chunk);
        uva += chunk;
        s += chunk;
        len -= chunk;
    }
}

/* Pointer to the PTE for va in pml4 (via HHDM), or NULL if any level is
 * not present. */
static uint64_t *pte_ptr_for(uint64_t *pml4, uintptr_t va)
{
    uint64_t e4 = pml4[(va >> 39) & 0x1FF];
    if (!(e4 & PTE_PRESENT)) return NULL;
    uint64_t *pdpt = (uint64_t *)((e4 & ~0xFFFULL) + hhdm_offset);
    uint64_t e3 = pdpt[(va >> 30) & 0x1FF];
    if (!(e3 & PTE_PRESENT) || (e3 & (1ULL << 7))) return NULL; /* absent or huge */
    uint64_t *pd = (uint64_t *)((e3 & ~0xFFFULL) + hhdm_offset);
    uint64_t e2 = pd[(va >> 21) & 0x1FF];
    if (!(e2 & PTE_PRESENT) || (e2 & (1ULL << 7))) return NULL;
    uint64_t *pt = (uint64_t *)((e2 & ~0xFFFULL) + hhdm_offset);
    return &pt[(va >> 12) & 0x1FF];
}

/* Allocate and map a contiguous range of user virtual pages.
 *
 * Adjacent ELF segments routinely share a page (e.g. a read-only segment
 * ending mid-page and the RX segment holding _start beginning on that same
 * page). For an already-mapped page the new segment's permissions must be
 * MERGED into the existing PTE instead of ignored: union the RW/user bits,
 * and an executable segment (no PTE_NX in its flags) clears NX so code on
 * the shared page can be fetched. Ignoring it left _start sitting on an
 * NX page mapped by the preceding data segment. */
static void map_user_range(uint64_t *pml4, uintptr_t start, uintptr_t end,
                            uint64_t pte_flags)
{
    uintptr_t page = start & ~0xFFFULL;
    uintptr_t stop = (end + 0xFFFULL) & ~0xFFFULL;
    for (; page < stop; page += 0x1000) {
        if (vmm_virt_to_phys(pml4, page) == 0) {
            void *phys = palloc_zero();
            map_page(pml4, page, (uintptr_t)phys, pte_flags);
        } else {
            uint64_t *pte = pte_ptr_for(pml4, page);
            if (pte && (*pte & PTE_PRESENT)) {
                uint64_t merged = *pte;
                merged |= (pte_flags & (PTE_PRESENT | PTE_WRITABLE | PTE_USER));
                if (!(pte_flags & PTE_NX)) merged &= ~PTE_NX;
                *pte = merged;
            }
        }
    }
}

/* Remap an already-mapped range to new flags (for RELRO). */
static void remap_user_range(uint64_t *pml4, uintptr_t start, uintptr_t end,
                              uint64_t pte_flags)
{
    uintptr_t page = start & ~0xFFFULL;
    uintptr_t stop = (end + 0xFFFULL) & ~0xFFFULL;
    for (; page < stop; page += 0x1000) {
        uintptr_t phys = vmm_virt_to_phys(pml4, page);
        if (phys) map_page(pml4, page, phys, pte_flags);
    }
}

#define TLS_USER_BASE   0x00007fff00000000ULL   /* well below stack */
#define TCB_SIZE        16                       /* self ptr + padding */

typedef struct {
    uintptr_t self;     /* %fs:0 — must equal the TCB's own address */
    uintptr_t dtv;      /* %fs:8 — unused for static TLS, zero */
} tcb_t;

static uintptr_t elf_setup_tls(process_t *proc,
                                const uint8_t *tls_image,
                                size_t tls_filesz,
                                size_t tls_memsz,
                                size_t tls_align)
{
    if (tls_align < 1) tls_align = 1;

    size_t total = tls_memsz + TCB_SIZE;
    /* Round total up to page granularity for mapping. */
    size_t total_pages = (total + 0xFFFULL) & ~0xFFFULL;

    uintptr_t uva_base = TLS_USER_BASE;
    uint64_t pte_flags = PTE_PRESENT | PTE_WRITABLE | PTE_USER;

    if (nx_supported) {
       pte_flags |= PTE_NX;
    }

    /* Map pages for TLS block + TCB. */
    for (size_t off = 0; off < total_pages; off += 0x1000) {
        void *phys = palloc_zero();
        map_page(proc->pml4, uva_base + off, (uintptr_t)phys, pte_flags);
    }

    /* TLS data lives at uva_base; TCB immediately after. */
    uintptr_t uva_tcb  = uva_base + tls_memsz;
    uintptr_t uva_tls  = uva_base;

    /* Copy TLS initializer image (rest is already zero from palloc_zero). */
    if (tls_filesz > 0 && tls_image)
        hhdm_copy_to_user(proc->pml4, uva_tls, tls_image, tls_filesz);

    /* Write TCB.self = &TCB (required by ABI). */
    hhdm_write64(proc->pml4, uva_tcb,     uva_tcb);   /* self  */
    hhdm_write64(proc->pml4, uva_tcb + 8, 0);         /* dtv=0 */

    proc->tls_base = uva_tcb;
    proc->tls_size = (uint32_t)total;

    return uva_tcb;   /* = %fs base */
}

typedef struct {
    uint64_t type;
    uint64_t value;
} auxv_entry_t;

#define PUSH_AUXV(sp, pml4, t, v) do {        \
    (sp) -= 8; hhdm_write64(pml4, sp, (v));   \
    (sp) -= 8; hhdm_write64(pml4, sp, (t));   \
} while (0)

/* AT_* constants (supplement what elf.h may already define) */
#ifndef AT_NULL
# define AT_NULL        0
#endif
#ifndef AT_PHDR
# define AT_PHDR        3
#endif
#ifndef AT_PHENT
# define AT_PHENT       4
#endif
#ifndef AT_PHNUM
# define AT_PHNUM       5
#endif
#ifndef AT_PAGESZ
# define AT_PAGESZ      6
#endif
#ifndef AT_BASE
# define AT_BASE        7
#endif
#ifndef AT_FLAGS
# define AT_FLAGS       8
#endif
#ifndef AT_ENTRY
# define AT_ENTRY       9
#endif
#ifndef AT_UID
# define AT_UID        11
#endif
#ifndef AT_EUID
# define AT_EUID       12
#endif
#ifndef AT_GID
# define AT_GID        13
#endif
#ifndef AT_EGID
# define AT_EGID       14
#endif
#ifndef AT_CLKTCK
# define AT_CLKTCK     17
#endif
#ifndef AT_SECURE
# define AT_SECURE     23
#endif
#ifndef AT_RANDOM
# define AT_RANDOM     25
#endif
#ifndef AT_HWCAP
# define AT_HWCAP      16
#endif
#ifndef AT_EXECFN
# define AT_EXECFN     31
#endif
#ifndef AT_PLATFORM
# define AT_PLATFORM   15
#endif
#ifndef AT_SYSINFO_EHDR
# define AT_SYSINFO_EHDR 33
#endif

static uintptr_t push_random_bytes(uint64_t *pml4, uintptr_t *sp)
{
    static uint64_t seed = 0xDEADBEEFCAFEBABEULL;
    seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
    uint64_t r0 = seed;
    seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
    uint64_t r1 = seed;

    *sp -= 8; hhdm_write64(pml4, *sp, r1);
    *sp -= 8; hhdm_write64(pml4, *sp, r0);
    return *sp;
}

static uintptr_t elf_build_stack(process_t *proc,
                                  uintptr_t stack_top,
                                  char **argv, int argc,
                                  char **envp, int envc,
                                  const Elf64_Ehdr *hdr,
                                  uintptr_t load_base,
                                  uintptr_t phdr_addr,
                                  uintptr_t tls_base,
                                  const char *execfn)
{
    uint64_t *pml4  = proc->pml4;
    uintptr_t sp    = stack_top;


    uintptr_t *uenvp = kmalloc(sizeof(uintptr_t) * (envc + 1));
    for (int i = envc - 1; i >= 0; i--) {
        size_t len = strlen(envp[i]) + 1;
        sp -= len;
        sp &= ~7ULL;
        hhdm_copy_to_user(pml4, sp, envp[i], len);
        uenvp[i] = sp;
    }
    uenvp[envc] = 0;

    uintptr_t *uargv = kmalloc(sizeof(uintptr_t) * (argc + 1));
    for (int i = argc - 1; i >= 0; i--) {
        size_t len = strlen(argv[i]) + 1;
        sp -= len;
        sp &= ~7ULL;
        hhdm_copy_to_user(pml4, sp, argv[i], len);
        uargv[i] = sp;
    }
    uargv[argc] = 0;

    /* execfn string */
    uintptr_t u_execfn = 0;
    if (execfn) {
        size_t len = strlen(execfn) + 1;
        sp -= len;
        sp &= ~7ULL;
        hhdm_copy_to_user(pml4, sp, execfn, len);
        u_execfn = sp;
    }

    /* "x86_64" platform string */
    const char *platform_str = "x86_64";
    sp -= strlen(platform_str) + 1;
    sp &= ~7ULL;
    hhdm_copy_to_user(pml4, sp, platform_str, strlen(platform_str) + 1);
    uintptr_t u_platform = sp;

    /* AT_RANDOM 16-byte blob */
    uintptr_t u_random = push_random_bytes(pml4, &sp);

    
    /* Count slots to be pushed: auxv + envp_ptrs + argv_ptrs + argc */
    // int num_entries = 17 + (u_execfn ? 1 : 0);
    // int n_auxv = 14;
    int n_auxv = 17 + (u_execfn ? 1 : 0);
    int total_slots = n_auxv + (envc + 1) + (argc + 1) + 1;
    if (total_slots & 1) sp -= 8;  /* alignment pad */
    sp &= ~0xFULL;                 /* final 16-byte align */

    PUSH_AUXV(sp, pml4, AT_NULL,    0);
    PUSH_AUXV(sp, pml4, AT_PLATFORM, u_platform);
    if (u_execfn) PUSH_AUXV(sp, pml4, AT_EXECFN, u_execfn);
    PUSH_AUXV(sp, pml4, AT_RANDOM,  u_random);
    PUSH_AUXV(sp, pml4, AT_SECURE,  0);
    PUSH_AUXV(sp, pml4, AT_EGID,    0);
    PUSH_AUXV(sp, pml4, AT_GID,     0);
    PUSH_AUXV(sp, pml4, AT_EUID,    0);
    PUSH_AUXV(sp, pml4, AT_UID,     0);
    PUSH_AUXV(sp, pml4, AT_CLKTCK,  100);
    PUSH_AUXV(sp, pml4, AT_FLAGS,   0);
    PUSH_AUXV(sp, pml4, AT_BASE,    0);    /* 0 = no interpreter */
    PUSH_AUXV(sp, pml4, AT_HWCAP,   0);   /* fill from CPUID if desired */
    PUSH_AUXV(sp, pml4, AT_PAGESZ,  0x1000);
    PUSH_AUXV(sp, pml4, AT_ENTRY,   hdr->e_entry);
    PUSH_AUXV(sp, pml4, AT_PHENT,   hdr->e_phentsize);
    PUSH_AUXV(sp, pml4, AT_PHNUM,   hdr->e_phnum);
    PUSH_AUXV(sp, pml4, AT_PHDR,    load_base + hdr->e_phoff);

    sp -= 8; hhdm_write64(pml4, sp, 0);           /* NULL terminator */
    for (int i = envc - 1; i >= 0; i--) {
        sp -= 8; hhdm_write64(pml4, sp, uenvp[i]);
    }

    sp -= 8; hhdm_write64(pml4, sp, 0);           /* NULL terminator */
    for (int i = argc - 1; i >= 0; i--) {
        sp -= 8; hhdm_write64(pml4, sp, uargv[i]);
    }

    sp -= 8; hhdm_write64(pml4, sp, (uint64_t)argc);

    kfree(uenvp);
    kfree(uargv);

    return sp;
}

uint64_t *vmm_create_user_pml4(void)
{
    uint64_t *pml4 = (uint64_t *)PHYS_TO_VIRT(palloc_zero());
    /* Copy higher-half kernel entries */
    for (int i = 256; i < 512; i++)
        pml4[i] = kernel_pml4[i];
    return pml4;
}

static int elf_validate(const Elf64_Ehdr *hdr)
{
    if (memcmp(hdr->e_ident, ELFMAG, 4) != 0)      { p_error("elf", "Bad magic"); return -1; }
    if (hdr->e_ident[EI_CLASS]   != ELFCLASS64)    { p_error("elf", "Not ELF64"); return -1; }
    if (hdr->e_ident[EI_DATA]    != ELFDATA2LSB)    { p_error("elf", "Not LE"); return -1; }
    if (hdr->e_machine           != EM_X86_64)      { p_error("elf", "Not x86-64"); return -1; }
    if (hdr->e_type != ET_EXEC && hdr->e_type != ET_DYN) {
        p_error("elf", "Not executable or dynamic (type=%u)", hdr->e_type);
        return -1;
    }
    return 0;
}

static int elf_load_segments(process_t *proc,
                              const uint8_t *elf_data,
                              const Elf64_Ehdr *hdr,
                              uintptr_t *out_load_base,
                              uintptr_t *out_max_vaddr,
                              uintptr_t *out_tls_base,
                              int *out_stack_exec)
{
    const Elf64_Phdr *phdr  = (const Elf64_Phdr *)(elf_data + hdr->e_phoff);
    uintptr_t load_base     = UINTPTR_MAX;
    uintptr_t max_vaddr     = 0;
    uintptr_t tls_base      = 0;
    int       stack_exec    = 0;

    for (int i = 0; i < hdr->e_phnum; i++) {
        if (phdr[i].p_type == PT_INTERP) {
            p_error("elf", "PT_INTERP found — dynamic executables not yet supported");
            return -1;
        }
    }

    for (int i = 0; i < hdr->e_phnum; i++) {
        const Elf64_Phdr *p = &phdr[i];

        switch (p->p_type) {

        case PT_LOAD: {
            if (p->p_memsz == 0) continue;

            uint64_t pte_flags = elf_flags_to_pte(p->p_flags, 1 /*user*/);

            uintptr_t seg_start = p->p_vaddr & ~0xFFFULL;
            uintptr_t seg_end   = (p->p_vaddr + p->p_memsz + 0xFFFULL) & ~0xFFFULL;

            map_user_range(proc->pml4, seg_start, seg_end, pte_flags);

            /* Copy initialised data via HHDM */
            if (p->p_filesz > 0)
                hhdm_copy_to_user(proc->pml4, p->p_vaddr,
                                  elf_data + p->p_offset, p->p_filesz);

            /* Track address range */
            if (p->p_vaddr < load_base) load_base = p->p_vaddr;
            uintptr_t seg_top = p->p_vaddr + p->p_memsz;
            if (seg_top > max_vaddr) max_vaddr = seg_top;
            break;
        }

        case PT_TLS: {
            const uint8_t *tls_image = (p->p_filesz > 0)
                                       ? elf_data + p->p_offset
                                       : NULL;
            tls_base = elf_setup_tls(proc,
                                     tls_image,
                                     p->p_filesz,
                                     p->p_memsz,
                                     p->p_align);
            if (!tls_base) {
                p_error("elf", "TLS setup failed");
                return -1;
            }
            break;
        }

        case PT_GNU_STACK:
            /* PF_X set → executable stack requested */
            stack_exec = !!(p->p_flags & PF_X);
            break;

        /* PT_GNU_RELRO handled in a third pass after all loads */
        case PT_GNU_RELRO:
        case PT_PHDR:
        case PT_NOTE:
        case PT_NULL:
        default:
            break;
        }
    }

    for (int i = 0; i < hdr->e_phnum; i++) {
        const Elf64_Phdr *p = &phdr[i];
        if (p->p_type == PT_GNU_RELRO) {
            /* Remove PTE_WRITABLE from the RELRO range */
            uint64_t ro_flags = PTE_PRESENT | PTE_USER;

            if (nx_supported) {
              ro_flags |= PTE_NX;
	    }

            remap_user_range(proc->pml4,
                             p->p_vaddr,
                             p->p_vaddr + p->p_memsz,
                             ro_flags);
        }
    }

    if (load_base == UINTPTR_MAX) load_base = 0;

    *out_load_base  = load_base;
    *out_max_vaddr  = max_vaddr;
    *out_tls_base   = tls_base;
    *out_stack_exec = stack_exec;
    return 0;
}

#define USER_STACK_BASE  0x00007ffff0000000ULL
#define STACK_PAGES      16          /* 64 KiB */

static uintptr_t alloc_user_stack_sized(uint64_t *pml4, int stack_exec, int pages)
{
    uint64_t pte = PTE_PRESENT | PTE_WRITABLE | PTE_USER;

    if (nx_supported) {
       if (!stack_exec) pte |= PTE_NX;
    }
    if (pages < 1) pages = 1;

    for (int i = 0; i < pages; i++) {
        void *phys = palloc_zero();
        map_page(pml4, USER_STACK_BASE + (uintptr_t)i * 0x1000,
                 (uintptr_t)phys, pte);
    }
    return USER_STACK_BASE + (uintptr_t)pages * 0x1000;
}

static uintptr_t alloc_user_stack(uint64_t *pml4, int stack_exec)
{
    return alloc_user_stack_sized(pml4, stack_exec, STACK_PAGES);
}

static void init_regs(process_t *proc, uintptr_t entry, uintptr_t stack_top) {
    memset(&proc->context, 0, sizeof(registers_t));

    proc->context.es = 0x1B;
    proc->context.ds = 0x1B;
    proc->context.rip = entry;
    proc->context.rsp = stack_top;
    proc->context.cs = 0x23;
    proc->context.ss = 0x1B;
    proc->context.rflags = 0x202;
    proc->context.rax = 0;
    proc->context.int_no = 0;
    proc->context.err_code = 0;

    proc->context_ptr = &proc->context;
}

static void init_fpu(process_t *proc)
{
    static uint8_t fxbuf[512] ALIGNED(16);
    __asm__ volatile("fninit");
    __asm__ volatile("fxsave %0" : "=m"(*fxbuf));
    /* Set MXCSR default (0x1F80) */
    *(uint32_t *)(fxbuf + 24) = 0x1F80;
    memcpy(proc->sse_state, fxbuf, 512);
}

/* * Populates a process structure with ELF data.
 * Expects: proc->kstack_top to be initialized.
 * Returns: 0 on success, -1 on error.
 */
int process_populate_from_elf(process_t *proc, uint8_t *elf_data, char **argv, char **envp) 
{
    const Elf64_Ehdr *hdr = (const Elf64_Ehdr *)elf_data;
    if (elf_validate(hdr) < 0) return -1;

    proc->pml4 = vmm_create_user_pml4();
    
    process_t staging;
    memset(&staging, 0, sizeof(staging));
    staging.pml4 = proc->pml4;

    uintptr_t load_base, max_vaddr, tls_base;
    int stack_exec;

    if (elf_load_segments(&staging, elf_data, hdr, &load_base, &max_vaddr, &tls_base, &stack_exec) < 0) {
        return -1;
    }

    uintptr_t stack_top = alloc_user_stack(proc->pml4, stack_exec);
    if (!stack_top) return -1;

    int argc = 0; if (argv) while (argv[argc]) argc++;
    int envc = 0; if (envp) while (envp[envc]) envc++;

    const char *execfn = (argc > 0) ? argv[0] : NULL;

    staging.tls_base = tls_base;
    uintptr_t new_rsp = elf_build_stack(&staging, stack_top, argv, argc, envp, envc,
                                        hdr, load_base, tls_base, tls_base, execfn);

    if (!new_rsp) return -1;

    proc->entry = hdr->e_entry;
    proc->stack_top = new_rsp;
    proc->stack_min = USER_STACK_BASE;
    proc->brk_start = (max_vaddr + 0xFFFULL) & ~0xFFFULL;
    proc->brk = proc->brk_start;
    proc->tls_base = tls_base;

    memset(&proc->context, 0, sizeof(registers_t));

    proc->context.es = 0x1B;
    proc->context.ds = 0x1B;
    proc->context.rip = proc->entry;
    proc->context.rsp = proc->stack_top;
    proc->context.cs = 0x23;
    proc->context.ss = 0x1B;
    proc->context.rflags = 0x202;
    proc->context.int_no = 0;
    proc->context.err_code = 0;

    proc->context_ptr = &proc->context;

    init_fpu(proc);

    return 0;
}

/* ---- jell-o (.jo): flat, position-fixed image (see include/jo.h) ------
 * The whole mem_size range is mapped RWX in one go (a flat image has no
 * per-segment permissions; bss past image_size stays zero). The stack is
 * NX unless JO_F_NX_STACK is set. Stack layout (argc/argv/envp/auxv) is
 * identical to ELF, so elf_build_stack is reused with a synthetic header:
 * e_entry = load_vaddr + entry_off, e_phnum/e_phentsize = 0 (no phdrs). */

int image_is_jo(const void *data, uint64_t size)
{
    return jo_is_image(data, size);
}

static int jo_load_image(process_t *proc, const uint8_t *data, const jo_header_t *hdr)
{
    uint64_t pte_flags = PTE_PRESENT | PTE_WRITABLE | PTE_USER; /* RWX: flat image */
    map_user_range(proc->pml4, (uintptr_t)hdr->load_vaddr,
                   (uintptr_t)(hdr->load_vaddr + hdr->mem_size), pte_flags);
    if (hdr->image_size > 0)
        hhdm_copy_to_user(proc->pml4, (uintptr_t)hdr->load_vaddr,
                          data + sizeof(jo_header_t), (size_t)hdr->image_size);
    return 0;
}

static int jo_stack_pages(const jo_header_t *hdr)
{
    uint64_t bytes = hdr->stack_size ? hdr->stack_size : (uint64_t)STACK_PAGES * 0x1000;
    uint64_t pages = (bytes + 0xFFFULL) / 0x1000ULL;
    if (pages < 4) pages = 4;
    if (pages > 4096) pages = 4096;   /* 16 MiB cap; jo_validate already checks */
    return (int)pages;
}

/* Expects: proc->kstack_top to be initialized (same contract as ELF populate).
 * Returns: 0 on success, -1 on error. */
int process_populate_from_jo(process_t *proc, const uint8_t *data, uint64_t size, char **argv, char **envp)
{
    const jo_header_t *hdr = (const jo_header_t *)data;
    if (jo_validate(hdr, size) < 0) { p_error("jo", "Bad jell-o header"); return -1; }

    uint64_t *pml4 = vmm_create_user_pml4();
    if (!pml4) return -1;

    /* Build into a staging descriptor sharing the same pml4 (as ELF does). */
    process_t staging;
    memset(&staging, 0, sizeof(staging));
    staging.pml4 = pml4;

    if (jo_load_image(&staging, data, hdr) < 0) return -1;

    int stack_exec = !!(hdr->flags & JO_F_NX_STACK); /* unset (default) = NX stack */
    uintptr_t stack_top = alloc_user_stack_sized(pml4, stack_exec, jo_stack_pages(hdr));
    if (!stack_top) return -1;

    int argc = 0; if (argv) while (argv[argc]) argc++;
    int envc = 0; if (envp) while (envp[envc]) envc++;
    const char *execfn = (argc > 0) ? argv[0] : NULL;

    Elf64_Ehdr fake;
    memset(&fake, 0, sizeof(fake));
    fake.e_entry     = hdr->load_vaddr + hdr->entry_off;
    fake.e_phoff     = 0;
    fake.e_phentsize = 0;
    fake.e_phnum     = 0;

    uintptr_t new_rsp = elf_build_stack(&staging, stack_top, argv, argc, envp, envc,
                                        &fake, (uintptr_t)hdr->load_vaddr, 0, 0, execfn);
    if (!new_rsp) return -1;

    uint64_t *old_pml4 = proc->pml4;
    proc->pml4        = pml4;
    proc->entry       = (uintptr_t)fake.e_entry;
    proc->stack_top   = new_rsp;
    proc->stack_min   = USER_STACK_BASE;
    proc->brk_start   = (uintptr_t)((hdr->load_vaddr + hdr->mem_size + 0xFFFULL) & ~0xFFFULL);
    proc->brk         = proc->brk_start;
    proc->tls_base    = 0;
    proc->tls_size    = 0;
    proc->exec_flags  = hdr->flags;
    (void)old_pml4;  /* caller owns freeing the old address space (replace path) */

    init_regs(proc, proc->entry, proc->stack_top);
    init_fpu(proc);
    return 0;
}

uint64_t next_pid = 1;

process_t *create_process_from_elf(uint8_t *elf_data, char **argv, char **envp)
{
    const Elf64_Ehdr *hdr = (const Elf64_Ehdr *)elf_data;
    if (elf_validate(hdr) < 0) return NULL;

    process_t *proc = kmalloc(sizeof(process_t));
    if (!proc) return NULL;

    memset(proc, 0, sizeof(process_t));

    proc->pid        = next_pid++;
    proc->pml4       = vmm_create_user_pml4();
    proc->state      = TASK_READY;
    proc->parent_pid = current_process ? current_process->pid : 0;
    proc->priority = PRIO_NORMAL;

    /* Kernel stack */
    void *kstack       = kmalloc(32768);
    if (!kstack) {
       kfree(proc);
       return NULL;
    }

    proc->kstack_top   = ((uintptr_t)kstack + 32768); // & ~0xFULL;

    if (proc->pid == 1) init_process = proc;

    /* Load segments */
    uintptr_t load_base, max_vaddr, tls_base;
    int stack_exec;
    if (elf_load_segments(proc, elf_data, hdr,
                          &load_base, &max_vaddr, &tls_base, &stack_exec) < 0) {
        kfree(kstack);
        kfree(proc);
        return NULL;
    }

    proc->brk_start = (max_vaddr + 0xFFFULL) & ~0xFFFULL;
    proc->brk       = proc->brk_start;
    proc->entry     = hdr->e_entry;

    /* User stack */
    uintptr_t stack_top = alloc_user_stack(proc->pml4, stack_exec);

    /* Count argv/envp */
    int argc = 0; if (argv) while (argv[argc]) argc++;
    int envc = 0; if (envp) while (envp[envc]) envc++;

    /* Build stack (strings + auxv + pointers + argc) */
    const char *execfn = (argc > 0) ? argv[0] : NULL;
    uintptr_t rsp = elf_build_stack(proc, stack_top,
                                    argv, argc, envp, envc,
                                    hdr, load_base, tls_base,
                                    tls_base, execfn);
    proc->stack_top = rsp;

    /* Kernel-side register frame */
    init_regs(proc, proc->entry, proc->stack_top);
    init_fpu(proc);

    /* Stdio */
    for (int i = 0; i < MAX_FILES; i++) proc->files[i] = NULL;
    proc->files[0] = tty_open_file(0, O_RDONLY);
    proc->files[1] = tty_open_file(0, O_WRONLY);
    proc->files[2] = tty_open_file(0, O_WRONLY);

    /* TLS %fs base is written to MSR when the process first runs.
     * Store it so the context switcher can do: wrmsrl(MSR_FS_BASED, proc->tls_base) */


    return proc;
}

static void jo_init_stdio(process_t *proc)
{
    for (int i = 0; i < MAX_FILES; i++) proc->files[i] = NULL;
    proc->files[0] = tty_open_file(0, O_RDONLY);
    proc->files[1] = tty_open_file(0, O_WRONLY);
    proc->files[2] = tty_open_file(0, O_WRONLY);
}

process_t *create_process_from_jo(const uint8_t *data, uint64_t size, char **argv, char **envp)
{
    const jo_header_t *hdr = (const jo_header_t *)data;
    if (!data || jo_validate(hdr, size) < 0) { p_error("jo", "Bad jell-o header"); return NULL; }

    process_t *proc = kmalloc(sizeof(process_t));
    if (!proc) return NULL;
    memset(proc, 0, sizeof(process_t));

    proc->pid        = next_pid++;
    proc->state      = TASK_READY;
    proc->parent_pid = current_process ? current_process->pid : 0;
    proc->priority   = PRIO_NORMAL;

    void *kstack = kmalloc(32768);
    if (!kstack) { kfree(proc); return NULL; }
    proc->kstack_top = ((uintptr_t)kstack + 32768);

    if (proc->pid == 1) init_process = proc;

    if (process_populate_from_jo(proc, data, size, argv, envp) < 0) {
        kfree(kstack);
        kfree(proc);
        return NULL;
    }

    jo_init_stdio(proc);
    return proc;
}

/* Magic sniff, not extension: .jo (or an ELF with no name) routes here. */
process_t *create_process_from_image(const uint8_t *data, uint64_t size, char **argv, char **envp)
{
    if (image_is_jo(data, size))
        return create_process_from_jo(data, size, argv, envp);
    return create_process_from_elf((uint8_t *)data, argv, envp);
}

typedef int (*populate_fn_t)(process_t *proc, const uint8_t *data, uint64_t size,
                             char **argv, char **envp);
static int populate_elf_wrap(process_t *proc, const uint8_t *data, uint64_t size,
                             char **argv, char **envp)
{
    (void)size;
    return process_populate_from_elf(proc, (uint8_t *)data, argv, envp);
}
static int populate_jo_wrap(process_t *proc, const uint8_t *data, uint64_t size,
                            char **argv, char **envp)
{
    return process_populate_from_jo(proc, data, size, argv, envp);
}

static int replace_process_common(process_t *proc, const uint8_t *data, uint64_t size,
                                  char **argv, char **envp, registers_t *regs,
                                  populate_fn_t populate)
{
    int argc = 0; if (argv) while (argv[argc]) argc++;
    int envc = 0; if (envp) while (envp[envc]) envc++;

    char **kargv = kmalloc(sizeof(char *) * (argc + 1));
    if (!kargv) return -1;
    memset(kargv, 0, sizeof(char *) * (argc + 1));

    for (int i = 0; i < argc; i++) {
        size_t len = strlen(argv[i]) + 1;
        kargv[i] = kmalloc(len);
        if (!kargv[i]) goto fail_args;
        memcpy(kargv[i], argv[i], len);
    }

    char **kenvp = kmalloc(sizeof(char *) * (envc + 1));
    if (!kenvp) goto fail_args;
    memset(kenvp, 0, sizeof(char *) * (envc + 1));

    for (int i = 0; i < envc; i++) {
        size_t len = strlen(envp[i]) + 1;
        kenvp[i] = kmalloc(len);
        if (!kenvp[i]) goto fail_args;
        memcpy(kenvp[i], envp[i], len);
    }

    uint64_t *old_pml4 = proc->pml4;

    if (populate(proc, data, size, kargv, kenvp) < 0)
        goto fail_populate;

    for (int i = 3; i < MAX_FILES; i++) {
        if (proc->files[i]) {
            vfse_close(i);
            proc->files[i] = NULL;
        }
    }

    vmm_switch(proc->pml4);
    vmm_free_user_pages(old_pml4);
    pfree((void *)VIRT_TO_PHYS((uintptr_t)old_pml4));

    int cpu = get_cpu_id();
    tss_per_cpu[cpu].rsp0 = proc->kstack_top;

    extern cpu_context_t cpu_contexts[MAX_CPUS];
    cpu_contexts[cpu].kernel_stack = proc->kstack_top;

    if (proc->tls_base)
        wrmsrl(MSR_FS_BASED, proc->tls_base);
    else
        wrmsrl(MSR_FS_BASED, 0);

    for (int i = 0; i < argc; i++) kfree(kargv[i]);
    kfree(kargv);
    for (int i = 0; i < envc; i++) kfree(kenvp[i]);
    kfree(kenvp);

    return 0;

fail_populate:
    proc->pml4 = old_pml4;
fail_args:
    if (kargv) {
        for (int i = 0; i < argc; i++) if (kargv[i]) kfree(kargv[i]);
        kfree(kargv);
    }
    if (kenvp) {
        for (int i = 0; i < envc; i++) if (kenvp[i]) kfree(kenvp[i]);
        kfree(kenvp);
    }
    return -1;
}

int replace_process_with_elf(process_t *proc, uint8_t *elf_data, char **argv, char **envp, registers_t *regs)
{
    return replace_process_common(proc, elf_data, 0, argv, envp, regs, populate_elf_wrap);
}

int replace_process_with_jo(process_t *proc, const uint8_t *data, uint64_t size, char **argv, char **envp, registers_t *regs)
{
    return replace_process_common(proc, data, size, argv, envp, regs, populate_jo_wrap);
}

int replace_process_with_image(process_t *proc, const uint8_t *data, uint64_t size, char **argv, char **envp, registers_t *regs)
{
    if (image_is_jo(data, size))
        return replace_process_with_jo(proc, data, size, argv, envp, regs);
    return replace_process_with_elf(proc, (uint8_t *)data, argv, envp, regs);
}

void load_elf(uint8_t *elf_data)
{
    const Elf64_Ehdr *hdr = (const Elf64_Ehdr *)elf_data;
    if (elf_validate(hdr) < 0) {
        p_error("elf", "load_elf: invalid ELF");
        return;
    }

    const Elf64_Phdr *phdr = (const Elf64_Phdr *)(elf_data + hdr->e_phoff);

    for (int i = 0; i < hdr->e_phnum; i++) {
        if (phdr[i].p_type != PT_LOAD) continue;
        if (phdr[i].p_memsz == 0) continue;

        uintptr_t seg_start = phdr[i].p_vaddr & ~0xFFFULL;
        uintptr_t seg_end   = (phdr[i].p_vaddr + phdr[i].p_memsz + 0xFFFULL) & ~0xFFFULL;
        uint64_t  pte       = elf_flags_to_pte(phdr[i].p_flags, 1);

        for (uintptr_t page = seg_start; page < seg_end; page += 0x1000) {
            if (vmm_virt_to_phys(kernel_pml4, page) == 0) {
                void *phys = palloc_zero();
                map_page(kernel_pml4, page, (uintptr_t)phys, pte);
            }
        }

        if (phdr[i].p_filesz > 0)
            hhdm_copy_to_user(kernel_pml4, phdr[i].p_vaddr,
                              elf_data + phdr[i].p_offset, phdr[i].p_filesz);
    }

    uintptr_t stack_top = alloc_user_stack(kernel_pml4, 0 /*NX stack*/);
    uintptr_t sp = stack_top - 16;
    /* No auxv for the raw boot path — _start will get argc=0 */
    *(uint64_t *)(vmm_virt_to_phys(kernel_pml4, sp) + hhdm_offset) = 0; /* argc */

    p_info("elf", "Jumping to entry %lx, rsp %lx", hdr->e_entry, sp);
    jump_to_usermode(hdr->e_entry, sp);
}
