#include <vfs.h>
#include <string.h>
#include <stdlib.h>
#include <prelude.h>
#include <devfs.h>

vfs_node_t* dev_root = NULL;

// null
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

// fb0
#define FB_IOCTL_GET_INFO  0x4600

typedef struct framebuffer_info {
    uint64_t width;
    uint64_t height;
    uint64_t pitch;
    uint16_t bits_per_pixel;
    uint64_t size;
} framebuffer_info_t;

static int devfs_fb0_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    (void)node;
    if (!buf || !framebuffer_addr || offset >= framebuffer_size) return -1;
    size_t available = framebuffer_size - offset;
    if (size > available) size = available;
    memcpy(buf, framebuffer_addr + offset, size);
    return (int)size;
}

static int devfs_fb0_write(vfs_node_t* node, const void* buf, size_t size, size_t offset) {
    (void)node;
    if (!buf || !framebuffer_addr || offset >= framebuffer_size) return -1;
    size_t available = framebuffer_size - offset;
    if (size > available) size = available;
    memcpy(framebuffer_addr + offset, buf, size);
    return (int)size;
}

static int devfs_fb0_ioctl(vfs_node_t* node, unsigned long request, void* argp) {
    (void)node;
    if (!argp) return -1;
    if (request == FB_IOCTL_GET_INFO) {
        framebuffer_info_t info = {
            .width = framebuffer_width,
            .height = framebuffer_height,
            .pitch = framebuffer_pitch,
            .bits_per_pixel = framebuffer_bpp,
            .size = framebuffer_size
        };
        memcpy(argp, &info, sizeof(info));
        return 0;
    }
    return -1;
}

static vfs_ops_t devfs_fb0_ops = {
    .read = devfs_fb0_read,
    .write = devfs_fb0_write,
    .readdir = NULL,
    .create = NULL,
    .find_node = NULL,
    .ioctl = devfs_fb0_ioctl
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
}
