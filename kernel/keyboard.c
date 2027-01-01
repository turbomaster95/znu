#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <devfs.h>
#include <vfs.h>
#include <kernel/tty.h>
#include <input.h>
#include <prelude.h>

#define KB_BUF_SIZE 256

extern int active_tty;

static uint8_t kb_buffer[KB_BUF_SIZE];
static volatile size_t kb_head = 0;
static volatile size_t kb_tail = 0;

static uint8_t shift_pressed = 0;
static uint8_t ctrl_pressed = 0;
static uint8_t extended = 0;

static vfs_node_t* kbd_event_node = NULL;

void keyboard_init_evdev(void) {
    kbd_event_node = vfs_path_to_node("/dev/input/event1");
}

static const char ascii[128] = {
    [0x01] = 27,
    [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4', [0x06] = '5',
    [0x07] = '6', [0x08] = '7', [0x09] = '8', [0x0A] = '9', [0x0B] = '0',
    [0x0C] = '-', [0x0D] = '=',
    [0x0E] = 127,
    [0x0F] = '\t',
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r', [0x14] = 't',
    [0x15] = 'y', [0x16] = 'u', [0x17] = 'i', [0x18] = 'o', [0x19] = 'p',
    [0x1A] = '[', [0x1B] = ']',
    [0x1C] = '\r',
    [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f', [0x22] = 'g',
    [0x23] = 'h', [0x24] = 'j', [0x25] = 'k', [0x26] = 'l', [0x27] = ';',
    [0x28] = '\'', [0x29] = '`',
    [0x2B] = '\\',
    [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v', [0x30] = 'b',
    [0x31] = 'n', [0x32] = 'm', [0x33] = ',', [0x34] = '.', [0x35] = '/',
    [0x37] = '*',
    [0x39] = ' ',
};

static const char ascii_shifted[128] = {
    [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$', [0x06] = '%',
    [0x07] = '^', [0x08] = '&', [0x09] = '*', [0x0A] = '(', [0x0B] = ')',
    [0x0C] = '_', [0x0D] = '+',
    [0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R', [0x14] = 'T',
    [0x15] = 'Y', [0x16] = 'U', [0x17] = 'I', [0x18] = 'O', [0x19] = 'P',
    [0x1A] = '{', [0x1B] = '}',
    [0x1E] = 'A', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F', [0x22] = 'G',
    [0x23] = 'H', [0x24] = 'J', [0x25] = 'K', [0x26] = 'L', [0x27] = ':',
    [0x28] = '"', [0x29] = '~',
    [0x2B] = '|',
    [0x2C] = 'Z', [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V', [0x30] = 'B',
    [0x31] = 'N', [0x32] = 'M', [0x33] = '<', [0x34] = '>', [0x35] = '?',
};

void keyboard_handle_scancode(uint8_t scancode) {
    struct input_event ev;
    ev.type = EV_KEY;
    ev.code = (scancode & 0x7F); // Use raw scancode as keycode for now
    ev.value = (scancode & 0x80) ? 0 : 1;

    if (kbd_event_node) {
        evdev_push_event(kbd_event_node, ev);
    }
    
    struct input_event sync;
    sync.type = EV_SYN;
    sync.code = SYN_REPORT;
    sync.value = 0;

    if (kbd_event_node) {
        evdev_push_event(kbd_event_node, sync);
    }

    // SHIFT PRESSED
    if (scancode == 0x2A || scancode == 0x36) {
        shift_pressed = 1;
        return;
    }

    // SHIFT RELEASED
    if (scancode == 0xAA || scancode == 0xB6) {
        shift_pressed = 0;
        return;
    }

    // CTRL PRESSED
    if (scancode == 0x1D) {
        ctrl_pressed = 1;
        return;
    }

    // CTRL RELEASED
    if (scancode == 0x9D) {
        ctrl_pressed = 0;
        return;
    }
    
    // ARROW KEYS / EXTENDED KEYS
    if (scancode == 0xE0) {
        extended = 1;
        return;
    }

    // KEY RELEASE
    if (scancode & 0x80)
        return;

    char c = 0;

    if (extended) {
        extended = 0;
    
        switch (scancode) {
            case 0x48: // UP
                tty_input_char(active_tty, 27);
                tty_input_char(active_tty, '[');
                tty_input_char(active_tty, 'A');
                return;
    
            case 0x50: // DOWN
                tty_input_char(active_tty, 27);
                tty_input_char(active_tty, '[');
                tty_input_char(active_tty, 'B');
                return;
    
            case 0x4D: // RIGHT
                tty_input_char(active_tty, 27);
                tty_input_char(active_tty, '[');
                tty_input_char(active_tty, 'C');
                return;
    
            case 0x4B: // LEFT
                tty_input_char(active_tty, 27);
                tty_input_char(active_tty, '[');
                tty_input_char(active_tty, 'D');
                return;
        }
    
        return;
    }

    if (scancode < 127) {
        c = shift_pressed && ascii_shifted[scancode]
                ? ascii_shifted[scancode]
                : ascii[scancode];
    }

    if (!c)
        return;

    // CTRL KEY COMBOS
    if (ctrl_pressed) {
        if (c >= 'a' && c <= 'z')
            c = c - 'a' + 1;
        else if (c >= 'A' && c <= 'Z')
            c = c - 'A' + 1;
    }

    kb_buffer[kb_head] = (uint8_t)c;
    kb_head = (kb_head + 1) % KB_BUF_SIZE;

    // p_debug("[kbd] char=0x%x tty=%d", (unsigned char)c, active_tty);
    tty_input_char(active_tty, c);
}

size_t keyboard_read(char *buf, size_t count) {
    size_t i = 0;

    while (i < count && kb_head != kb_tail) {
        buf[i++] = (char)kb_buffer[kb_tail];
        kb_tail = (kb_tail + 1) % KB_BUF_SIZE;
    }

    return i;
}

void keyboard_handle_hid_key(uint16_t key, bool pressed, uint8_t modifiers) {
    static uint8_t caps_lock = 0;

    uint8_t shift = (modifiers & (0x02 | 0x20)) != 0;
    uint8_t ctrl = (modifiers & (0x01 | 0x10)) != 0;

    struct input_event ev = {0};
    ev.type = EV_KEY;
    ev.code = key;
    ev.value = pressed ? 1 : 0;

    if (kbd_event_node) {
        evdev_push_event(kbd_event_node, ev);
        struct input_event sync = {0};
        sync.type = EV_SYN;
        sync.code = SYN_REPORT;
        evdev_push_event(kbd_event_node, sync);
    }

    if (!pressed) return;

    if (key == 0x39) {
        caps_lock ^= 1;
        return;
    }

    char c = 0;

    if (key >= 0x04 && key <= 0x1D) {
        c = (char)((shift ^ caps_lock) ? 'A' + key - 0x04 : 'a' + key - 0x04);
    } else if (key >= 0x1E && key <= 0x27) {
        static const char normal[] = "1234567890";
        static const char shifted[] = "!@#$%^&*()";
        c = (shift ? shifted : normal)[key - 0x1E];
    } else {
        switch (key) {
            case 0x28: c = '\r'; break;
            case 0x29: c = 27; break;
            case 0x2A: c = 127; break;
            case 0x2B: c = '\t'; break;
            case 0x2C: c = ' '; break;
            case 0x2D: c = shift ? '_' : '-'; break;
            case 0x2E: c = shift ? '+' : '='; break;
            case 0x2F: c = shift ? '{' : '['; break;
            case 0x30: c = shift ? '}' : ']'; break;
            case 0x31: c = shift ? '|' : '\\'; break;
            case 0x33: c = shift ? ':' : ';'; break;
            case 0x34: c = shift ? '"' : '\''; break;
            case 0x35: c = shift ? '~' : '`'; break;
            case 0x36: c = shift ? '<' : ','; break;
            case 0x37: c = shift ? '>' : '.'; break;
            case 0x38: c = shift ? '?' : '/'; break;
            case 0x55: c = '*'; break;
            case 0x56: c = shift ? '|' : '\\'; break;
            case 0x57: c = '+'; break;
            case 0x58: c = '\r'; break;
            default: break;
        }
    }

    if (!c) return;

    if (ctrl) {
        if (c >= 'a' && c <= 'z') c = c - 'a' + 1;
        else if (c >= 'A' && c <= 'Z') c = c - 'A' + 1;
    }

    kb_buffer[kb_head] = (uint8_t)c;
    kb_head = (kb_head + 1) % KB_BUF_SIZE;

    tty_input_char(active_tty, c);
}
