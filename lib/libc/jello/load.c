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
#include <errno.h>

extern void     jump_to_usermode(uintptr_t entry, uintptr_t stack);
extern uint64_t *kernel_pml4;
extern uint64_t  hhdm_offset;
extern uintptr_t vmm_virt_to_phys(uint64_t *pml4, uintptr_t virt);
extern void      vmm_free_user_pages(uint64_t *pml4);
extern void      vmm_switch(uint64_t *pml4);
extern int       get_cpu_id(void);

#define MSR_FS_BASED   0xC0000100UL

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
        p_error("jo", "hhdm_write64: unmapped user address %p", uva);
        return;
    }
    *(uint64_t *)(phys + hhdm_offset) = val;
}

static void hhdm_copy_to_user(uint64_t *pml4, uintptr_t uva, const void *src, size_t len) {
    const uint8_t *s = src;
    while (len > 0) {
        uintptr_t phys = vmm_virt_to_phys(pml4, uva);
        if (!phys) {
            p_error("jo", "hhdm_copy_to_user: unmapped user address %p", uva);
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

static uint64_t *pte_ptr_for(uint64_t *pml4, uintptr_t va)
{
    uint64_t e4 = pml4[(va >> 39) & 0x1FF];
    if (!(e4 & PTE_PRESENT)) return NULL;
    uint64_t *pdpt = (uint64_t *)((e4 & ~0xFFFULL) + hhdm_offset);
    uint64_t e3 = pdpt[(va >> 30) & 0x1FF];
    if (!(e3 & PTE_PRESENT) || (e3 & (1ULL << 7))) return NULL;
    uint64_t *pd = (uint64_t *)((e3 & ~0xFFFULL) + hhdm_offset);
    uint64_t e2 = pd[(va >> 21) & 0x1FF];
    if (!(e2 & PTE_PRESENT) || (e2 & (1ULL << 7))) return NULL;
    uint64_t *pt = (uint64_t *)((e2 & ~0xFFFULL) + hhdm_offset);
    return &pt[(va >> 12) & 0x1FF];
}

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

#define USER_STACK_BASE  0x00007ffff0000000ULL
#define STACK_PAGES      16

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

#define PUSH_AUXV(sp, pml4, t, v) do {        \
    (sp) -= 8; hhdm_write64(pml4, sp, (v));   \
    (sp) -= 8; hhdm_write64(pml4, sp, (t));   \
} while (0)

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

static uintptr_t jo_build_stack(process_t *proc,
                                uintptr_t stack_top,
                                char **argv, int argc,
                                char **envp, int envc,
                                uintptr_t entry,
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

    uintptr_t u_execfn = 0;
    if (execfn) {
        size_t len = strlen(execfn) + 1;
        sp -= len;
        sp &= ~7ULL;
        hhdm_copy_to_user(pml4, sp, execfn, len);
        u_execfn = sp;
    }

    const char *platform_str = "x86_64";
    sp -= strlen(platform_str) + 1;
    sp &= ~7ULL;
    hhdm_copy_to_user(pml4, sp, platform_str, strlen(platform_str) + 1);
    uintptr_t u_platform = sp;

    uintptr_t u_random = push_random_bytes(pml4, &sp);

    int n_auxv = 17 + (u_execfn ? 1 : 0);
    int total_slots = n_auxv + (envc + 1) + (argc + 1) + 1;
    if (total_slots & 1) sp -= 8;
    sp &= ~0xFULL;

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
    PUSH_AUXV(sp, pml4, AT_BASE,    0);
    PUSH_AUXV(sp, pml4, AT_HWCAP,   0);
    PUSH_AUXV(sp, pml4, AT_PAGESZ,  0x1000);
    PUSH_AUXV(sp, pml4, AT_ENTRY,   entry);
    PUSH_AUXV(sp, pml4, AT_PHENT,   0);
    PUSH_AUXV(sp, pml4, AT_PHNUM,   0);
    PUSH_AUXV(sp, pml4, AT_PHDR,    0);

    sp -= 8; hhdm_write64(pml4, sp, 0);
    for (int i = envc - 1; i >= 0; i--) {
        sp -= 8; hhdm_write64(pml4, sp, uenvp[i]);
    }
    sp -= 8; hhdm_write64(pml4, sp, 0);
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
    for (int i = 256; i < 512; i++)
        pml4[i] = kernel_pml4[i];
    return pml4;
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
    *(uint32_t *)(fxbuf + 24) = 0x1F80;
    memcpy(proc->sse_state, fxbuf, 512);
}

int image_is_jo(const void *data, uint64_t size)
{
    return jo_is_image(data, size);
}

static int jo_load_image(process_t *proc, const uint8_t *data, const jo_header_t *hdr)
{
    uint64_t pte_flags = PTE_PRESENT | PTE_WRITABLE | PTE_USER;  // RWX: flat image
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
    if (pages > 4096) pages = 4096;
    return (int)pages;
}

int process_populate_from_jo(process_t *proc, const uint8_t *data, uint64_t size, char **argv, char **envp)
{
    const jo_header_t *hdr = (const jo_header_t *)data;
    if (jo_validate(hdr, size) < 0) { p_error("jo", "Bad jell-o header"); return -1; }

    uint64_t *pml4 = vmm_create_user_pml4();
    if (!pml4) return -1;

    process_t staging;
    memset(&staging, 0, sizeof(staging));
    staging.pml4 = pml4;

    if (jo_load_image(&staging, data, hdr) < 0) return -1;

    int stack_exec = !!(hdr->flags & JO_F_NX_STACK);
    uintptr_t stack_top = alloc_user_stack_sized(pml4, stack_exec, jo_stack_pages(hdr));
    if (!stack_top) return -1;

    int argc = 0; if (argv) while (argv[argc]) argc++;
    int envc = 0; if (envp) while (envp[envc]) envc++;
    const char *execfn = (argc > 0) ? argv[0] : NULL;

    uintptr_t entry = (uintptr_t)(hdr->load_vaddr + hdr->entry_off);
    uintptr_t new_rsp = jo_build_stack(&staging, stack_top, argv, argc, envp, envc,
                                       entry, execfn);
    if (!new_rsp) return -1;

    proc->pml4        = pml4;
    proc->entry       = entry;
    proc->stack_top   = new_rsp;
    proc->stack_min   = USER_STACK_BASE;
    proc->brk_start   = (uintptr_t)((hdr->load_vaddr + hdr->mem_size + 0xFFFULL) & ~0xFFFULL);
    proc->brk         = proc->brk_start;
    proc->tls_base    = 0;
    proc->tls_size    = 0;
    proc->exec_flags  = hdr->flags;

    init_regs(proc, proc->entry, proc->stack_top);
    init_fpu(proc);
    return 0;
}

uint64_t next_pid = 1;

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
    proc->parent_pid = (current_process && !current_process->is_kthread)
                       ? current_process->pid : 0;
    proc->priority   = PRIO_NORMAL;
    if (argv && argv[0]) {
        const char *base = strrchr(argv[0], '/');
        base = base ? base + 1 : argv[0];
        strncpy(proc->name, base, sizeof(proc->name) - 1);
    }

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

// Magic-sniffing dispatcher: only jell-o is loaded in-kernel.
// * ELF loading is delegated to the userspace elfd daemon (user/elfd).
process_t *create_process_from_image(const uint8_t *data, uint64_t size, char **argv, char **envp)
{
    if (image_is_jo(data, size))
        return create_process_from_jo(data, size, argv, envp);

    p_warn("loader", "ELF image: kernel no longer loads ELF (delegate to /bin/elfd)");
    return NULL;
}

int replace_process_with_jo(process_t *proc, const uint8_t *data, uint64_t size, char **argv, char **envp, registers_t *regs)
{
    (void)regs;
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
    if (process_populate_from_jo(proc, data, size, kargv, kenvp) < 0) {
        proc->pml4 = old_pml4;
        goto fail_args;
    }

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

    if (proc->tls_base) wrmsrl(MSR_FS_BASED, proc->tls_base);
    else wrmsrl(MSR_FS_BASED, 0);

    for (int i = 0; i < argc; i++) kfree(kargv[i]);
    kfree(kargv);
    for (int i = 0; i < envc; i++) kfree(kenvp[i]);
    kfree(kenvp);
    return 0;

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

int replace_process_with_image(process_t *proc, const uint8_t *data, uint64_t size, char **argv, char **envp, registers_t *regs)
{
    if (image_is_jo(data, size))
        return replace_process_with_jo(proc, data, size, argv, envp, regs);

    p_warn("loader", "ELF exec: kernel no longer loads ELF (delegate to /bin/elfd)");
    return -ENOEXEC;
}

// Legacy boot helper: kept as a no-op stub name for compatibility; kernel boot
// * now uses jell-o images.
void load_elf(uint8_t *elf_data)
{
    (void)elf_data;
    p_error("jo", "load_elf() removed: use a jell-o (.jo) image");
}
