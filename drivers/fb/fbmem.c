#include <fb.h>
#include <string.h>
#include <prelude.h>
#include <errno.h>
#include <page.h>
#include <kernel/display.h>

extern vfs_node_t* dev_root;

bool screen_is_locked(void);
void lock_screen(void);
void unlock_screen(void);
void fb_screen_open(void);
void fb_screen_close(void);

static struct fb_info znu_fb_info;
static uint8_t dummy_fb[800 * 600 * 4];

extern uintptr_t vmm_virt_to_phys(uint64_t* pml4, uintptr_t virt);
extern uint64_t* vmm_get_kernel_pml4(void);

static int fbmem_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    struct fb_info* info = (struct fb_info*)node->data;
    if (!info || !buf) return -EINVAL;
    if (offset >= info->screen_size) return 0;
    size_t avail = info->screen_size - offset;
    if (size > avail) size = avail;
    memcpy(buf, info->screen_base + offset, size);
    return (int)size;
}

static int fbmem_write(vfs_node_t* node, const void* buf, size_t size, size_t offset) {
    struct fb_info* info = (struct fb_info*)node->data;
    if (!info || !buf) return -EINVAL;
    if (offset >= info->screen_size) return 0;
    size_t avail = info->screen_size - offset;
    if (size > avail) size = avail;
    memcpy(info->screen_base + offset, buf, size);
    return (int)size;
}

static int fbmem_mmap(vfs_node_t* node, uint64_t offset, size_t len, vfs_mapping_t* out) {
    struct fb_info* info = (struct fb_info*)node->data;
    if (!info) return -ENODEV;

    if (info->fbops && info->fbops->fb_mmap)
        return info->fbops->fb_mmap(info, offset, len, out);

    size_t map_size = (info->screen_size + 4095) & ~(size_t)4095;
    if (offset >= map_size) return -EINVAL;
    if (len > map_size - offset) return -EINVAL;

    uintptr_t phys;
    if (info->fix.smem_start)
        phys = info->fix.smem_start + offset;
    else {
        phys = vmm_virt_to_phys(vmm_get_kernel_pml4(),
                                (uintptr_t)info->screen_base + offset);
    }
    if (!phys) return -EIO;
    out->phys = phys;
    out->pte_flags = PTE_WC;

    lock_screen();
    fb_screen_open();
    if (info->open_count == 0 && info->screen_base && info->screen_size)
        memset(info->screen_base, 0, info->screen_size);
    info->open_count++;
    return 0;
}

static void fb_var_from_hw(struct fb_info* info) {
    struct fb_var_screeninfo* v = &info->var;
    memset(v, 0, sizeof(*v));
    v->xres = framebuffer_width;
    v->yres = framebuffer_height;
    v->xres_virtual = framebuffer_width;
    v->yres_virtual = framebuffer_height;
    v->bits_per_pixel = framebuffer_bpp;
    v->red = (struct fb_bitfield){ 16, 8, 0 };
    v->green = (struct fb_bitfield){ 8, 8, 0 };
    v->blue = (struct fb_bitfield){ 0, 8, 0 };
    v->transp = (struct fb_bitfield){ 24, 8, 0 };
    v->activate = FB_ACTIVATE_NOW;
    v->vmode = FB_VMODE_NONINTERLACED;
    v->height = 270;
    v->width = 270;
}

static void fb_fix_from_hw(struct fb_info* info) {
    struct fb_fix_screeninfo* f = &info->fix;
    memset(f, 0, sizeof(*f));
    strncpy(f->id, info->id, sizeof(f->id) - 1);
    f->smem_start = vmm_virt_to_phys(vmm_get_kernel_pml4(), (uintptr_t)info->screen_base);
    f->smem_len = info->screen_size;
    f->type = FB_TYPE_PACKED_PIXELS;
    f->visual = FB_VISUAL_TRUECOLOR;
    f->line_length = framebuffer_pitch;
}

static int fbmem_ioctl(vfs_node_t* node, unsigned long request, void* argp) {
    struct fb_info* info = (struct fb_info*)node->data;
    if (!info) return -ENODEV;
    if (!argp) return -EINVAL;

    switch (request) {
        case FBIOGET_VSCREENINFO:
            fb_var_from_hw(info);
            memcpy(argp, &info->var, sizeof(info->var));
            return 0;

        case FBIOPUT_VSCREENINFO: {
            struct fb_var_screeninfo v;
            memcpy(&v, argp, sizeof(v));
            if (info->fbops && info->fbops->fb_check_var) {
                int ret = info->fbops->fb_check_var(&v, info);
                if (ret < 0) return ret;
            } else {
                if (v.xres != framebuffer_width || v.yres != framebuffer_height)
                    return -EINVAL;
            }
            v.xres = framebuffer_width;
            v.yres = framebuffer_height;
            v.xres_virtual = framebuffer_width;
            v.yres_virtual = framebuffer_height;
            v.bits_per_pixel = framebuffer_bpp;
            v.red = (struct fb_bitfield){ 16, 8, 0 };
            v.green = (struct fb_bitfield){ 8, 8, 0 };
            v.blue = (struct fb_bitfield){ 0, 8, 0 };
            v.transp = (struct fb_bitfield){ 24, 8, 0 };
            if ((v.activate & FB_ACTIVATE_MASK) == FB_ACTIVATE_TEST) {
                memcpy(argp, &v, sizeof(v));
                return 0;
            }
            if (info->fbops && info->fbops->fb_set_par) {
                info->var = v;
                int ret = info->fbops->fb_set_par(info);
                if (ret < 0) return ret;
            }
            info->var = v;
            memcpy(argp, &info->var, sizeof(info->var));
            return 0;
        }

        case FBIOGET_FSCREENINFO:
            fb_fix_from_hw(info);
            memcpy(argp, &info->fix, sizeof(info->fix));
            return 0;

        case FBIOGET_SCREENSIZE: {
            uint32_t dims[2] = { framebuffer_width, framebuffer_height };
            memcpy(argp, dims, sizeof(dims));
            return 0;
        }

        case FBIOPAN_DISPLAY:
            if (info->fbops && info->fbops->fb_pan_display) {
                struct fb_var_screeninfo v;
                memcpy(&v, argp, sizeof(v));
                return info->fbops->fb_pan_display(&v, info);
            }
            return 0;

        case FBIOBLANK: {
            int blank = *(int*)argp;
            info->blanked = blank;
            if (info->fbops && info->fbops->fb_blank)
                return info->fbops->fb_blank(blank, info);
            terminal_set_enabled(blank == FB_BLANK_UNBLANK);
            return 0;
        }

        case FBIOGET_BLANKMODE:
            *(int*)argp = info->blanked;
            return 0;

        case FBIOGET_VBLANK:
            memset(argp, 0, sizeof(uint32_t) * 4);
            return 0;

        case FBIOGET_VIDEOMODES: {
            struct fb_videomode mode = {
                .xres = framebuffer_width,
                .yres = framebuffer_height,
                .bits_per_pixel = framebuffer_bpp,
                .refresh = 60,
            };
            memcpy(argp, &mode, sizeof(mode));
            return 0;
        }

        case FBIOLOCK_SCREEN:
            lock_screen();
            fb_screen_open();
            info->open_count++;
            return 0;

        case FBIOUNLOCK_SCREEN:
            unlock_screen();
            fb_screen_close();
            if (info->open_count > 0) info->open_count--;
            return 0;

        case FBIOGETCMAP:
        case FBIOPUTCMAP:
        case FBIOGET_CON2FBMAP:
        case FBIOPUT_CON2FBMAP:
            return 0;

        default:
            return -ENOTTY;
    }
}

static vfs_ops_t fbmem_vfs_ops = {
    .read = fbmem_read,
    .write = fbmem_write,
    .ioctl = fbmem_ioctl,
    .mmap = fbmem_mmap,
};

static struct fb_info* registered[8];
static int num_registered = 0;

int register_framebuffer(struct fb_info* info) {
    if (num_registered >= 8) return -ENOSPC;
    int idx = num_registered;
    registered[num_registered++] = info;

    char name[8];
    name[0] = 'f'; name[1] = 'b';
    name[2] = '0' + idx;
    name[3] = '\0';

    vfs_node_t* node = vfs_create_node(name, VFS_FILE);
    if (!node) return -ENOMEM;
    node->ops = &fbmem_vfs_ops;
    node->mode = 0666;
    node->data = (uintptr_t)info;
    vfs_add_child(dev_root, node);
    return idx;
}

struct fb_info* fbdev_info(void) {
    return num_registered ? registered[0] : NULL;
}

void fbdev_init(void) {
    if (!framebuffer_addr || !framebuffer_width || !framebuffer_height) {
        framebuffer_addr = dummy_fb;
        framebuffer_size = sizeof(dummy_fb);
        framebuffer_width = 800;
        framebuffer_height = 600;
        framebuffer_pitch = 800 * 4;
        framebuffer_bpp = 32;
    }

    memset(&znu_fb_info, 0, sizeof(znu_fb_info));
    strcpy(znu_fb_info.id, "znu-fb");
    znu_fb_info.screen_base = framebuffer_addr;
    znu_fb_info.screen_size = framebuffer_size;
    fb_var_from_hw(&znu_fb_info);
    fb_fix_from_hw(&znu_fb_info);

    register_framebuffer(&znu_fb_info);
}
