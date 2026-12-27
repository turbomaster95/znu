#include <vfs.h>
#include <string.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <prelude.h>
#include <devfs.h>
#include <page.h>
#include <kernel/display.h>
#include <fb.h>
#include <errno.h>

vfs_node_t* dev_root = NULL;

static atomic_uint fb_open_count = 0;
static atomic_bool screen_manual_lock = false;

bool screen_is_locked(void) {
    return atomic_load(&screen_manual_lock) || atomic_load(&fb_open_count) > 0;
}

void lock_screen(void) {
    atomic_store(&screen_manual_lock, true);
}

void unlock_screen(void) {
    atomic_store(&screen_manual_lock, false);
}

static int devfs_null_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    (void)node; (void)buf; (void)size; (void)offset;
    return 0;
}

static int devfs_null_write(vfs_node_t* node, const void* buf, size_t size, size_t offset) {
    (void)node; (void)buf; (void)offset;
    return (int)size;
}

static vfs_ops_t devfs_null_ops = {
    .read = devfs_null_read,
    .write = devfs_null_write,
    .find_node = NULL
};


static int devfs_zero_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    (void)node; (void)offset;
    memset(buf, 0, size);
    return (int)size;
}

static int devfs_zero_write(vfs_node_t* node, const void* buf, size_t size, size_t offset) {
    (void)node; (void)buf; (void)offset;
    return (int)size;
}

static vfs_ops_t devfs_zero_ops = {
    .read = devfs_zero_read,
    .write = devfs_zero_write,
    .find_node = NULL
};

#define FBIOGET_VSCREENINFO 0x4600
#define FBIOPUT_VSCREENINFO 0x4601
#define FBIOGET_FSCREENINFO 0x4602
#define FBIOBLANK           0x4611
#define FBIOLOCK_SCREEN     0x4612
#define FBIOUNLOCK_SCREEN   0x4613

static uintptr_t devfs_fb0_phys(uint64_t offset) {
    if (!framebuffer_addr || offset >= framebuffer_size) return 0;
    return vmm_virt_to_phys(vmm_get_kernel_pml4(),
                            (uintptr_t)framebuffer_addr + offset);
}

static uint8_t dummy_fb[800 * 600 * 4];  /* 800x600 @ 32bpp */

static int devfs_fb0_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    (void)node;
    if (!buf) return -1;
    uint8_t *fb = framebuffer_addr ? framebuffer_addr : dummy_fb;
    size_t fbsize = framebuffer_size ? framebuffer_size : sizeof(dummy_fb);
    if (offset >= fbsize) return -1;
    size_t available = fbsize - offset;
    if (size > available) size = available;
    memcpy(buf, fb + offset, size);
    return (int)size;
}

static int devfs_fb0_write(vfs_node_t* node, const void* buf, size_t size, size_t offset) {
    (void)node;
    if (!buf) return -1;
    uint8_t *fb = framebuffer_addr ? framebuffer_addr : dummy_fb;
    size_t fbsize = framebuffer_size ? framebuffer_size : sizeof(dummy_fb);
    if (offset >= fbsize) return -1;
    size_t available = fbsize - offset;
    if (size > available) size = available;
    memcpy(fb + offset, buf, size);
    return (int)size;
}

static int devfs_fb0_mmap(vfs_node_t* node, uint64_t offset, size_t len, vfs_mapping_t* out) {
    (void)node;
    uintptr_t fb_virt = framebuffer_addr ? (uintptr_t)framebuffer_addr : (uintptr_t)dummy_fb;
    size_t fbsize = framebuffer_size ? framebuffer_size : sizeof(dummy_fb);
    size_t map_size = (fbsize + 4095) & ~(size_t)4095; // mmap rounds length up to pages
    if (offset >= map_size) return -1;
    if (len > map_size - offset) return -1;
    uintptr_t phys = vmm_virt_to_phys(vmm_get_kernel_pml4(), fb_virt + offset);
    if (!phys) return -1;
    out->phys = phys;
    out->pte_flags = PTE_WC;
    lock_screen();
    atomic_fetch_add(&fb_open_count, 1);
    return 0;
}

static int devfs_fb0_ioctl(vfs_node_t* node, unsigned long request, void* argp) {
    (void)node;
    if (!argp) return -1;
    if (request == FBIOGET_VSCREENINFO) {
        struct fb_var_screeninfo v = {0};
        v.xres = 800;
        v.yres = 600;
        v.xres_virtual = 800;
        v.yres_virtual = 600;
        v.bits_per_pixel = 32;
        v.red = (struct fb_bitfield){16, 8, 0};
        v.green = (struct fb_bitfield){8, 8, 0};
        v.blue = (struct fb_bitfield){0, 8, 0};
        v.transp = (struct fb_bitfield){24, 8, 0};
        v.activate = 1;
        v.height = 270;
        v.width = 270;
        memcpy(argp, &v, sizeof(v));
        return 0;
    }
    if (request == FBIOPUT_VSCREENINFO) {
        struct fb_var_screeninfo v;
        memcpy(&v, argp, sizeof(v));
        if (v.xres != 800 || v.yres != 600) return -EINVAL;
        if (v.xres_virtual < 800) v.xres_virtual = 800;
        if (v.yres_virtual < 600) v.yres_virtual = 600;
        v.bits_per_pixel = 32;
        v.red = (struct fb_bitfield){16, 8, 0};
        v.green = (struct fb_bitfield){8, 8, 0};
        v.blue = (struct fb_bitfield){0, 8, 0};
        v.transp = (struct fb_bitfield){24, 8, 0};
        memcpy(argp, &v, sizeof(v));
        return 0;
    }
    if (request == FBIOGET_FSCREENINFO) {
        struct fb_fix_screeninfo f = {0};
        strcpy(f.id, "znu-fb");
        f.smem_start = devfs_fb0_phys(0);
        f.smem_len = 800 * 600 * 4;
        f.type = 0;
        f.visual = 2;
        f.line_length = 800 * 4;
        memcpy(argp, &f, sizeof(f));
        return 0;
    }
    if (request == FBIOBLANK) {
        terminal_set_enabled(*(int*)argp == 0);
        return 0;
    }
    if (request == FBIOLOCK_SCREEN) {
        lock_screen();
        atomic_fetch_add(&fb_open_count, 1);
        return 0;
    }
    if (request == FBIOUNLOCK_SCREEN) {
        unlock_screen();
        unsigned int count = atomic_load(&fb_open_count);
        if (count > 0) atomic_fetch_sub(&fb_open_count, 1);
        return 0;
    }
    if (request == 0x4604 || request == 0x4605 || request == 0x4606) {
        // FBIOGETCMAP / FBIOPUTCMAP / FBIOPAN_DISPLAY: accept as no-ops
        return 0;
    }
    return -ENOTTY;
}

static vfs_ops_t devfs_fb0_ops = {
    .read = devfs_fb0_read,
    .write = devfs_fb0_write,
    .readdir = NULL,
    .create = NULL,
    .find_node = NULL,
    .ioctl = devfs_fb0_ioctl,
    .mmap = devfs_fb0_mmap
};

vfs_node_t* devfs_get_root(void) {
    return dev_root;
}

void devfs_init(void) {
    dev_root = vfs_create_node("dev", VFS_DIRECTORY);
    if (!dev_root) return;
    vfs_add_child(root_node, dev_root);

    vfs_node_t* fb0 = vfs_create_node("fb0", VFS_FILE);
    if (fb0) { fb0->ops = &devfs_fb0_ops; fb0->mode = 0666; vfs_add_child(dev_root, fb0); }

    /* If Limine didn't provide a usable framebuffer, allocate a dummy one */
    if (!framebuffer_addr || !framebuffer_width || !framebuffer_height) {
        framebuffer_addr = dummy_fb;
        framebuffer_size = sizeof(dummy_fb);
        framebuffer_width = 800;
        framebuffer_height = 600;
        framebuffer_pitch = 800 * 4;
        framebuffer_bpp = 32;
    }

    vfs_node_t* null_node = vfs_create_node("null", VFS_FILE);
    if (null_node) { null_node->ops = &devfs_null_ops; vfs_add_child(dev_root, null_node); }

    vfs_node_t* zero_node = vfs_create_node("zero", VFS_FILE);
    if (zero_node) { zero_node->ops = &devfs_zero_ops; vfs_add_child(dev_root, zero_node); }

    /* DRM device for Xorg modesetting probe */
    vfs_node_t* dri_dir = vfs_create_node("dri", VFS_DIRECTORY);
    if (dri_dir) {
        vfs_add_child(dev_root, dri_dir);
        vfs_node_t* card0 = vfs_create_node("card0", VFS_DEVICE);
        if (card0) { card0->ops = &devfs_null_ops; vfs_add_child(dri_dir, card0); }
    }
}
