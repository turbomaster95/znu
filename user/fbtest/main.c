#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <fb.h>

int main(int argc, char **argv) {
    (void)argc; (void)argv;

    int fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) {
        printf("fbtest: cannot open /dev/fb0\n");
        return 1;
    }

    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;

    if (ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) < 0) {
        printf("fbtest: FBIOGET_VSCREENINFO failed\n");
        close(fd);
        return 1;
    }

    if (ioctl(fd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        printf("fbtest: FBIOGET_FSCREENINFO failed\n");
        close(fd);
        return 1;
    }

    printf("fbtest: %s\n", finfo.id);
    printf("fbtest: %ux%u, %u bpp, virtual %ux%u\n",
           vinfo.xres, vinfo.yres, vinfo.bits_per_pixel,
           vinfo.xres_virtual, vinfo.yres_virtual);
    printf("fbtest: line_length=%u, smem_len=%u, type=%u, visual=%u\n",
           finfo.line_length, finfo.smem_len, finfo.type, finfo.visual);

    size_t fbsize = finfo.smem_len;
    if (fbsize == 0) {
        fbsize = vinfo.xres_virtual * vinfo.yres_virtual * (vinfo.bits_per_pixel / 8);
    }

    void *fb = mmap(NULL, fbsize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fb == MAP_FAILED) {
        printf("fbtest: mmap failed\n");
        close(fd);
        return 1;
    }

    printf("fbtest: framebuffer mapped at %p, size %zu\n", fb, fbsize);

    /* Draw a simple pattern: colored rectangles */
    uint32_t xres = vinfo.xres;
    uint32_t yres = vinfo.yres;
    uint32_t bpp = vinfo.bits_per_pixel;
    uint32_t bytes_per_px = bpp / 8;
    uint32_t line_len = finfo.line_length;

    /* Clear screen to black */
    memset(fb, 0, fbsize);

    /* Draw red rectangle (top-left) */
    for (uint32_t y = 0; y < yres / 4; y++) {
        for (uint32_t x = 0; x < xres / 4; x++) {
            uint8_t *px = (uint8_t *)fb + y * line_len + x * bytes_per_px;
            px[0] = 0xFF;  /* Blue */
            px[1] = 0x00;  /* Green */
            px[2] = 0x00;  /* Red */
            if (bytes_per_px > 3) px[3] = 0xFF;
        }
    }

    /* Draw green rectangle (top-right) */
    for (uint32_t y = 0; y < yres / 4; y++) {
        for (uint32_t x = xres / 4; x < xres / 2; x++) {
            uint8_t *px = (uint8_t *)fb + y * line_len + x * bytes_per_px;
            px[0] = 0x00;
            px[1] = 0xFF;
            px[2] = 0x00;
            if (bytes_per_px > 3) px[3] = 0xFF;
        }
    }

    /* Draw blue rectangle (bottom-left) */
    for (uint32_t y = yres / 4; y < yres / 2; y++) {
        for (uint32_t x = 0; x < xres / 4; x++) {
            uint8_t *px = (uint8_t *)fb + y * line_len + x * bytes_per_px;
            px[0] = 0x00;
            px[1] = 0x00;
            px[2] = 0xFF;
            if (bytes_per_px > 3) px[3] = 0xFF;
        }
    }

    /* Draw white rectangle (bottom-right) */
    for (uint32_t y = yres / 4; y < yres / 2; y++) {
        for (uint32_t x = xres / 4; x < xres / 2; x++) {
            uint8_t *px = (uint8_t *)fb + y * line_len + x * bytes_per_px;
            px[0] = 0xFF;
            px[1] = 0xFF;
            px[2] = 0xFF;
            if (bytes_per_px > 3) px[3] = 0xFF;
        }
    }

    printf("fbtest: drew color pattern on framebuffer\n");

    munmap(fb, fbsize);
    close(fd);
    return 0;
}
