#ifndef INPUT_H
#define INPUT_H

#include <stdint.h>
#include <sys/time.h>

#define EV_BUFFER_SIZE 64

struct input_event {
    struct timeval time;
    uint16_t type;
    uint16_t code;
    int32_t value;
};

struct input_id {
    uint16_t bustype;
    uint16_t vendor;
    uint16_t product;
    uint16_t version;
};

struct input_absinfo {
    int32_t value;
    int32_t minimum;
    int32_t maximum;
    int32_t fuzz;
    int32_t flat;
    int32_t resolution;
};

#define EV_SYN      0x00
#define EV_KEY      0x01
#define EV_REL      0x02
#define EV_ABS      0x03
#define EV_MSC      0x04
#define EV_SW       0x05
#define EV_LED      0x11
#define EV_SND      0x12
#define EV_REP      0x14
#define EV_FF       0x15
#define EV_MAX      0x1f

// Synchronization events
#define SYN_REPORT  0x00
#define SYN_CONFIG  0x01
#define SYN_DROPPED 0x03

#define REL_X       0x00
#define REL_Y       0x01
#define REL_WHEEL   0x08
#define REL_MAX     0x0f

#define ABS_MAX     0x3f

#define KEY_MAX     0x2ff
#define BTN_LEFT    0x110
#define BTN_RIGHT   0x111
#define BTN_MIDDLE  0x112

#define EV_VERSION  0x010001
#define BUS_I8042   0x11

#define EVDEV_IOC_NRSHIFT    0
#define EVDEV_IOC_TYPESHIFT  8
#define EVDEV_IOC_SIZESHIFT  16
#define EVDEV_IOC_DIRSHIFT   30
#define EVDEV_IOC_READ       2
#define EVDEV_IOC_WRITE      1
#define EVDEV_IOC(dir, type, nr, size) \
    (((unsigned long)(dir) << EVDEV_IOC_DIRSHIFT) | \
     ((unsigned long)(type) << EVDEV_IOC_TYPESHIFT) | \
     ((unsigned long)(nr) << EVDEV_IOC_NRSHIFT) | \
     ((unsigned long)(size) << EVDEV_IOC_SIZESHIFT))

#define EVIOCGVERSION       EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x01, sizeof(int))
#define EVIOCGID            EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x02, sizeof(struct input_id))
#define EVIOCGREP           EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x03, 2 * sizeof(unsigned int))
#define EVIOCGNAME(len)     EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x06, (len))
#define EVIOCGPHYS(len)     EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x07, (len))
#define EVIOCGUNIQ(len)     EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x08, (len))
#define EVIOCGPROP(len)     EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x09, (len))
#define EVIOCGKEY(len)      EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x18, (len))
#define EVIOCGLED(len)      EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x19, (len))
#define EVIOCGSW(len)       EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x1b, (len))
#define EVIOCGBIT(ev, len)  EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x20 + (ev), (len))
#define EVIOCGABS(abs)      EVDEV_IOC(EVDEV_IOC_READ, 'E', 0x40 + (abs), sizeof(struct input_absinfo))
#define EVIOCGRAB           EVDEV_IOC(EVDEV_IOC_WRITE, 'E', 0x90, sizeof(int))
#define EVIOCSCLOCKID       EVDEV_IOC(EVDEV_IOC_WRITE, 'E', 0xa0, sizeof(int))

#endif
