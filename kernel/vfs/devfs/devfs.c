#include <vfs.h>
#include <string.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <prelude.h>
#include <devfs.h>
#include <page.h>
#include <kernel/display.h>
#include <fb.h>
#include <kernel/pty.h>
extern void fbdev_init(void);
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

void fb_screen_open(void) {
    atomic_fetch_add(&fb_open_count, 1);
}

void fb_screen_close(void) {
    if (atomic_load(&fb_open_count) > 0)
        atomic_fetch_sub(&fb_open_count, 1);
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


vfs_node_t* devfs_get_root(void) {
    return dev_root;
}

void devfs_init(void) {
    dev_root = vfs_create_node("dev", VFS_DIRECTORY);
    if (!dev_root) return;
    vfs_add_child(root_node, dev_root);

    fbdev_init();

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

    pty_init();
}
