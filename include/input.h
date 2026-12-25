#ifndef INPUT_H
#define INPUT_H

#include <stdint.h>
#include <sys/time.h>
#include <vfs.h>

#define EV_BUFFER_SIZE 64

struct input_event {
    struct timeval time;
    uint16_t type;
    uint16_t code;
    int32_t value;
};

typedef struct {
    struct input_event buffer[EV_BUFFER_SIZE];
    int head; // Where we write
    int tail; // Where we read
} evdev_state_t;

#define EV_SYN      0x00
#define EV_KEY      0x01
#define EV_REL      0x02
#define EV_ABS      0x03

#define SYN_REPORT  0x00
#define SYN_CONFIG  0x01

#define REL_X       0x00
#define REL_Y       0x01
#define REL_WHEEL   0x08

#define BTN_LEFT    0x110
#define BTN_RIGHT   0x111
#define BTN_MIDDLE  0x112

void evdev_init(void);
void keyboard_init_evdev(void);
void evdev_push_event(vfs_node_t* node, struct input_event ev);
void evdev_push_mouse_rel(int32_t dx, int32_t dy, int32_t wheel, uint32_t buttons);
void keyboard_push_mouse_packet(uint8_t b0, uint8_t dx, uint8_t dy);
void keyboard_handle_hid_key(uint16_t key, bool pressed, uint8_t modifiers);
void keyboard_handle_scancode(uint8_t scancode);

#endif
