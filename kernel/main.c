#include <rtc.h>
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>
#include <stdbool.h>
#include <limine.h>
#include <stdlib.h>
#include <kernel/display.h>
#include <kernel/tty.h>
#include <kernel/module.h>
#include <kernel/initcall.h>
#include <symbols.h>
#include <page.h>
#include <uacpi/uacpi.h>
#include <timekeeper.h>
#include <elf.h>
#include <syscall.h>
#include <proc.h>
#include <vfs.h>
#include <vfse.h>
#include <fat32.h>
#include <disk.h>
#include <mp.h>
#include <misc.h>
#include <sync.h>
#include <net.h>
#include <e1000.h>
#include <generated/nifties.h>
#include <devkit/devkit.h>
#include <netdemo.h>

extern void hcf(void);
extern struct limine_module_response *mod_res;
#ifdef CONFIG_KTEST
extern void test_smp_workers(int total_cores);
#endif
extern void net_test_suite(void);

void kmain(void) {
    p_info("znu", "Reached Kmain!");

    rtc_init();
    timekeeper_init();

    arch_main_init();

    #ifdef CONFIG_KTEST
     p_info("ktest", "Testing sleep(2000)...");
     uint64_t s_start = nifties;
     sleep(2000);
     uint64_t s_end = nifties;
     p_debug("ktest", "sleep(2000) finished. PIT ticks elapsed: %d", s_end - s_start);
     if (s_end - s_start != 2000) {
         debugwarn("sleep(2000) is not accurate!");
         uint64_t elapsed = s_end - s_start;
         uint64_t error = (elapsed > 2000) ? (elapsed - 2000) : (2000 - elapsed);
         p_warn("ktest", "Thats like.. %d of error!", (uint32_t)error);
     } else {
         p_info("ktest", "sleep(2000) is accurate!");
     }
    #endif

    p_info("kernel", "Basic System Initialization done!");

    arch_basic_init();

    devkit_init();

    do_initcalls();

    extern int usb_dump(void);
    usb_dump();

    //  extern void terminal_teardown(void);
    //  terminal_teardown();

    devkit_dump_registry();

    #ifdef CONFIG_E1000
       extern pci_device_t *e1000_pci_dev;
       e1000_init();
       if (!e1000_pci_dev) {
           debugerr("[kernel] E1000 NIC not found or initialization failed!");
       } else {
           net_init();
       }
    #endif

    // sleep(1000);
    // net_test_suite();

    #ifdef CONFIG_SMP
    mp_init();

    sleep(10);
    #ifdef CONFIG_KTEST
    test_smp_workers(2);
    #endif

    #endif

    disk_init();

    init_vfs();
    p_info("vfs", "Initialized VFS");

    vfse_init();
    p_info("vfse", "Initialized VFSe");

    tty_init();
    p_info("tty", "Initialized tty");

    //netdemo_start();

    syscall_init();
    gs_init(stack_top);

    if (mod_res == NULL || mod_res->module_count == 0) {
       panic("Initramfs (CPIO) module not found! Check limine.conf");
    }

    void* initrd_addr = mod_res->modules[0]->address;
    size_t initrd_size = mod_res->modules[0]->size;
    
    uint32_t magic = *(uint32_t*)initrd_addr;
    p_debug("kernel", "Initramfs magic: 0x%x", magic);

    /* Check for Zstandard compressed initramfs (magic 0xfd2fb528) */
    if (magic == 0xFD2FB528) {
        p_info("kernel", "Detected Zstandard compressed initramfs");
        /* The initramfs typically decompresses to 200-300 MiB.
         * Allocate a 512 MiB buffer — large enough for any initramfs we'll ship. */
        size_t const decomp_size_max = 512 * 1024 * 1024;
        void* decomp_buffer = kmalloc(decomp_size_max);
        if (!decomp_buffer) {
            panic("Failed to allocate buffer for initramfs decompression!");
        }
        int actual_size = zstd_unframe(initrd_addr, decomp_buffer, initrd_size,
                                       decomp_size_max);
        if (actual_size < 0) {
            debugerr("Zstd decompression failed with code %d", actual_size);
            panic("Initramfs decompression failed!");
        }
        p_info("kernel", "Decompressed initramfs: %d bytes", actual_size);
        initrd_addr = decomp_buffer;
    } else {
        panic("Unsupported initramfs compression format!");
    }

    enable_smap();
    p_info("smap", "Reenabled SMAP");

    debugln("\033[1;34m  ______             \033[0m");
    debugln("\033[1;34m |___  /             \033[0m");
    debugln("\033[1;34m    / / _ __  _   _  \033[0m");
    debugln("\033[1;34m   / / | '_ \\| | | | \033[0m");
    debugln("\033[1;34m  / /__| | | | |_| | \033[0m");
    debugln("\033[1;34m /_____|_| |_|\\__,_| \033[0m");
    debugln("\033[1;36m  Kernel v0.1.0-alpha \033[0m\n");

    p_info("kernel", "Parsing initramfs at %p...", initrd_addr);
    cpio_parse(initrd_addr);

    /* Make /tmp writable so Xorg can create lock files and sockets */
    vfs_node_t* tmp_node = vfs_path_to_node("/tmp");
    if (tmp_node) tmp_node->mode = 0777;

    /* Create /tmp/.X11-unix with sticky bit for Xorg socket directory */
    if (tmp_node) {
        vfs_node_t* x11unix_node = vfs_path_to_node("/tmp/.X11-unix");
        if (!x11unix_node) vfs_mkdir_node(tmp_node, ".X11-unix", 01777);
    }

    /* Create /var/log directory */
    vfs_node_t* var_node = vfs_path_to_node("/var");
    if (var_node) {
        vfs_node_t* log_node = vfs_path_to_node("/var/log");
        if (!log_node) vfs_mkdir_node(var_node, "log", 0755);
    }

    vfs_node_t* init_node = vfs_path_to_node("/bin/init");
    if (!init_node) {
       panic("Initramfs parsed, but /bin/init not found in VFS!");
    }
    
    p_info("kernel", "Loading init process from VFS (Size: %d bytes)", init_node->size);
    
    const char* init_argv[] = {"/bin/init", NULL};
    const char* init_envp[] = {"PATH=/bin", "TERM=linux", "HOME=/", NULL};
    // /bin/init must be a jell-o (.jo) image (kernel no longer loads ELF).
    process_t* init_proc = create_process_from_image((uint8_t*)init_node->data, init_node->size, (char**)init_argv, (char**)init_envp);
    if (!init_proc) {
        panic("/bin/init could not be loaded (must be a .jo image; ELF needs /bin/elfd)");
    }
    __asm__ volatile("cli" ::: "memory");
    add_process(init_proc);
    init_proc->state = TASK_RUNNING;
    current_process = init_proc;
    init_process = init_proc;

    vfs_node_t* init_module = vfs_path_to_node("/init.ko");

    if (!init_module) {
        p_warn("kernel", "init.ko initialization module not found!");
    } else {
        load_kernel_module("ModInit", (uint8_t*)init_module->data, init_module->size, NULL);
    }

    if (init_proc) {
       vmm_switch(init_proc->pml4);
       
       extern cpu_context_t main_cpu_context;
       extern struct tss tss_per_cpu[MAX_CPUS];
       tss_per_cpu[0].rsp0 = init_proc->kstack_top;
       main_cpu_context.kernel_stack = init_proc->kstack_top;

       p_info("kernel", "Jumping to Ring 3...");
       jump_to_usermode(init_proc->entry, init_proc->stack_top);
       panic("Init binary exited!!!");
    }    

    panic("Init binary exited!!!");

    hcf(); // Halt
}
