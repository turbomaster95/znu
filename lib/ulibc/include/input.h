#ifndef INPUT_H
#define INPUT_H

#include <sys/time.h>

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

// Synchronization events
#define SYN_REPORT  0x00
#define SYN_CONFIG  0x01

#define REL_X       0x00
#define REL_Y       0x01
#define REL_WHEEL   0x08

#define BTN_LEFT    0x110
#define BTN_RIGHT   0x111
#define BTN_MIDDLE  0x112

#define EVIOCGVERSION  0x80084501
#define EVIOCGID       0x80084502
#define EVIOCGNAME(len) (0x80004500 | ((len) << 16) | 0x03)
#define EVIOCGBIT(ev,len) (0x80004500 | ((len) << 16) | (0x20 + (ev)))
#define EVIOCGRAB      0x40044590

#endif
