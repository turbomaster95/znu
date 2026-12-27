#include <stdint.h>
#include <stdlib.h>
#include <input.h>
#include <x86.h>

static void ps2_wait_input(void) {
    while (inb(0x64) & 2);
}

static void ps2_wait_output(void) {
    while (!(inb(0x64) & 1));
}

void ps2_init(void) {
    ps2_wait_input();
    outb(0x64, 0xAD);

    ps2_wait_input();
    outb(0x64, 0xA7);

    while (inb(0x64) & 1) {
        inb(0x60);
    }

    ps2_wait_input();
    outb(0x64, 0x20);

    ps2_wait_output();
    uint8_t config = inb(0x60);

    // Enable IRQ1 + IRQ2 (mouse) + translation
    config |= (1 << 0);
    config |= (1 << 1);
    config |= (1 << 6);

    // Write config back
    ps2_wait_input();
    outb(0x64, 0x60);

    ps2_wait_input();
    outb(0x60, config);

    // Enable keyboard interface
    ps2_wait_input();
    outb(0x64, 0xAE);

    // Enable scanning
    ps2_wait_input();
    outb(0x60, 0xF4);

    // Wait for ACK
    ps2_wait_output();
    uint8_t ack = inb(0x60);

    p_debug("ps2", "Enable scanning ACK=0x%x", ack);

    p_info("ps2", "Initialized PS/2");

    /* Initialize PS/2 mouse and enable data reporting */
    ps2_mouse_init();
    p_info("ps2", "PS/2 mouse initialized");
}

static void ps2_wait_write(void) {
    for (int i = 0; i < 100000; i++) {
        if (!(inb(0x64) & 2)) return;
    }
}

static void ps2_mouse_write(uint8_t cmd) {
    ps2_wait_write();
    outb(0x64, 0xD4);
    ps2_wait_write();
    outb(0x60, cmd);
}

static void ps2_mouse_drain_ack(void) {
    for (int i = 0; i < 100000; i++) {
        uint8_t status = inb(0x64);
        if (!(status & 1)) continue;
        if (!(status & 0x20)) break;
        inb(0x60);
        return;
    }
}

void ps2_mouse_init(void) {
    ps2_wait_write();
    outb(0x64, 0xA8);

    ps2_mouse_write(0xF6);
    ps2_mouse_drain_ack();
    ps2_mouse_write(0xF4);
    ps2_mouse_drain_ack();
}
