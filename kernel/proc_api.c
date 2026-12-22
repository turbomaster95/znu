#include <proc.h>
#include <page.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <syscall.h>
#include <gdt.h>
#include <regs.h>

extern uint64_t* vmm_create_user_pml4(void);
extern uintptr_t vmm_virt_to_phys(uint64_t *pml4, uintptr_t virt);
extern void vmm_free_user_pages(uint64_t *pml4);
extern int get_cpu_id(void);
extern uint64_t next_pid;
extern cpu_context_t cpu_contexts[MAX_CPUS];
extern struct tss tss_per_cpu[MAX_CPUS];
extern cpu_context_t main_cpu_context;

#define MAX_PROC_HANDLES 32

typedef struct {
    process_t *proc;
    uint64_t owner_pid;
    bool used;
} proc_handle_t;

static proc_handle_t proc_handles[MAX_PROC_HANDLES];

static bool proc_api_allowed(process_t *cur)
{
    if (!cur) return false;
    if (cur->pid == 1) return true;
    if (cur->exec_flags & (1ULL << 1)) return true;  // JO_F_SERVER
    return false;
}

static int proc_handle_alloc(process_t *proc, uint64_t owner)
{
    for (int i = 0; i < MAX_PROC_HANDLES; i++) {
        if (!proc_handles[i].used) {
            proc_handles[i].used = true;
            proc_handles[i].proc = proc;
            proc_handles[i].owner_pid = owner;
            return i + 1;  // 1-based handle
        }
    }
    return -1;
}

static proc_handle_t *proc_handle_get(process_t *cur, int handle)
{
    if (handle <= 0 || handle > MAX_PROC_HANDLES) return NULL;
    proc_handle_t *h = &proc_handles[handle - 1];
    if (!h->used || !h->proc) return NULL;
    if (h->owner_pid != cur->pid) return NULL;
    return h;
}

static void proc_handle_free(proc_handle_t *h)
{
    if (!h) return;
    h->used = false;
    h->proc = NULL;
    h->owner_pid = 0;
}

// Tear down a staged process that was never made runnable (not in the process
// * table, so the scheduler will never reap it for us).
static void staged_destroy(process_t *proc)
{
    if (!proc) return;
    if (proc->pml4) {
        vmm_free_user_pages(proc->pml4);
        pfree((void *)VIRT_TO_PHYS((uintptr_t)proc->pml4));
    }
    if (proc->kstack_top) kfree((void *)(proc->kstack_top - 32768));
    kfree(proc);
}

// Called from process_destroy(): reap any half-built handles still owned by a
// * dying server (DESIGNNOW.md pitfall: elfd crash must not leak staged procs).
void proc_api_process_exit(uint64_t pid)
{
    for (int i = 0; i < MAX_PROC_HANDLES; i++) {
        proc_handle_t *h = &proc_handles[i];
        if (!h->used || h->owner_pid != pid) continue;
        process_t *proc = h->proc;
        proc_handle_free(h);
        staged_destroy(proc);
    }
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

int proc_api_reparent(uint64_t pid, uint64_t parent_pid)
{
    p_debug("proc", "proc_api_reparent: pid=%llu parent_pid=%llu", (unsigned long long)pid, (unsigned long long)parent_pid);
    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t *p = processes[i];
        if (p && p->pid == pid) {
            p->parent_pid = parent_pid;
            p_debug("proc", "proc_api_reparent: found pid=%llu, reparented", (unsigned long long)pid);
            return 0;
        }
    }
    p_debug("proc", "proc_api_reparent: pid=%llu NOT FOUND", (unsigned long long)pid);
    return -ESRCH;
}

long sys_proc_new(void)
{
    if (!current_process || !proc_api_allowed(current_process)) return -EPERM;

    process_t *proc = kzalloc(sizeof(process_t));
    if (!proc) return -ENOMEM;

    proc->pid = next_pid++;
    proc->state = TASK_READY;
    proc->parent_pid = current_process->pid;
    proc->priority = PRIO_NORMAL;
    proc->pml4 = vmm_create_user_pml4();
    if (!proc->pml4) { kfree(proc); return -ENOMEM; }

    void *kstack = kmalloc(32768);
    if (!kstack) { vmm_free_user_pages(proc->pml4); kfree(proc->pml4); kfree(proc); return -ENOMEM; }
    proc->kstack_top = ((uintptr_t)kstack + 32768);
    proc->stack_min = 0x00007ffff0000000ULL;
    proc->brk_start = 0;
    proc->brk = 0;
    init_regs(proc, 0, 0);
    init_fpu(proc);

    int h = proc_handle_alloc(proc, current_process->pid);
    if (h < 0) {
        vmm_free_user_pages(proc->pml4);
        kfree(proc->pml4);
        kfree((void*)(proc->kstack_top - 32768));
        kfree(proc);
        return -ENOSPC;
    }
    return h;
}

static uint64_t prot_to_pte(uint64_t prot)
{
    uint64_t pte = PTE_PRESENT | PTE_USER;
    if (prot & 0x2) pte |= PTE_WRITABLE;  // PROT_WRITE
    if (!(prot & 0x4) && nx_supported) pte |= PTE_NX;  // !PROT_EXEC
    return pte;
}

// proc_map(handle, uva, len, prot, src_user_ptr, src_len)
// * Maps [uva, uva+len) as zeroed user pages with @prot. If @src_ptr != 0, copies
// * @src_len bytes from the caller's address space into the target mapping.
long sys_proc_map(int handle, uint64_t uva, uint64_t len, uint64_t prot,
                  uint64_t src_ptr, uint64_t src_len)
{
    if (!current_process || !proc_api_allowed(current_process)) return -EPERM;
    proc_handle_t *h = proc_handle_get(current_process, handle);
    if (!h) return -EBADF;
    process_t *proc = h->proc;
    if (!len || len > (256ULL << 20)) return -EINVAL;
    if (uva + len < uva) return -EINVAL;
    if (uva + len >= 0x0000800000000000ULL) return -EINVAL;
    if (src_len > len) return -EINVAL;
    if (src_ptr) {
        if (src_ptr >= 0x0000800000000000ULL || src_ptr + src_len > 0x0000800000000000ULL) return -EFAULT;
    }

    uint64_t pte_flags = prot_to_pte(prot);
    uint64_t page = uva & ~0xFFFULL;
    uint64_t end = (uva + len + 0xFFFULL) & ~0xFFFULL;
    for (; page < end; page += 0x1000) {
        uintptr_t phys_existing = vmm_virt_to_phys(proc->pml4, page);
        if (phys_existing == 0) {
            void *phys = palloc_zero();
            if (!phys) return -ENOMEM;
            map_page(proc->pml4, page, (uint64_t)phys, pte_flags);
        } else {
            map_page(proc->pml4, page, phys_existing, pte_flags);
        }
    }

    if (src_ptr && src_len) {
        stac();
        uint8_t *src = (uint8_t*)src_ptr;
        uint64_t copied = 0;
        while (copied < src_len) {
            uintptr_t dst_va = (uintptr_t)(uva + copied);
            uintptr_t phys = vmm_virt_to_phys(proc->pml4, dst_va);
            if (!phys) { clac(); return -EFAULT; }
            size_t page_off = dst_va & 0xFFFULL;
            size_t chunk = 0x1000 - page_off;
            if (chunk > (size_t)(src_len - copied)) chunk = (size_t)(src_len - copied);
            memcpy((void *)(phys + hhdm_offset), src + copied, chunk);
            copied += chunk;
        }
        clac();
    }
    return 0;
}

long sys_proc_protect(int handle, uint64_t uva, uint64_t len, uint64_t prot)
{
    if (!current_process || !proc_api_allowed(current_process)) return -EPERM;
    proc_handle_t *h = proc_handle_get(current_process, handle);
    if (!h) return -EBADF;
    if (!len) return 0;
    uint64_t pte_flags = prot_to_pte(prot);
    uint64_t page = uva & ~0xFFFULL;
    uint64_t end = (uva + len + 0xFFFULL) & ~0xFFFULL;
    for (; page < end; page += 0x1000) {
        uintptr_t phys = vmm_virt_to_phys(h->proc->pml4, page);
        if (phys) map_page(h->proc->pml4, page, phys, pte_flags);
    }
    return 0;
}

long sys_proc_set_tls(int handle, uint64_t base)
{
    if (!current_process || !proc_api_allowed(current_process)) return -EPERM;
    proc_handle_t *h = proc_handle_get(current_process, handle);
    if (!h) return -EBADF;
    h->proc->tls_base = (uintptr_t)base;
    return 0;
}

long sys_proc_set_meta(int handle, uint64_t entry, uint64_t rsp, uint64_t brk_start,
                       const char *uname)
{
    if (!current_process || !proc_api_allowed(current_process)) return -EPERM;
    proc_handle_t *h = proc_handle_get(current_process, handle);
    if (!h) return -EBADF;
    process_t *proc = h->proc;
    proc->entry = (uintptr_t)entry;
    proc->stack_top = (uintptr_t)rsp;
    proc->stack_min = 0x00007ffff0000000ULL;
    proc->brk_start = (uintptr_t)brk_start;
    proc->brk = (uintptr_t)brk_start;

    // name for ps
    if (uname && (uintptr_t)uname < 0x0000800000000000ULL) {
        char kbuf[64];
        size_t i = 0;
        stac();
        for (; i < sizeof(kbuf) - 1; i++) {
            if ((uintptr_t)&uname[i] >= 0x0000800000000000ULL) break;
            kbuf[i] = uname[i];
            if (kbuf[i] == '\0') break;
        }
        clac();
        kbuf[i] = '\0';
        const char *base = strrchr(kbuf, '/');
        base = base ? base + 1 : kbuf;
        strncpy(proc->name, base, sizeof(proc->name) - 1);
        proc->name[sizeof(proc->name) - 1] = '\0';
    }

    init_regs(proc, proc->entry, proc->stack_top);
    init_fpu(proc);
    return 0;
}

long sys_proc_start(int handle)
{
    if (!current_process || !proc_api_allowed(current_process)) return -EPERM;
    proc_handle_t *h = proc_handle_get(current_process, handle);
    if (!h) return -EBADF;
    process_t *proc = h->proc;

    // basic sanity
    if (!proc->entry || !proc->stack_top) return -EINVAL;

    // stdio
    for (int i = 0; i < MAX_FILES; i++) proc->files[i] = NULL;
    extern vfs_file_t* tty_open_file(int tty_index, int flags);
    proc->files[0] = tty_open_file(0, O_RDONLY);
    proc->files[1] = tty_open_file(0, O_WRONLY);
    proc->files[2] = tty_open_file(0, O_WRONLY);

    proc->parent_pid = current_process->pid;
    if (add_process(proc) < 0) return -ENOMEM;

    uint64_t pid = proc->pid;
    proc_handle_free(h);  // handle consumed
    return (long)pid;
}

// Atomically swap the staged image into @cur. Shared by the public
// * proc_exec_commit syscall (server commits itself) and the kernel-side ELF
// * exec handoff (kernel commits the original execve caller using elfd's handle).
static int staged_commit(process_t *cur, proc_handle_t *h, registers_t *regs)
{
    process_t *staged = h->proc;
    if (!staged || !staged->entry || !staged->stack_top) return -EINVAL;

    if (!cur) return -ESRCH;
    uint64_t *old_pml4 = cur->pml4;

    // close fds >2 like exec
    for (int i = 3; i < MAX_FILES; i++) {
        if (cur->files[i]) { vfse_close(i); cur->files[i] = NULL; }
    }

    cur->pml4 = staged->pml4;
    cur->entry = staged->entry;
    cur->stack_top = staged->stack_top;
    cur->stack_min = staged->stack_min;
    cur->brk = staged->brk;
    cur->brk_start = staged->brk_start;
    cur->tls_base = staged->tls_base;
    cur->tls_size = staged->tls_size;
    cur->exec_flags = staged->exec_flags;
    if (staged->name[0]) {
        strncpy(cur->name, staged->name, sizeof(cur->name) - 1);
        cur->name[sizeof(cur->name) - 1] = '\0';
    }
    memcpy(&cur->context, &staged->context, sizeof(registers_t));
    cur->context_ptr = &cur->context;
    memcpy(cur->sse_state, staged->sse_state, sizeof(cur->sse_state));

    vmm_switch(cur->pml4);
    vmm_free_user_pages(old_pml4);
    pfree((void*)VIRT_TO_PHYS((uintptr_t)old_pml4));

    int cpu = get_cpu_id();
    tss_per_cpu[cpu].rsp0 = cur->kstack_top;
    cpu_contexts[cpu].kernel_stack = cur->kstack_top;
    if (cpu == 0) main_cpu_context.kernel_stack = cur->kstack_top;

    if (cur->tls_base) {
        uint64_t fs = cur->tls_base;
        __asm__ volatile("wrmsr" : : "c"(0xC0000100U), "a"((uint32_t)fs), "d"((uint32_t)(fs >> 32)) : "memory");
    }

    // free staged shell (not in process table; pml4 now belongs to cur)
    proc_handle_free(h);
    staged->pml4 = NULL;  // transferred to cur above
    if (staged->kstack_top) kfree((void*)(staged->kstack_top - 32768));
    kfree(staged);

    // update current regs so syscall return goes to new image
    regs->rip = cur->entry;
    regs->rsp = cur->stack_top;
    regs->rax = 0;
    regs->cs = 0x23;
    regs->ss = 0x1B;
    regs->rflags = 0x202;
    return 0;
}

// Public syscall: an elfd process commits a staged image over itself.
long sys_proc_exec_commit(int handle, registers_t *regs)
{
    if (!current_process || !proc_api_allowed(current_process)) return -EPERM;
    proc_handle_t *h = proc_handle_get(current_process, handle);
    if (!h) return -EBADF;
    return staged_commit(current_process, h, regs);
}

// Kernel-side ELF exec handoff: the caller is the process that called execve;
// * @handle belongs to elfd, which built the staged image and sent us the id.
// * No owner check here (kernel is the trusted intermediary).
long proc_api_commit_handle(int handle, registers_t *regs)
{
    if (!current_process) return -ESRCH;
    if (handle <= 0 || handle > MAX_PROC_HANDLES) return -EBADF;
    proc_handle_t *h = &proc_handles[handle - 1];
    if (!h->used || !h->proc) return -EBADF;
    return staged_commit(current_process, h, regs);
}

long sys_proc_destroy(int handle)
{
    if (!current_process || !proc_api_allowed(current_process)) return -EPERM;
    proc_handle_t *h = proc_handle_get(current_process, handle);
    if (!h) return -EBADF;
    process_t *proc = h->proc;
    proc_handle_free(h);
    staged_destroy(proc);
    return 0;
}
