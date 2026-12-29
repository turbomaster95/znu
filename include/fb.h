#ifndef _FB_H
#define _FB_H

#include <stdint.h>
#include <stddef.h>

#define FBIOGET_VSCREENINFO 0x4600
#define FBIOPUT_VSCREENINFO 0x4601
#define FBIOGET_FSCREENINFO 0x4602
#define FBIOGETCMAP         0x4604
#define FBIOPUTCMAP         0x4605
#define FBIOPAN_DISPLAY     0x4606
#define FBIOGET_CON2FBMAP   0x460F
#define FBIOPUT_CON2FBMAP   0x4610
#define FBIOBLANK           0x4611
#define FBIOGET_VBLANK      0x4612

#define FBIOGET_SCREENSIZE  0x4620
#define FBIOGET_BLANKMODE   0x4621
#define FBIOGET_VIDEOMODES  0x4622
#define FBIOLOCK_SCREEN     0x4623
#define FBIOUNLOCK_SCREEN   0x4624

#define FB_TYPE_PACKED_PIXELS 0
#define FB_VISUAL_TRUECOLOR   2

#define FB_ACTIVATE_NOW   0
#define FB_ACTIVATE_NXTOPEN 1
#define FB_ACTIVATE_TEST  2
#define FB_ACTIVATE_MASK  15

#define FB_VMODE_NONINTERLACED 0
#define FB_VMODE_INTERLACED    1
#define FB_VMODE_DOUBLE        2

#define FB_BLANK_UNBLANK       0
#define FB_BLANK_NORMAL        1
#define FB_BLANK_VSYNC_SUSPEND 2
#define FB_BLANK_HSYNC_SUSPEND 3
#define FB_BLANK_POWERDOWN     4

struct fb_bitfield {
    uint32_t offset;
    uint32_t length;
    uint32_t msb_right;
};

struct fb_var_screeninfo {
    uint32_t xres;
    uint32_t yres;
    uint32_t xres_virtual;
    uint32_t yres_virtual;
    uint32_t xoffset;
    uint32_t yoffset;
    uint32_t bits_per_pixel;
    uint32_t grayscale;
    struct fb_bitfield red;
    struct fb_bitfield green;
    struct fb_bitfield blue;
    struct fb_bitfield transp;
    uint32_t nonstd;
    uint32_t activate;
    uint32_t height;
    uint32_t width;
    uint32_t accel_flags;
    uint32_t pixclock;
    uint32_t left_margin;
    uint32_t right_margin;
    uint32_t upper_margin;
    uint32_t lower_margin;
    uint32_t hsync_len;
    uint32_t vsync_len;
    uint32_t sync;
    uint32_t vmode;
    uint32_t rotate;
    uint32_t colorspace;
    uint32_t reserved[4];
};

struct fb_fix_screeninfo {
    char id[16];
    unsigned long smem_start;
    uint32_t smem_len;
    uint32_t type;
    uint32_t type_aux;
    uint32_t visual;
    uint16_t xpanstep;
    uint16_t ypanstep;
    uint16_t ywrapstep;
    uint32_t line_length;
    unsigned long mmio_start;
    uint32_t mmio_len;
    uint32_t accel;
    uint16_t capabilities;
    uint16_t reserved[2];
};

struct fb_videomode {
    uint32_t xres;
    uint32_t yres;
    uint32_t bits_per_pixel;
    uint32_t refresh;
};

#ifdef __KERNEL__
#include <vfs.h>

struct fb_info;

struct fb_ops {
    int (*fb_open)(struct fb_info* info);
    int (*fb_release)(struct fb_info* info);
    int (*fb_check_var)(struct fb_var_screeninfo* var, struct fb_info* info);
    int (*fb_set_par)(struct fb_info* info);
    int (*fb_pan_display)(struct fb_var_screeninfo* var, struct fb_info* info);
    int (*fb_blank)(int blank, struct fb_info* info);
    int (*fb_mmap)(struct fb_info* info, uint64_t offset, size_t len, vfs_mapping_t* out);
};

struct fb_info {
    char id[16];
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    const struct fb_ops* fbops;
    uint8_t* screen_base;
    size_t screen_size;
    void* par;
    int blanked;
    int open_count;
};

int register_framebuffer(struct fb_info* info);
void fbdev_init(void);
struct fb_info* fbdev_info(void);

#endif

#endif
