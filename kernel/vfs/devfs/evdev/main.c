#include <input.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <vfs.h>
#include <page.h>
#include <ipc.h>
#include <proc.h>
#include <fcntl.h>

extern vfs_node_t* dev_root;
vfs_node_t* ev_root = NULL;
static vfs_node_t* mouse_node = NULL;
static vfs_node_t* kbd_node = NULL;
static vfs_node_t* mice_node = NULL;

#define MICE_BUF_SIZE 192

typedef struct {
    uint8_t buffer[MICE_BUF_SIZE];
    int head, tail;
} mice_state_t;

static mice_state_t mice_state;

static int devfs_evdev_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    (void)offset;
    evdev_state_t* state = (evdev_state_t*)node->internal_data;
    size_t event_count = size / sizeof(struct input_event);
    size_t read = 0;

    while (read < event_count && state->head != state->tail) {
        ((struct input_event*)buf)[read] = state->buffer[state->tail];
        state->tail = (state->tail + 1) % EV_BUFFER_SIZE;
        read++;
    }
    if (read == 0) {
        bool nonblock = false;
        if (current_process) {
            for (int i = 0; i < MAX_FILES; i++) {
                vfs_file_t* f = current_process->files[i];
                if (f && f->node == node) {
                    nonblock = (f->flags & O_NONBLOCK) != 0;
                    break;
                }
            }
        }
        (void)nonblock;
        return -EAGAIN;
    }
    return (int)(read * sizeof(struct input_event));
}

void evdev_push_event(vfs_node_t* node, struct input_event ev) {
    if (!node) return;
    evdev_state_t* state = (evdev_state_t*)node->internal_data;
    state->buffer[state->head] = ev;
    state->head = (state->head + 1) % EV_BUFFER_SIZE;
    if (state->head == state->tail)
        state->tail = (state->tail + 1) % EV_BUFFER_SIZE;
    wake_chan(node);
}

void keyboard_push_mouse_packet(uint8_t b0, uint8_t dx, uint8_t dy) {
    if (mice_node) {
        mice_state.buffer[mice_state.head] = b0;
        mice_state.head = (mice_state.head + 1) % MICE_BUF_SIZE;
        if (mice_state.head == mice_state.tail)
            mice_state.tail = (mice_state.tail + 1) % MICE_BUF_SIZE;
        mice_state.buffer[mice_state.head] = dx;
        mice_state.head = (mice_state.head + 1) % MICE_BUF_SIZE;
        if (mice_state.head == mice_state.tail)
            mice_state.tail = (mice_state.tail + 1) % MICE_BUF_SIZE;
        mice_state.buffer[mice_state.head] = dy;
        mice_state.head = (mice_state.head + 1) % MICE_BUF_SIZE;
        if (mice_state.head == mice_state.tail)
            mice_state.tail = (mice_state.tail + 1) % MICE_BUF_SIZE;
        wake_chan(mice_node);
    }
    if (!mouse_node) return;

    struct input_event ev = {0};
    ev.type = EV_KEY;
    ev.code = BTN_LEFT;
    ev.value = (b0 & 1) ? 1 : 0;
    evdev_push_event(mouse_node, ev);
    ev.code = BTN_RIGHT;
    ev.value = (b0 & 2) ? 1 : 0;
    evdev_push_event(mouse_node, ev);
    ev.code = BTN_MIDDLE;
    ev.value = (b0 & 4) ? 1 : 0;
    evdev_push_event(mouse_node, ev);

    ev.type = EV_REL;
    ev.code = REL_X;
    ev.value = (int8_t)dx;
    evdev_push_event(mouse_node, ev);
    ev.code = REL_Y;
    ev.value = -(int8_t)dy;
    evdev_push_event(mouse_node, ev);

    ev.type = EV_SYN;
    ev.code = SYN_REPORT;
    ev.value = 0;
    evdev_push_event(mouse_node, ev);
}

void evdev_push_mouse_rel(int32_t dx, int32_t dy, int32_t wheel, uint32_t buttons) {
    if (!mouse_node) return;
    struct input_event ev = {0};
    static uint32_t last_buttons = 0;
    for (int i = 0; i < 3; i++) {
        uint32_t bit = 1U << i;
        if ((buttons & bit) != (last_buttons & bit)) {
            ev.type = EV_KEY;
            ev.code = BTN_LEFT + i;
            ev.value = (buttons & bit) ? 1 : 0;
            evdev_push_event(mouse_node, ev);
        }
    }
    last_buttons = buttons;
    if (dx || dy) {
        ev.type = EV_REL;
        ev.code = REL_X;
        ev.value = dx;
        evdev_push_event(mouse_node, ev);
        ev.code = REL_Y;
        ev.value = -dy;
        evdev_push_event(mouse_node, ev);
    }
    if (wheel) {
        ev.type = EV_REL;
        ev.code = REL_WHEEL;
        ev.value = wheel;
        evdev_push_event(mouse_node, ev);
    }
    ev.type = EV_SYN;
    ev.code = SYN_REPORT;
    ev.value = 0;
    evdev_push_event(mouse_node, ev);
}

static int devfs_mice_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    (void)node; (void)offset;
    size_t n = 0;
    while (n + 3 <= size && mice_state.tail != mice_state.head) {
        for (int i = 0; i < 3; i++) {
            ((uint8_t*)buf)[n + i] = mice_state.buffer[mice_state.tail];
            mice_state.tail = (mice_state.tail + 1) % MICE_BUF_SIZE;
        }
        n += 3;
    }
    if (!n) return -EAGAIN;
    return (int)n;
}

static int devfs_evdev_ioctl(vfs_node_t* node, unsigned long request, void* argp) {
    if (!argp) return -EINVAL;
    const char *name = (node == mouse_node) ? "znu-mouse" : "znu-keyboard";

    if (request == 0x80084501) {
        *(int*)argp = 0x010001;
        return 0;
    }
    if (request == 0x80084502) {
        memset(argp, 0, 8);
        return 0;
    }
    if ((request & 0xFFFFFF00) == 0x80004500 && ((request & 0xFF) == 0x03)) {
        size_t len = (request >> 16) & 0xFFFF;
        size_t n = strlen(name) + 1;
        if (n > len) n = len;
        memcpy(argp, name, n);
        return (int)n;
    }
    if ((request & 0xFFFFFF00) == 0x80004500 && (request & 0xFF) >= 0x20) {
        unsigned ev = (request & 0xFF) - 0x20;
        size_t len = (request >> 16) & 0xFFFF;
        if (len > 64) len = 64;
        memset(argp, 0, len);
        if (ev == EV_SYN && len > 0) ((uint8_t*)argp)[0] = 1;
        else if (ev == EV_KEY || ev == EV_REL) memset(argp, 0xFF, len);
        return 0;
    }
    if (request == 0x40044590) return 0;
    return -ENOTTY;
}

static vfs_ops_t devfs_evdev_ops = {
    .read = devfs_evdev_read,
    .write = NULL,
    .find_node = NULL,
    .ioctl = devfs_evdev_ioctl
};

static vfs_ops_t devfs_mice_ops = {
    .read = devfs_mice_read,
    .write = NULL,
    .find_node = NULL
};

static vfs_node_t* evdev_add(vfs_node_t* parent, const char* name, vfs_ops_t* ops) {
    vfs_node_t* node = vfs_create_node(name, VFS_DEVICE);
    if (!node) return NULL;
    evdev_state_t* state = kmalloc(sizeof(evdev_state_t));
    if (!state) return NULL;
    memset(state, 0, sizeof(evdev_state_t));
    node->internal_data = state;
    node->ops = ops;
    vfs_add_child(parent, node);
    return node;
}

void evdev_init(void) {
    ev_root = vfs_create_node("input", VFS_DIRECTORY);
    vfs_add_child(dev_root, ev_root);
    mouse_node = evdev_add(ev_root, "event0", &devfs_evdev_ops);
    kbd_node = evdev_add(ev_root, "event1", &devfs_evdev_ops);

    mice_node = vfs_create_node("mice", VFS_DEVICE);
    if (mice_node) {
        mice_node->ops = &devfs_mice_ops;
        vfs_add_child(ev_root, mice_node);
    }
}
