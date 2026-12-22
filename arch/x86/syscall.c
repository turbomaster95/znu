#include <stdint.h>
#include <stdlib.h>
#include <syscall.h>
#include <stddef.h>
#include <string.h>
#include <proc.h>
#include <vfs.h>
#include <vfse.h>
#include <page.h>
#include <misc.h>
#include <stdio.h>
#include <errno.h>
#include <kernel/display.h>
#include <kernel/tty.h>
#include <elf.h>
#include <fcntl.h>
#include <entropy.h>
#include <regs.h>
#include <ipc.h>
#include <znu_syscalls.h>
#include <sysctl.h>

extern void hcf(void);
extern void enable_nx_bit(void);
extern void syscall_entry(void);
extern void kernel_reboot(void);
extern void kernel_shutdown(void);
extern drbg_ctx_t k_drbg;

#define GRND_NONBLOCK 0x0001
#define GRND_RANDOM   0x0002
#define MSR_STAR         0xC0000081
#define MSR_LSTAR        0xC0000082
#define MSR_SFMASK       0xC0000084
#define MSR_GS_BASE      0xC0000101
#define MSR_KERNEL_GS_BASE 0xC0000102
#define EFER_MSR 0xC0000080
#define EFER_SCE (1 << 0) // System Call Enable

extern size_t keyboard_read(char* buf, size_t count);

#include <sys/stat.h>

bool is_user_addr(void* ptr, size_t len) {
    uintptr_t addr = (uintptr_t)ptr;
    if (addr >= 0x0000800000000000ULL || (addr + len) > 0x0000800000000000ULL) {
        return false;
    }
    return true;
}

cpu_context_t main_cpu_context;

void x86_64_gs_init(uintptr_t kernel_stack_top) {
    main_cpu_context.kernel_stack = kernel_stack_top;
    main_cpu_context.user_stack_scratch = 0;

    uintptr_t addr = (uintptr_t)&main_cpu_context;

    wrmsr(MSR_GS_BASE, (uint32_t)addr, (uint32_t)(addr >> 32));
    wrmsr(MSR_KERNEL_GS_BASE, (uint32_t)addr, (uint32_t)(addr >> 32)); 

}

void gs_init(uintptr_t kernel_stack_top) {
    x86_64_gs_init(kernel_stack_top);
}

void syscall_init(void) {
    x86_64_syscall_init();
}

void enable_syscalls(void) {
}

void x86_64_syscall_init(void) {
    uint32_t lo, hi;

    uint32_t kernel_base = 0x08;
    uint32_t user_base = 0x10; // (0x10 + 8 = 0x18 for SS, 0x10 + 16 = 0x20 for CS)

    hi = (user_base << 16) | kernel_base;
    lo = 0;
    wrmsr(MSR_STAR, lo, hi);

    uintptr_t entry = (uintptr_t)syscall_entry;
    wrmsr(MSR_LSTAR, (uint32_t)entry, (uint32_t)(entry >> 32));

    wrmsr(MSR_SFMASK, 0x700, 0);

    // Enables the No-Execute bit in the EFER register so we can set pages to not be able to be executed
    enable_nx_bit();
    p_info("sys", "Syscall MSRs initialized.");

    uint32_t low, high;
    asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(EFER_MSR));

    low |= EFER_SCE;

    asm volatile("wrmsr" : : "a"(low), "d"(high), "c"(EFER_MSR));
}

long sys_read(int fd, void* buf, size_t count) {
    if (fd < 0 || fd >= MAX_FILES) return -1;
    if (!buf || !is_user_addr(buf, count)) return -1;
    if (!current_process) return -1;
    
    vfs_file_t* file = current_process->files[fd];

    if (!file) return -1;

    int ret = file->node->ops->read(
  	  file->node,
  	  buf,
  	  count,
  	  file->pos
    );
    if (ret > 0) file->pos += ret;
    return (long)ret;
}

long sys_write(int fd, const void* buf, size_t count) {
    if (!current_process) return -1;

    if (fd < 0 || fd >= MAX_FILES)
        return -1;

    if (!buf || !is_user_addr((void*)buf, count))
        return -1;

    vfs_file_t* file = current_process->files[fd];

    if (!file) return -1;

    if (!(file->flags & O_WRONLY) &&
        !(file->flags & O_RDWR))
        return -1;

    int ret = file->node->ops->write(
  	  file->node,
  	  buf,
  	  count,
  	  file->pos
    );

    if (ret > 0)
        file->pos += ret;

    return (long)ret;
}

int sys_open(const char* path, int flags) {
    if (!path) return -EFAULT;
    if (!is_user_addr((void*)path, 1)) return -EFAULT;
    if (!current_process) return -EPERM;

    if (is_user_addr((void*)path, 8)) {
//        debugln("[sys] DEBUG: Path points to: '%c%c%c%c'", 
  //              path[0], path[1], path[2], path[3]);
    }

    stac();
    char kpath[256];
    size_t i;
    for (i = 0; i < 255; i++) {
        if (!is_user_addr((void*)&path[i], 1)) {
            clac();
            return -EFAULT;
        }
        kpath[i] = path[i];
        if (kpath[i] == '\0') break;
    }
    kpath[i] = '\0';
    clac();

    if (kpath[0] == '\0') return -ENOENT;

    char abspath[4096];
    vfse_resolve_path(kpath, abspath, sizeof(abspath));
    
    vfs_node_t* node = vfs_path_to_node(abspath);
    if (!node && (flags & O_CREAT)) {
        char* last_slash = strrchr(abspath, '/');
        if (!last_slash) return -ENOENT; // Should not happen with absolute paths
        
        char filename[128];
        strncpy(filename, last_slash + 1, 127);
        *last_slash = '\0'; // abspath is now the parent directory path
        
        vfs_node_t* parent = vfs_path_to_node(strlen(abspath) == 0 ? "/" : abspath);
        
        if (parent && parent->ops->create) {
            node = parent->ops->create(parent, filename, VFS_FILE);
        } else {
            return -EROFS; // Error: Read-only file system
        }
    }
    if (!node) return -ENOENT; // File not found

    if ((flags & O_DIRECTORY) && node->type != VFS_DIRECTORY) return -ENOTDIR;

    for (int i = 3; i < MAX_FILES; i++) {
        if (current_process->files[i] == NULL) {
            vfs_file_t* file = (vfs_file_t*)kmalloc(sizeof(vfs_file_t));
            if (!file) return -ENOMEM;

            file->node = node;
            file->pos = 0;
            file->flags = flags;
            current_process->files[i] = file;
            return i;
        }
    }
    
    return -EMFILE;
}

int sys_close(int fd) {
    if (fd < 3) return -1;
    if (fd < 0 || fd >= MAX_FILES) return -1;
    if (current_process->files[fd]) {
        kfree(current_process->files[fd]);
        current_process->files[fd] = NULL;
        return 0;
    }
    return -1;
}

int sys_getdents(int fd, void* buf, size_t count) {
    vfs_file_t* file = current_process->files[fd];
    if (!file || file->node->type != VFS_DIRECTORY) return -1;

    if (file->node->is_mountpoint && file->node->ops->readdir) {
        int bytes = file->node->ops->readdir(file->node, file->pos, buf, count);
        if (bytes > 0) {
            file->pos += (bytes / sizeof(znu_dirent_t));
        }
        return bytes;
    }

    znu_dirent_t kdent;
    int read = 0;
    int skip = file->pos;
    
    vfs_node_t* child = file->node->children;
    for (int i = 0; i < skip && child; i++) {
        child = child->next;
    }

    uint8_t* user_ptr = (uint8_t*)buf;
    int count_found = 0;
    while (child) {
        count_found++;
        if (read + sizeof(znu_dirent_t) <= count) {
            memset(&kdent, 0, sizeof(kdent));
            strncpy(kdent.name, child->name, 127);
            kdent.type = child->type;
            kdent.size = child->size;
            
            memcpy(user_ptr + read, &kdent, sizeof(kdent));
            read += sizeof(znu_dirent_t);
            file->pos++;
        }
        child = child->next;
    }

    return read;
}

struct sysinfo {
    long uptime;
    unsigned long loads[3];
    unsigned long totalram;
    unsigned long freeram;
    unsigned long sharedram;
    unsigned long bufferram;
    unsigned long totalswap;
    unsigned long freeswap;
    unsigned short procs;
    unsigned long totalhigh;
    unsigned long freehigh;
    unsigned int mem_unit;
    char _f[20-2*sizeof(long)-sizeof(int)];
};

extern uint64_t pmm_get_total_pages(void);
extern uint64_t pmm_get_free_pages(void);
extern int process_count;

int sys_sysinfo(struct sysinfo* info) {
    if (!info || !is_user_addr(info, sizeof(struct sysinfo))) return -1;
    
    struct sysinfo kinfo;
    memset(&kinfo, 0, sizeof(kinfo));
    
    kinfo.totalram = pmm_get_total_pages() * 4096;
    kinfo.freeram = pmm_get_free_pages() * 4096;
    {
        unsigned n = 0;
        if (idle_process) n++;
        n += (unsigned)kthread_get_count();
        for (int i = 0; i < MAX_PROCESSES; i++) {
            if (processes[i] && processes[i]->state != TASK_ZOMBIE) n++;
        }
        kinfo.procs = (unsigned short)n;
    }
    kinfo.mem_unit = 1;
    
    memcpy(info, &kinfo, sizeof(struct sysinfo));
    return 0;
}

int sys_stat(const char* path, struct stat* buf) {
    if (!path || !is_user_addr((void*)path, 1)) return -1;
    if (!buf || !is_user_addr(buf, sizeof(struct stat))) return -1;

    char kpath[256];
    size_t i;
    for (i = 0; i < 255; i++) {
        if (!is_user_addr((void*)&path[i], 1)) return -1;
        kpath[i] = path[i];
        if (kpath[i] == '\0') break;
    }
    kpath[i] = '\0';

    vfs_node_t* node = vfs_path_to_node(kpath);
    if (!node) return -1;

    struct stat kstat;
    memset(&kstat, 0, sizeof(kstat));
    kstat.st_size = node->size;
    kstat.st_uid = node->uid;
    kstat.st_gid = node->gid;
    
    if (node->type == VFS_FILE) kstat.st_mode = S_IFREG | 0755;
    else if (node->type == VFS_DIRECTORY) kstat.st_mode = S_IFDIR | 0755;
    
    memcpy(buf, &kstat, sizeof(struct stat));
    return 0;
}

int sys_fstat(int fd, struct stat* buf) {
    if (fd < 0 || fd >= MAX_FILES) return -1;
    if (!buf || !is_user_addr(buf, sizeof(struct stat))) return -1;
    if (!current_process || !current_process->files[fd]) return -1;

    vfs_node_t* node = current_process->files[fd]->node;
    if (!node) return -1;

    struct stat kstat;
    memset(&kstat, 0, sizeof(kstat));
    kstat.st_size = node->size;
    kstat.st_uid = node->uid;
    kstat.st_gid = node->gid;
    
    if (node->type == VFS_FILE) kstat.st_mode = S_IFREG | 0755;
    else if (node->type == VFS_DIRECTORY) kstat.st_mode = S_IFDIR | 0755;

    memcpy(buf, &kstat, sizeof(struct stat));
    return 0;
}

// Pack a loader request as: path\0 argv[]\0 \0 envp[]\0 \0 (<= ZIPC_MAX_DATA).
static uint32_t loader_pack_args(uint8_t *buf, uint32_t cap,
                                 const char *path, char **argv, char **envp)
{
    uint32_t off = 0;
#define LOADER_PUT(s) do {                                  \
        size_t l_ = strlen(s) + 1;                          \
        if ((uint64_t)off + l_ > cap) return 0;              \
        memcpy(buf + off, (s), l_); off += (uint32_t)l_;     \
    } while (0)
    if (!path) return 0;
    LOADER_PUT(path);
    if (argv) for (int i = 0; argv[i]; i++) LOADER_PUT(argv[i]);
    if (off + 1 > cap) return 0;
    buf[off++] = 0;
    if (envp) for (int i = 0; envp[i]; i++) LOADER_PUT(envp[i]);
    if (off + 1 > cap) return 0;
    buf[off++] = 0;
    return off;
#undef LOADER_PUT
}

int sys_spawn(const char* path, char** argv, char** envp, registers_t* regs) {
    if (!current_process) return -1;

    // Re-entered after an elfd RPC blocked us? Consume the reply first.
    {
        uint64_t word[4]; uint32_t rlen = 0;
        long rr = zipc_loader_result(word, NULL, 0, &rlen);
        if (rr == 1) {
            if ((int64_t)word[0] < 0) return (long)(int64_t)word[0];
            // proc_start() parented the child to elfd; give it back so the
            // * original caller (usually init) can wait() for it.
            proc_api_reparent(word[1], current_process->pid);
            return (long)word[1];                   // new pid
        }
        if (rr == -EAGAIN) {
            return zipc_loader_call(regs, "elfd", 0, 0, 0, NULL, 0);  // re-park, rewind rip
        }
        if (rr < 0) return rr;
    }

    if (!path || !is_user_addr((void*)path, 1)) return -1;
    stac();
    char kpath[256];
    size_t i;
    for (i = 0; i < 255; i++) {
        if (!is_user_addr((void*)&path[i], 1)) { clac(); return -1; }
        kpath[i] = path[i];
        if (kpath[i] == '\0') break;
    }
    kpath[i] = '\0';


    vfs_node_t* node = vfs_path_to_node(kpath);
    if (!node || node->type != VFS_FILE) {
        clac();
        return -1;
    }

    char** k_argv = NULL;
    if (argv && is_user_addr(argv, sizeof(char*))) {
        int argc = 0;
        while (is_user_addr(&argv[argc], sizeof(char*)) && argv[argc]) argc++;
        k_argv = kmalloc(sizeof(char*) * (argc + 1));
        for (int j = 0; j < argc; j++) {
            char* u_arg = argv[j];
            char* k_arg = kmalloc(256);
            int l;
            for (l = 0; l < 255; l++) {
                if (!is_user_addr(&u_arg[l], 1)) break;
                k_arg[l] = u_arg[l];
                if (k_arg[l] == '\0') break;
            }
            k_arg[l] = '\0';
            k_argv[j] = k_arg;
        }
        k_argv[argc] = NULL;
    }

    char** k_envp = NULL;
    if (envp && is_user_addr(envp, sizeof(char*))) {
        int envc = 0;
        while (is_user_addr(&envp[envc], sizeof(char*)) && envp[envc]) envc++;
        k_envp = kmalloc(sizeof(char*) * (envc + 1));
        for (int j = 0; j < envc; j++) {
            char* u_env = envp[j];
            char* k_env = kmalloc(256);
            int l;
            for (l = 0; l < 255; l++) {
                if (!is_user_addr(&u_env[l], 1)) break;
                k_env[l] = u_env[l];
                if (k_env[l] == '\0') break;
            }
            k_env[l] = '\0';
            k_envp[j] = k_env;
        }
        k_envp[envc] = NULL;
    }

    uint8_t* image = NULL;
    bool allocated = false;
    if (node->ops && node->ops->read) {
        image = kmalloc(node->size);
        allocated = true;
        if (!image) { clac(); return -1; }
        int read_bytes = node->ops->read(node, image, node->size, 0);
        if (read_bytes <= 0) { kfree(image); clac(); return -1; }
    } else {
        image = (uint8_t*)node->data;
    }

    // Only jell-o images are spawned in-kernel. ELF is delegated to /bin/elfd.
    extern int image_is_jo(const void *data, uint64_t size);
    extern process_t* create_process_from_jo(const uint8_t* data, uint64_t size, char** argv, char** envp);
    process_t* proc = NULL;
    if (image_is_jo(image, node->size)) {
        proc = create_process_from_jo(image, node->size, k_argv, k_envp);
    } else {
        uint8_t blob[ZIPC_MAX_DATA];
        uint32_t blen = loader_pack_args(blob, sizeof blob, kpath, k_argv, k_envp);
        long r = -E2BIG;
        if (blen) {
            r = zipc_loader_call(regs, "elfd", ELFD_SPAWN,
                                 current_process->pid, 0, blob, blen);
        }
        if (allocated && image) kfree(image);
        if (k_argv) { for (int j=0; k_argv[j]; j++) kfree(k_argv[j]); kfree(k_argv); }
        if (k_envp) { for (int j=0; k_envp[j]; j++) kfree(k_envp[j]); kfree(k_envp); }
        clac();
        return r;                               // ZIPC_BLOCK parks the caller
    }

    if (allocated && image) kfree(image);
    if (k_argv) { for (int j=0; k_argv[j]; j++) kfree(k_argv[j]); kfree(k_argv); }
    if (k_envp) { for (int j=0; k_envp[j]; j++) kfree(k_envp[j]); kfree(k_envp); }

    if (!proc) { clac(); return -1; }
    if (current_process) proc->parent_pid = current_process->pid;
    add_process(proc);
    clac();
    return (int)proc->pid;
}

long sys_brk(void* addr) {
    if (!current_process) return -1;
    if (!addr) return (long)current_process->brk;

    uintptr_t new_brk = (uintptr_t)addr;
    if (new_brk < current_process->brk_start) return -1;

    if (new_brk > current_process->brk) {
        uintptr_t start = PAGE_ALIGN_UP(current_process->brk);
        uintptr_t end = PAGE_ALIGN_UP(new_brk);
        for (uintptr_t p = start; p < end; p += 4096) {
            void* phys = palloc_zero();
            map_page(current_process->pml4, p, (uint64_t)phys, PTE_PRESENT | PTE_WRITABLE | PTE_USER);
        }
    }
    current_process->brk = new_brk;
    return (long)current_process->brk;
}

void* sys_mmap(void* addr, size_t len, int prot, int flags, int fd, uint64_t offset) {
    if (!current_process) return (void*)-1;
    
    if (!(flags & 0x20)) { // MAP_ANONYMOUS is 0x20 on Linux
        return (void*)-1;
    }

    static uintptr_t mmap_bump = 0x0000600000000000;
    if (!addr) {
        addr = (void*)mmap_bump;
        mmap_bump += PAGE_ALIGN_UP(len);
    }

    uintptr_t start = (uintptr_t)addr;
    uintptr_t end = start + len;
    for (uintptr_t p = PAGE_ALIGN_DOWN(start); p < end; p += 4096) {
        void* phys = palloc_zero();
        map_page(current_process->pml4, p, (uint64_t)phys, PTE_PRESENT | PTE_WRITABLE | PTE_USER);
    }

    return addr;
}

long sys_fork(registers_t* regs) {
    if (!current_process) return -1;


    extern process_t* clone_process(process_t* src, registers_t* regs);
    process_t* child = clone_process(current_process, regs);

    if (!child) {
        debugerr("[sys_fork] clone_process returned NULL!");
        return -1;
    }
    
    return (long)child->pid;
}

long sys_execve(const char* path, char** argv, char** envp, registers_t* regs) {
    if (!current_process) return -1;

    // Re-entered after the elfd RPC parked us? elfd replies with a staged
    // * proc handle; commit it over this process and jump to the new entry.
    {
        uint64_t word[4]; uint32_t rlen = 0;
        long rr = zipc_loader_result(word, NULL, 0, &rlen);
        if (rr == 1) {
            if ((int64_t)word[0] < 0) return (long)(int64_t)word[0];
            extern long proc_api_commit_handle(int handle, registers_t *regs);
            long cr = proc_api_commit_handle((int)word[1], regs);
            if (cr < 0) return cr;
            vmm_switch(current_process->pml4);
            regs->rip = current_process->entry;
            regs->rsp = current_process->stack_top;
            regs->rax = 0;
            return 0;
        }
        if (rr == -EAGAIN)
            return zipc_loader_call(regs, "elfd", 0, 0, 0, NULL, 0);  // re-park, rewind rip
        if (rr < 0) return rr;
    }

    // --- FIX 1: stac() around user memory reads ---
    stac();
    char kpath[256];
    size_t i;
    for (i = 0; i < 255; i++) {
        if (!is_user_addr((void*)&path[i], 1)) { clac(); return -1; }
        kpath[i] = path[i];
        if (kpath[i] == '\0') break;
    }
    kpath[i] = '\0';
    clac();

    p_info("sys", "PID %d EXECVE: %s", current_process->pid, kpath);

    char abspath[4096];
    vfse_resolve_path(kpath, abspath, sizeof(abspath));

    vfs_node_t* node = vfs_path_to_node(abspath);
    if (!node || node->type != VFS_FILE) {
        return -ENOENT;
    }

    uint8_t* image = kmalloc(node->size);
    if (!image) return -ENOMEM;

    int bytes_read = vfs_read(node, image, node->size, 0);
    if (bytes_read != (int)node->size) {
        kfree(image);
        return -EIO;
    }

    // --- FIX 2: Copy argv/envp to kernel space (same pattern as sys_spawn) ---
    char** k_argv = NULL;
    if (argv && is_user_addr(argv, sizeof(char*))) {
        stac();
        int argc = 0;
        while (is_user_addr(&argv[argc], sizeof(char*)) && argv[argc]) argc++;
        k_argv = kmalloc(sizeof(char*) * (argc + 1));
        for (int j = 0; j < argc; j++) {
            char* u_arg = argv[j];
            char* k_arg = kmalloc(256);
            int l;
            for (l = 0; l < 255; l++) {
                if (!is_user_addr(&u_arg[l], 1)) break;
                k_arg[l] = u_arg[l];
                if (k_arg[l] == '\0') break;
            }
            k_arg[l] = '\0';
            k_argv[j] = k_arg;
        }
        k_argv[argc] = NULL;
        clac();
    }

    char** k_envp = NULL;
    if (envp && is_user_addr(envp, sizeof(char*))) {
        stac();
        int envc = 0;
        while (is_user_addr(&envp[envc], sizeof(char*)) && envp[envc]) envc++;
        k_envp = kmalloc(sizeof(char*) * (envc + 1));
        for (int j = 0; j < envc; j++) {
            char* u_env = envp[j];
            char* k_env = kmalloc(256);
            int l;
            for (l = 0; l < 255; l++) {
                if (!is_user_addr(&u_env[l], 1)) break;
                k_env[l] = u_env[l];
                if (k_env[l] == '\0') break;
            }
            k_env[l] = '\0';
            k_envp[j] = k_env;
        }
        k_envp[envc] = NULL;
        clac();
    }

    // Only jell-o images are loaded in-kernel. ELF is handled by the userspace elfd.
    extern int image_is_jo(const void *data, uint64_t size);
    extern int replace_process_with_jo(process_t *proc, const uint8_t *data, uint64_t size,
                                       char **argv, char **envp, registers_t *regs);
    if (!image_is_jo(image, node->size)) {
        uint8_t blob[ZIPC_MAX_DATA];
        uint32_t blen = loader_pack_args(blob, sizeof blob, kpath, k_argv, k_envp);
        long r = -E2BIG;
        if (blen) {
            p_info("sys", "PID %d ELF %s -> /bin/elfd", current_process->pid, kpath);
            r = zipc_loader_call(regs, "elfd", ELFD_EXEC,
                                 current_process->pid, 0, blob, blen);
        }
        kfree(image);
        if (k_argv) { for (int j=0; k_argv[j]; j++) kfree(k_argv[j]); kfree(k_argv); }
        if (k_envp) { for (int j=0; k_envp[j]; j++) kfree(k_envp[j]); kfree(k_envp); }
        return r;                               // ZIPC_BLOCK parks the caller
    }

    int result = replace_process_with_jo(current_process, image, node->size, k_argv, k_envp, regs);

    kfree(image);
    if (k_argv) { for (int j=0; k_argv[j]; j++) kfree(k_argv[j]); kfree(k_argv); }
    if (k_envp) { for (int j=0; k_envp[j]; j++) kfree(k_envp[j]); kfree(k_envp); }
    if (result < 0) return result;

    vmm_switch(current_process->pml4);

    regs->rip = current_process->entry;
    regs->rsp = current_process->stack_top;
    regs->rax = 0;  // execve returns 0 on success (x86_64 ABI)

    return 0;
}   

long sys_ioctl(int fd, unsigned long request, void* argp) {
    if (!current_process)
        return -1;

    if (fd < 0 || fd >= MAX_FILES)
        return -1;

    vfs_file_t* file = current_process->files[fd];

    if (!file || !file->node)
        return -1;

    // tty device
    if (file->node->type == VFS_DEVICE) {
        tty_device_t* dev =
            (tty_device_t*)file->node->internal_data;

        if (dev && dev->tty) {
            return tty_ioctl(request, argp);
        }
    }

    return -1;
}

uint64_t sys_mount(uint64_t source_ptr, uint64_t target_ptr, uint64_t fstype_ptr) {
    disable_smap();
    const char* source = (const char*)source_ptr;
    const char* target = (const char*)target_ptr;
    const char* fstype = (const char*)fstype_ptr;

    if (!source || !target || !fstype) {
        enable_smap();
        return -EINVAL;
    }


    if (!vfs_mount(source, fstype, target)) {
        enable_smap();
        return -1; 
    }
    enable_smap();
    return 0; // Success
}

long sys_getrandom(void* buf, size_t buflen, unsigned int flags) {
    if (!buf || buflen == 0) return -1;
    
    if (!is_user_addr(buf, buflen)) return -1;

    // ensure_initialized();

    secure_random_bytes(&k_drbg, (uint8_t*)buf, buflen);

    return (long)buflen;
}

long sys_sigreturn(registers_t* regs) {
    if (!current_process || !current_process->inside_signal_handler) {
        return -1;
    }

    memcpy(regs, &current_process->saved_user_context, sizeof(registers_t));

    current_process->inside_signal_handler = false;

    return regs->rax;
}

long sys_arch_prctl(int code, unsigned long addr) {
    
    if (code == ARCH_SET_FS) {
        if (!is_user_addr((void*)addr, 1)) {
            debugerr("[sys_arch_prctl] Security alert: Address %p rejected by is_user_addr!", (void*)addr);
            return -1;
        }

        uint32_t low = (uint32_t)addr;
        uint32_t high = (uint32_t)(addr >> 32);
        wrmsr(MSR_FS_BASE, low, high);
        
        return 0;
    }
    
    debugerr("[sys_arch_prctl] Invalid code parameter: 0x%x", code);
    return -22; 
}

struct iovec {
    void  *iov_base;     // Starting address
    size_t iov_len;      // Number of bytes to transfer
};

struct zfilt_result {
    int status_code;
    size_t processed_bytes;
};

#define ZFILT_MAX_BYTECODE_SIZE (1024 * 1024) // 1 mb

long sys_zfilt(const void* code_ptr, size_t len, struct zfilt_result* res_ptr) {
    if (!code_ptr || len == 0 || len > ZFILT_MAX_BYTECODE_SIZE) {
        return -EINVAL;
    }

    if (!is_user_addr((void*)code_ptr, len)) {
        return -EFAULT;
    }

    if (res_ptr && !is_user_addr((void*)res_ptr, sizeof(struct zfilt_result))) {
        return -EFAULT;
    }

    uint8_t* kbuf = (uint8_t*)kmalloc(len);
    if (!kbuf) {
        return -ENOMEM;
    }

    stac();

    memcpy(kbuf, code_ptr, len);

    clac();

    int ret = 0;
    // ret = execute_or_verify_bytecode(kbuf, len);

    if (res_ptr) {
        struct zfilt_result kres;
        kres.status_code = ret;
        kres.processed_bytes = (ret == 0) ? len : 0;

        stac();
        memcpy(res_ptr, &kres, sizeof(struct zfilt_result));
        clac();
    }

    kfree(kbuf);

    return (long)ret;
}

uint64_t syscall_handler(registers_t* regs) {
    // debugln("kstack_top=0x%lx RSP=0x%lx depth=%lu",
     //   current_process->kstack_top, (uint64_t)__builtin_frame_address(0),
       // current_process->kstack_top - (uint64_t)__builtin_frame_address(0));   
    int64_t num = (int64_t)regs->rax;
    uint64_t arg1 = regs->rdi;
    uint64_t arg2 = regs->rsi;
    uint64_t arg3 = regs->rdx;
    uint64_t arg4 = regs->r10;
    uint64_t arg5 = regs->r8;
    uint64_t arg6 = regs->r9;

    //debugln("syscall: %d (arg1: %p)", num, (void*)regs->rdi);

    switch (num) {
        case 0: // read
            regs->rax = (uint64_t)sys_read((int)arg1, (void*)arg2, (size_t)arg3);
            return (uint64_t)regs;
        case 1: // write
            regs->rax = (uint64_t)sys_write((int)arg1, (const void*)arg2, (size_t)arg3);
            return (uint64_t)regs;
        case 2: // open
            regs->rax = (uint64_t)sys_open((const char*)arg1, (int)arg2);
            return (uint64_t)regs;
        case 3: // close
            regs->rax = (uint64_t)sys_close((int)arg1);
            return (uint64_t)regs;
        case 4: // stat
            regs->rax = (uint64_t)sys_stat((const char*)arg1, (struct stat*)arg2);
            return (uint64_t)regs;
        case 5: // fstat
            regs->rax = (uint64_t)sys_fstat((int)arg1, (struct stat*)arg2);
            return (uint64_t)regs;
        case 6: // lstat
            regs->rax = (uint64_t)sys_stat((const char*)arg1, (struct stat*)arg2);
            return (uint64_t)regs;
        case 9: // mmap
            regs->rax = (uint64_t)sys_mmap((void*)arg1, (size_t)arg2, (int)arg3, (int)arg4, (int)arg5, 0);
            return (uint64_t)regs;
        case 12: // brk
            regs->rax = (uint64_t)sys_brk((void*)arg1);
            return (uint64_t)regs;
        case 15: // sys_sigreturn
            regs->rax = (uint64_t)sys_sigreturn(regs);
            return (uint64_t)regs;
        case 16: // ioctl
            regs->rax = (uint64_t)sys_ioctl((int)arg1, (unsigned long)arg2, (void*)arg3);
            return (uint64_t)regs;
	case 158: // arch_prctl
            regs->rax = (uint64_t)sys_arch_prctl((int)arg1, (unsigned long)arg2);
            return (uint64_t)regs;
	case 205: // set_thread_area
            if (!is_user_addr((void*)arg1, 1)) {
                 regs->rax = (uint64_t)-1;
            } else {
                 uint32_t low = (uint32_t)arg1;
                 uint32_t high = (uint32_t)(arg1 >> 32);
                 wrmsr(MSR_FS_BASE, low, high);
                 regs->rax = 0; // Return SUCCESS (0) to musl
            }
            return (uint64_t)regs;
	case 218: // sys_set_tid_address
            if (is_user_addr((void*)arg1, sizeof(int))) {
               // Optional: current_process->set_child_tid = (int *)arg1;
            }

            regs->rax = (uint64_t)current_process->pid;
	    return (uint64_t)regs;
	case 20: {
            int fd = (int)arg1;
            const struct iovec* iov = (const struct iovec*)arg2;
            int iovcnt = (int)arg3;

            long total_written = 0;
            if (iov && is_user_addr((void*)iov, sizeof(struct iovec) * iovcnt)) {
                for (int i = 0; i < iovcnt; i++) {
                    if (iov[i].iov_len == 0) continue;
                    
                    long ret = sys_write(fd, iov[i].iov_base, iov[i].iov_len);
                    if (ret < 0) {
                        regs->rax = (total_written > 0) ? (uint64_t)total_written : (uint64_t)-1;
                        return (uint64_t)regs;
                    }
                    total_written += ret;
                }
                regs->rax = (uint64_t)total_written;
            } else {
                regs->rax = (uint64_t)-1;
            }
            return (uint64_t)regs;
	}
        case 57: // fork
            regs->rax = (uint64_t)sys_fork(regs);
            return (uint64_t)regs;
        case 59: { // execve
            long r = sys_execve((const char*)arg1, (char**)arg2, (char**)arg3, regs);
            if (r == ZIPC_BLOCK) return 1;      // parked; syscall restarts on reply
            regs->rax = (uint64_t)r;
            return (uint64_t)regs;
        }
        case ZNU_SYS_spawn: { // spawn (znu)
            long r = sys_spawn((const char*)arg1, (char**)arg2, (char**)arg3, regs);
            if (r == ZIPC_BLOCK) return 1;      // parked; syscall restarts on reply
            regs->rax = (uint64_t)r;
            return (uint64_t)regs;
        }
        case 217: // getdents64
            regs->rax = (uint64_t)sys_getdents((int)arg1, (void*)arg2, (size_t)arg3);
            return (uint64_t)regs;
        case 99: // sysinfo
            regs->rax = (uint64_t)sys_sysinfo((struct sysinfo*)arg1);
            return (uint64_t)regs;
        case 165: // mount
            regs->rax = (uint64_t)sys_mount(arg1, arg2, arg3);
            return (uint64_t)regs;
        case 318: // getrandom
            regs->rax = (uint64_t)sys_getrandom((void*)arg1, (size_t)arg2, (unsigned int)arg3);
            return (uint64_t)regs;
        case 39: // getpid
            if (current_process) {
                regs->rax = current_process->pid;
            } else {
                regs->rax = 0;
            }
            return (uint64_t)regs;

	case 231: // sys_exit_group
	    if (current_process) {
	        extern registers_t* do_exit(int code);
	        regs = do_exit((int)arg1);
	    }
	    return (uint64_t)regs;

	case 22: // pipe
	    regs->rax = vfse_pipe((int*)arg1);
	    return (uint64_t)regs;
	case 32: // dup
	    regs->rax = vfse_dup((int)arg1);
	    return (uint64_t)regs;
	case 33: // dup2
	    regs->rax = vfse_dup2((int)arg1, (int)arg2);
	    return (uint64_t)regs;
	case 72: // fcntl
	    regs->rax = vfse_fcntl((int)arg1, (int)arg2, (long)arg3);
	    return (uint64_t)regs;
	case 80: // chdir 
	    regs->rax = vfse_chdir((const char*)arg1);
	    return (uint64_t)regs;
	case 79: // getcwd
	    regs->rax = (uint64_t)vfse_getcwd((char*)arg1, (size_t)arg2);
	    return (uint64_t)regs;

	case 14: // rt_sigprocmask
	    regs->rax = 0;
	    return (uint64_t)regs;

        case 112: // setsid
	    regs->rax = 0; 
	    return (uint64_t)regs;

	case 13: // rt_sigaction
	    regs->rax = 0;
	    return (uint64_t)regs;

	case 10: // mprotect
	    regs->rax = 0;
	    return (uint64_t)regs;

	case 35: { // nanosleep
	    struct timespec { long tv_sec; long tv_nsec; };
	    if (!current_process) { regs->rax = 0; return (uint64_t)regs; }

	    // Restart after sleep: marker means we already slept.
	    if (current_process->wait_reason == WAIT_SLEEP && current_process->wait_channel == (void*)&current_process->sleep_deadline) {
	        current_process->wait_reason = WAIT_NONE;
	        current_process->wait_channel = NULL;
	        current_process->sleep_deadline = 0;
	        regs->rax = 0;
	        return (uint64_t)regs;
	    }

	    struct timespec req;
	    if (!arg1 || !is_user_addr((void*)arg1, sizeof(req))) {
	        regs->rax = (uint64_t)-EFAULT;
	        return (uint64_t)regs;
	    }
	    stac();
	    memcpy(&req, (void*)arg1, sizeof(req));
	    if (arg2 && is_user_addr((void*)arg2, sizeof(req))) {
	        struct timespec rem = {0, 0};
	        memcpy((void*)arg2, &rem, sizeof(rem));
	    }
	    clac();
	    if (req.tv_sec < 0 || req.tv_nsec < 0 || req.tv_nsec >= 1000000000L) {
	        regs->rax = (uint64_t)-EINVAL;
	        return (uint64_t)regs;
	    }
	    uint64_t ms = (uint64_t)req.tv_sec * 1000ULL + (uint64_t)req.tv_nsec / 1000000ULL;
	    if (ms == 0 && (req.tv_sec != 0 || req.tv_nsec != 0)) ms = 1;
	    if (ms == 0) { regs->rax = 0; return (uint64_t)regs; }

	    extern uint64_t get_timer_ticks(void);
	    current_process->sleep_deadline = get_timer_ticks() + ms;
	    current_process->state = TASK_SLEEPING;
	    current_process->wait_reason = WAIT_SLEEP;
	    current_process->wait_channel = (void*)&current_process->sleep_deadline;
	    regs->rip -= 2;  // restart syscall instruction on wake
	    return 1;  // block
	}

	case 302: // prlimit64
	    regs->rax = 0;
	    return (uint64_t)regs;

	case 97: // setrlimit
	    regs->rax = 0;
	    return (uint64_t)regs;

	case 21: // access
	    regs->rax = 0;
	    return (uint64_t)regs;

        case 60: // exit
            if (current_process) {
                extern registers_t* do_exit(int code);
                regs = do_exit((int)arg1);
            }
            return (uint64_t)regs;

        case 61: // wait
            if (current_process) {
                extern int do_wait(int pid, int* status, bool* should_block);
                bool should_block = false;
                
                int result = do_wait((int)arg1, (int*)arg2, &should_block);
                
                if (should_block) {
                    return 1;
                }
                
                regs->rax = (uint64_t)result;
            }
            return (uint64_t)regs;

        case 169: // reboot
            p_info("sys", "\n\nReboot called from user process\n\n");
            kernel_reboot();
            regs->rax = 0;
            return (uint64_t)regs;
        
        case ZNU_SYS_shutdown: // shutdown (znu; Linux 48 is signalfd4)
            p_info("sys", "\n\nShutdown called from user process\n\n");
            kernel_shutdown();
            regs->rax = 0;
            return (uint64_t)regs;

	case ZNU_SYS_zipc: { // zipc (znu): native IPC (see Documentation/ipc.md)
            long r = zipc_syscall(regs, arg1, arg2, arg3, arg4, arg5);
            if (r == ZIPC_BLOCK)
                return 1;                       // parked; syscall restarts on wake
            regs->rax = (uint64_t)r;
            return (uint64_t)regs;
	}

	// proc_*: userspace loader/process-construction syscalls (elfd)
	case ZNU_SYS_proc_new: {  // proc_new() -> handle
	    extern long sys_proc_new(void);
	    regs->rax = (uint64_t)sys_proc_new();
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_map: {  // proc_map(h, uva, len, prot, src, src_len)
	    extern long sys_proc_map(int, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
	    regs->rax = (uint64_t)sys_proc_map((int)arg1, arg2, arg3, arg4, arg5, regs->r9);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_protect: {  // proc_protect(handle, uva, len, prot)
	    extern long sys_proc_protect(int, uint64_t, uint64_t, uint64_t);
	    regs->rax = (uint64_t)sys_proc_protect((int)arg1, arg2, arg3, arg4);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_set_tls: {  // proc_set_tls(handle, base)
	    extern long sys_proc_set_tls(int, uint64_t);
	    regs->rax = (uint64_t)sys_proc_set_tls((int)arg1, arg2);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_set_meta: {
	    extern long sys_proc_set_meta(int, uint64_t, uint64_t, uint64_t, const char*);
	    regs->rax = (uint64_t)sys_proc_set_meta((int)arg1, arg2, arg3, arg4, (const char*)arg5);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_start: {  // proc_start(handle) -> pid
	    extern long sys_proc_start(int);
	    regs->rax = (uint64_t)sys_proc_start((int)arg1);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_exec_commit: {  // proc_exec_commit(handle) -> replaces current process image
	    extern long sys_proc_exec_commit(int, registers_t*);
	    regs->rax = (uint64_t)sys_proc_exec_commit((int)arg1, regs);
	    return (uint64_t)regs;
	}
	case ZNU_SYS_proc_destroy: {  // proc_destroy(handle)
	    extern long sys_proc_destroy(int);
	    regs->rax = (uint64_t)sys_proc_destroy((int)arg1);
	    return (uint64_t)regs;
	}

	case ZNU_SYS_proc_list: {  // znu ps
		typedef struct { uint64_t pid; uint64_t ppid; int32_t state; uint32_t flags; char name[32]; } znu_procinfo_t;
		znu_procinfo_t *ubuf = (znu_procinfo_t*)arg1;
		size_t maxn = (size_t)arg2;
		process_t *list[MAX_PROCESSES + MAX_KTHREADS + 1];
		size_t total = 0;
		if (idle_process) list[total++] = idle_process;
		total += (size_t)kthread_snapshot(&list[total], MAX_KTHREADS);
		for (int i = 0; i < MAX_PROCESSES; i++) {
			process_t *p = processes[i];
			if (!p || p->state == TASK_ZOMBIE) continue;
			if (total < sizeof(list) / sizeof(list[0])) list[total++] = p;
		}
		if (maxn > total) maxn = total;
		if (maxn && (!ubuf || !is_user_addr(ubuf, maxn * sizeof(znu_procinfo_t)))) {
			regs->rax = (uint64_t)-EFAULT;
			return (uint64_t)regs;
		}
		for (size_t out = 0; out < maxn; out++) {
			process_t *p = list[out];
			znu_procinfo_t info;
			memset(&info, 0, sizeof(info));
			info.pid = p->pid;
			info.ppid = p->parent_pid;
			info.state = (int32_t)p->state;
			info.flags = p->is_kthread ? ZNU_PROC_F_KTHREAD : 0;
			strncpy(info.name, p->name[0] ? p->name : "unknown", sizeof(info.name)-1);
			stac();
			memcpy(&ubuf[out], &info, sizeof(info));
			clac();
		}
		regs->rax = maxn;
		return (uint64_t)regs;
	}

	case ZNU_SYS_sysctl: {
		regs->rax = (uint64_t)sys_sysctl((const int*)arg1, (unsigned)arg2,
		                                 (void*)arg3, (size_t*)arg4,
		                                 (const void*)arg5, (size_t)arg6);
		return (uint64_t)regs;
	}

	case ZNU_SYS_sysctl_byname: {
		regs->rax = (uint64_t)sys_sysctl_byname((const char*)arg1,
		                                         (void*)arg2, (size_t*)arg3,
		                                         (const void*)arg4, (size_t)arg5);
		return (uint64_t)regs;
	}

	case ZNU_SYS_zfilt: // sys_zfilt (znu)
            regs->rax = (uint64_t)sys_zfilt((const void*)arg1, (size_t)arg2, (struct zfilt_result*)arg3);
    	    return (uint64_t)regs;

        default:
	    p_warn("sys", "unsupported syscall: %ld", (long)num);
            regs->rax = (uint64_t)-ENOSYS;
            return (uint64_t)regs;
    }
}
