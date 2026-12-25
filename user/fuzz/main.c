#include <stdint.h>
#include <string.h>
#include <syscall.h>
#include <help.h>

static const char *HELP =
    "fuzz\t\trandom syscall fuzzer (debug/stress test)\n"
    "-h, --help\t\tShow this help and exit\n";

static uint32_t rng_state = 1;

static uint32_t xorshift32(void) {
    uint32_t x = rng_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    rng_state = x;
    return x;
}

int main(int argc, char **argv) {
    help_register(HELP);
    if (help_wants(argc, argv)) { help_show("fuzz"); return 0; }
    (void)argc; (void)argv;
    { int pid; __asm__ volatile("syscall":"=a"(pid):"a"(39):"rcx","r11","memory"); rng_state ^= (uint32_t)pid; }
    while (1) {
        uint64_t n   = xorshift32() & 0x7F;
        uint64_t a1  = ((uint64_t)xorshift32() << 32) | xorshift32();
        uint64_t a2  = ((uint64_t)xorshift32() << 32) | xorshift32();
        uint64_t a3  = ((uint64_t)xorshift32() << 32) | xorshift32();
        uint64_t a4  = ((uint64_t)xorshift32() << 32) | xorshift32();
        uint64_t a5  = ((uint64_t)xorshift32() << 32) | xorshift32();
        register uint64_t r10 __asm__("r10") = a4;
        register uint64_t r8  __asm__("r8")  = a5;
        uint64_t ret;
        __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8) : "rcx","r11","memory");
        (void)ret;
    }
    return 0;
}
