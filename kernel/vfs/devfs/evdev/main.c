#include <input.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <vfs.h>
#include <page.h>
#include <ipc.h>
#include <proc.h>
#include <fcntl.h>
#include <timekeeper.h>

extern vfs_node_t* dev_root;
vfs_node_t* ev_root = NULL;
static vfs_node_t* mouse_node = NULL;
static vfs_node_t* kbd_node = NULL;
static vfs_node_t* mice_node = NULL;

#define MICE_BUF_SIZE 64
#define EVDEV_IOCTL_MAX 256

typedef struct {
    uint8_t packet[3];
} mice_packet_t;

typedef struct {
    mice_packet_t packets[MICE_BUF_SIZE];
    int head, tail;
} mice_state_t;

static mice_state_t mice_state;

static inline void evdev_set_bit(uint8_t* bits, size_t len, unsigned int bit) {
    if (bit / 8 < len)
        bits[bit / 8] |= (uint8_t)(1U << (bit % 8));
}

static inline void evdev_clear_bit(uint8_t* bits, size_t len, unsigned int bit) {
    if (bit / 8 < len)
        bits[bit / 8] &= (uint8_t)~(1U << (bit % 8));
}

static inline int evdev_copy_string(void* argp, size_t size, const char* str) {
    size_t n = strlen(str) + 1;
    if (n > size) n = size;
    if (n) {
        memcpy(argp, str, n);
        ((char*)argp)[n - 1] = '\0';
    }
    return (int)n;
}

static int devfs_evdev_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    (void)offset;
    evdev_state_t* state = (evdev_state_t*)node->internal_data;
    if (!state) return -ENODEV;
    if (size < sizeof(struct input_event)) return -EINVAL;
    size_t event_count = size / sizeof(struct input_event);
    size_t read = 0;

    while (read < event_count && state->head != state->tail) {
        ((struct input_event*)buf)[read] = state->buffer[state->tail];
        state->tail = (state->tail + 1) % EV_BUFFER_SIZE;
        read++;
    }
    if (read == 0)
        return -EAGAIN;
    return (int)(read * sizeof(struct input_event));
}

static int devfs_evdev_write(vfs_node_t* node, const void* buf, size_t size, size_t offset) {
    (void)node;
    (void)offset;
    if (!buf) return -EFAULT;
    if (size % sizeof(struct input_event)) return -EINVAL;
    return (int)size;
}

void evdev_push_event(vfs_node_t* node, struct input_event ev) {
    if (!node || !node->internal_data) return;
    evdev_state_t* state = (evdev_state_t*)node->internal_data;

    uint64_t ns = timekeeper_timefromboot();
    ev.time.tv_sec = (long)(ns / 1000000000ULL);
    ev.time.tv_usec = (long)((ns % 1000000000ULL) / 1000ULL);

    if (ev.type == EV_KEY && ev.code < KEY_MAX + 1) {
        if (ev.value)
            evdev_set_bit(state->keys, sizeof(state->keys), ev.code);
        else
            evdev_clear_bit(state->keys, sizeof(state->keys), ev.code);
    }

    state->buffer[state->head] = ev;
    state->head = (state->head + 1) % EV_BUFFER_SIZE;
    if (state->head == state->tail)
        state->tail = (state->tail + 1) % EV_BUFFER_SIZE;
    wake_chan(node);
}

void keyboard_push_mouse_packet(uint8_t b0, uint8_t dx, uint8_t dy) {
    if (mice_node) {
        mice_state.packets[mice_state.head].packet[0] = b0;
        mice_state.packets[mice_state.head].packet[1] = dx;
        mice_state.packets[mice_state.head].packet[2] = dy;
        mice_state.head = (mice_state.head + 1) % MICE_BUF_SIZE;
        if (mice_state.head == mice_state.tail)
            mice_state.tail = (mice_state.tail + 1) % MICE_BUF_SIZE;
        wake_chan(mice_node);
    }

    evdev_push_mouse_rel((int32_t)(int8_t)dx, (int32_t)(int8_t)dy, 0, b0 & 0x07);
}

void evdev_push_mouse_rel(int32_t dx, int32_t dy, int32_t wheel, uint32_t buttons) {
    if (!mouse_node || !mouse_node->internal_data) return;
    evdev_state_t* state = (evdev_state_t*)mouse_node->internal_data;
    struct input_event ev = {0};
    bool changed = false;

    buttons &= 0x07;
    for (int i = 0; i < 3; i++) {
        uint32_t bit = 1U << i;
        if ((buttons & bit) != (state->buttons & bit)) {
            ev.type = EV_KEY;
            ev.code = BTN_LEFT + i;
            ev.value = (buttons & bit) ? 1 : 0;
            evdev_push_event(mouse_node, ev);
            changed = true;
        }
    }
    state->buttons = buttons;

    if (dx) {
        ev.type = EV_REL;
        ev.code = REL_X;
        ev.value = dx;
        evdev_push_event(mouse_node, ev);
        changed = true;
    }
    if (dy) {
        ev.type = EV_REL;
        ev.code = REL_Y;
        ev.value = -dy;
        evdev_push_event(mouse_node, ev);
        changed = true;
    }
    if (wheel) {
        ev.type = EV_REL;
        ev.code = REL_WHEEL;
        ev.value = wheel;
        evdev_push_event(mouse_node, ev);
        changed = true;
    }

    if (changed) {
        ev.type = EV_SYN;
        ev.code = SYN_REPORT;
        ev.value = 0;
        evdev_push_event(mouse_node, ev);
    }
}

static int devfs_mice_read(vfs_node_t* node, void* buf, size_t size, size_t offset) {
    (void)node; (void)offset;
    size_t n = 0;
    while (n + 3 <= size && mice_state.tail != mice_state.head) {
        memcpy((uint8_t*)buf + n, mice_state.packets[mice_state.tail].packet, 3);
        mice_state.tail = (mice_state.tail + 1) % MICE_BUF_SIZE;
        n += 3;
    }
    if (!n) return -EAGAIN;
    return (int)n;
}

static int devfs_evdev_ioctl(vfs_node_t* node, unsigned long request, void* argp) {
    if (!argp) return -EINVAL;
    evdev_state_t* state = (evdev_state_t*)node->internal_data;
    if (!state) return -ENODEV;

    unsigned int type = (unsigned int)((request >> 8) & 0xFF);
    unsigned int nr = (unsigned int)(request & 0xFF);
    size_t size = (size_t)((request >> 16) & 0x3FFF);
    if (type != 'E') return -ENOTTY;
    if (size > EVDEV_IOCTL_MAX) return -EINVAL;

    p_debug("evdev", "ioctl type='E' nr=0x%x size=%zu", nr, size);

    bool mouse = (node == mouse_node);
    const char* name = mouse ? "znu-mouse" : "znu-keyboard";
    const char* phys = mouse ? "isa0060/serio1/input0" : "isa0060/serio0/input0";

    if (nr >= 0x20 && nr <= 0x3f) {
        unsigned int ev = nr - 0x20;
        if (ev > EV_MAX) return -EINVAL;
        memset(argp, 0, size);
        if (ev == 0) {
            /* Event types supported by this device. */
            evdev_set_bit(argp, size, EV_SYN);
            evdev_set_bit(argp, size, EV_KEY);
            if (mouse) evdev_set_bit(argp, size, EV_REL);
        } else if (ev == EV_KEY) {
            if (mouse) {
                evdev_set_bit(argp, size, BTN_LEFT);
                evdev_set_bit(argp, size, BTN_RIGHT);
                evdev_set_bit(argp, size, BTN_MIDDLE);
            } else {
                for (unsigned int bit = 1; bit < 128; bit++)
                    evdev_set_bit(argp, size, bit);
            }
        } else if (ev == EV_REL && mouse) {
            evdev_set_bit(argp, size, REL_X);
            evdev_set_bit(argp, size, REL_Y);
            evdev_set_bit(argp, size, REL_WHEEL);
        }
        return 0;
    }

    if (nr >= 0x40 && nr <= 0x7f) {
        unsigned int abs = nr - 0x40;
        if (abs > ABS_MAX) return -EINVAL;
        if (size < sizeof(struct input_absinfo)) return -EINVAL;
        memset(argp, 0, sizeof(struct input_absinfo));
        return 0;
    }

    switch (nr) {
        case 0x01: { /* EVIOCGVERSION */
            if (size < sizeof(int)) return -EINVAL;
            int version = EV_VERSION;
            memcpy(argp, &version, sizeof(version));
            return 0;
        }
        case 0x02: { /* EVIOCGID */
            p_debug("evdev", "EVIOCGID: node=%p mouse_node=%p mouse=%d size=%zu",
                    node, mouse_node, (int)mouse, size);
            if (size < sizeof(struct input_id)) return -EINVAL;
            struct input_id id = {
                .bustype = BUS_I8042,
                .vendor = 0x0001,
                .product = (uint16_t)(mouse ? 0x0002 : 0x0001),
                .version = 0x0100,
            };
            p_debug("evdev", "EVIOCGID: bustype=%u vendor=%u product=%u version=%u",
                    id.bustype, id.vendor, id.product, id.version);
            memcpy(argp, &id, sizeof(id));
            return 0;
        }
        case 0x03: { /* EVIOCGREP */
            if (size < 2 * sizeof(unsigned int)) return -EINVAL;
            unsigned int rep[2] = { 250, 33 };
            memcpy(argp, rep, sizeof(rep));
            return 0;
        }
        case 0x06: /* EVIOCGNAME */
            return evdev_copy_string(argp, size, name);
        case 0x07: /* EVIOCGPHYS */
            return evdev_copy_string(argp, size, phys);
        case 0x08: /* EVIOCGUNIQ */
            return -ENOENT;
        case 0x09: /* EVIOCGPROP */
            memset(argp, 0, size);
            return 0;
        case 0x18: { /* EVIOCGKEY */
            size_t n = sizeof(state->keys);
            if (n > size) n = size;
            memset(argp, 0, size);
            memcpy(argp, state->keys, n);
            return 0;
        }
        case 0x19: /* EVIOCGLED */
        case 0x1b: /* EVIOCGSW */
            memset(argp, 0, size);
            return 0;
        case 0x90: { /* EVIOCGRAB (argument is passed by value) */
            int grab = 0;
            memcpy(&grab, argp, sizeof(grab));
            state->grabbed = grab != 0;
            return 0;
        }
        case 0xa0: /* EVIOCSCLOCKID */
            return 0;
        default:
            break;
    }
    return -ENOTTY;
}

static vfs_ops_t devfs_evdev_ops = {
    .read = devfs_evdev_read,
    .write = devfs_evdev_write,
    .find_node = NULL,
    .ioctl = devfs_evdev_ioctl
};

static vfs_ops_t devfs_mice_ops = {
    .read = devfs_mice_read,
    .write = NULL,
    .find_node = NULL
};

bool evdev_is_node(vfs_node_t* node) {
    if (!node) return false;
    return node->ops == &devfs_evdev_ops || node->ops == &devfs_mice_ops;
}

bool evdev_has_pending_events(vfs_node_t* node) {
    if (!node) return false;
    if (node->ops == &devfs_evdev_ops) {
        evdev_state_t* state = (evdev_state_t*)node->internal_data;
        return state && state->head != state->tail;
    }
    if (node->ops == &devfs_mice_ops)
        return mice_state.head != mice_state.tail;
    return false;
}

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
