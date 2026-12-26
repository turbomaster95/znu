#ifndef _KERNEL_H
#define _KERNEL_H

#include <stdint.h>
#include <stddef.h>

// This file contains definitions of functions called by kmain, but who don't necessarily need their own .h files.
// The arch-specific counterpart of this is at arch/x86/include/x86.h

extern uint32_t lapic_ticks_per_ms;
extern uintptr_t stack_top;
extern bool vmm_ready;

void serial_write_string(const char* str);
void serial_putchar(char c);
int is_transmit_empty(void);
void serial_init(void);
char serial_read(void);
int serial_read_nonblock(char* buf, int count);
int serial_received(void);
void calibrate_lapic_timer_no_irq(void);
int lz4_unframe(const uint8_t* source, uint8_t* dest, size_t input_size, size_t max_output);
int zstd_unframe(const uint8_t* source, uint8_t* dest, size_t input_size, size_t max_output);
void jump_to_usermode(uintptr_t entry, uintptr_t stack);
void kernel_reboot(void);
void kernel_shutdown(void);
void lapic_timer_test(void);
void parse_cmdline(char *cmdline);
bool boot_get_flag(const char *key);
const char* boot_get_value(const char *key);

#endif
