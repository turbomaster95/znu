#include <vfs.h>
#include <string.h>
#include <stdlib.h>
#include <prelude.h>
#include <devfs.h>
#include <page.h>
#include <kernel/display.h>
#include <errno.h>

vfs_node_t* dev_root = NULL;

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

struct fb_bitfield {
    uint32_t offset;
    uint32_t length;
    uint32_t msb_right;
};

struct fb_var_screeninfo {
    uint32_t xres, yres, xres_virtual, yres_virtual, xoffset, yoffset;
    uint32_t bits_per_pixel, grayscale;
    struct fb_bitfield red, green, blue, transp;
    uint32_t nonstd, activate, height, width, accel_flags;
    uint32_t pixclock, left_margin, right_margin, upper_margin, lower_margin;
    uint32_t hsync_len, vsync_len, sync, vmode, rotate;
    uint32_t colorspace, reserved[4];
};

struct fb_fix_screeninfo {
    char id[16];
    uint32_t smem_start;
    uint32_t smem_len;
    uint32_t type, type_aux, visual;
    uint16_t xpanstep, ypanstep, ywrapstep;
    uint32_t line_length;
    uint32_t mmio_start, mmio_len, accel;
    uint16_t capabilities, reserved[3];
};

static uintptr_t devfs_fb0_phys(uint64_t offset) {
    if (!framebuffer_addr || offset >= framebuffer_size) return 0;
    return vmm_virt_to_phys(vmm_get_kernel_pml4(),
                            (uintptr_t)framebuffer_addr + offset);
}

static int devfs_fb0_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    (void)node;
    if (!buf || offset >= framebuffer_size) return -1;
    size_t available = framebuffer_size - offset;
    if (size > available) size = available;
    memcpy(buf, framebuffer_addr + offset, size);
    return (int)size;
}

static int devfs_fb0_write(vfs_node_t* node, const void* buf, size_t size, size_t offset) {
    (void)node;
    if (!buf || offset >= framebuffer_size) return -1;
    size_t available = framebuffer_size - offset;
    if (size > available) size = available;
    memcpy(framebuffer_addr + offset, buf, size);
    return (int)size;
}

static int devfs_fb0_mmap(vfs_node_t* node, uint64_t offset, size_t len, vfs_mapping_t* out) {
    (void)node;
    uintptr_t phys = devfs_fb0_phys(offset);
    if (!phys || len > framebuffer_size - offset) return -1;
    out->phys = phys;
    out->pte_flags = PTE_WC;
    return 0;
}

static int devfs_fb0_ioctl(vfs_node_t* node, unsigned long request, void* argp) {
    (void)node;
    if (!argp || !framebuffer_addr) return -1;
    if (request == FBIOGET_VSCREENINFO) {
        struct fb_var_screeninfo v = {0};
        v.xres = framebuffer_width;
        v.yres = framebuffer_height;
        v.xres_virtual = framebuffer_width;
        v.yres_virtual = framebuffer_height;
        v.bits_per_pixel = framebuffer_bpp;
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
    if (request == FBIOPUT_VSCREENINFO) return -EINVAL;
    if (request == FBIOGET_FSCREENINFO) {
        struct fb_fix_screeninfo f = {0};
        strcpy(f.id, "znu-fb");
        f.smem_start = devfs_fb0_phys(0);
        f.smem_len = framebuffer_size;
        f.type = 5;
        f.visual = 2;
        f.line_length = framebuffer_pitch;
        memcpy(argp, &f, sizeof(f));
        return 0;
    }
    if (request == FBIOBLANK) {
        terminal_set_enabled(*(int*)argp == 0);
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
    if (fb0) { fb0->ops = &devfs_fb0_ops; vfs_add_child(dev_root, fb0); }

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
