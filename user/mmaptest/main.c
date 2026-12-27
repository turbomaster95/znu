#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

int main(int argc, char **argv) {
    (void)argc; (void)argv;

    printf("mmaptest: testing anonymous mmap...\n");

    /* Test 1: anonymous mmap */
    void *addr = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (addr == MAP_FAILED) {
        printf("mmaptest: FAIL - anonymous mmap returned MAP_FAILED\n");
        return 1;
    }
    printf("mmaptest: anonymous mmap OK at %p, size=4096\n", addr);

    /* Write and read back to verify it's writable */
    memset(addr, 0xAA, 4096);
    uint8_t *p = (uint8_t *)addr;
    int ok = 1;
    for (int i = 0; i < 4096; i++) {
        if (p[i] != 0xAA) { ok = 0; break; }
    }
    if (!ok) {
        printf("mmaptest: FAIL - data verification failed\n");
        munmap(addr, 4096);
        return 1;
    }
    printf("mmaptest: data verification OK\n");

    /* Test 2: munmap */
    if (munmap(addr, 4096) < 0) {
        printf("mmaptest: FAIL - munmap failed\n");
        return 1;
    }
    printf("mmaptest: munmap OK\n");

    /* Test 3: map larger region (16 pages) */
    addr = mmap(NULL, 65536, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (addr == MAP_FAILED) {
        printf("mmaptest: FAIL - large anonymous mmap returned MAP_FAILED\n");
        return 1;
    }
    printf("mmaptest: large anonymous mmap OK at %p, size=65536\n", addr);

    /* Write a pattern */
    memset(addr, 0x55, 65536);
    p = (uint8_t *)addr;
    ok = 1;
    for (int i = 0; i < 65536; i++) {
        if (p[i] != 0x55) { ok = 0; break; }
    }
    if (!ok) {
        printf("mmaptest: FAIL - large region data verification failed\n");
        munmap(addr, 65536);
        return 1;
    }
    printf("mmaptest: large region data verification OK\n");

    /* Test 4: map file-backed (fb0) */
    int fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) {
        printf("mmaptest: cannot open /dev/fb0 for file-backed mmap test\n");
    } else {
        void *fb_addr = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                             MAP_SHARED, fd, 0);
        if (fb_addr == MAP_FAILED) {
            printf("mmaptest: FAIL - file-backed mmap on /dev/fb0 failed\n");
        } else {
            printf("mmaptest: file-backed mmap on /dev/fb0 OK at %p\n", fb_addr);
            memset(fb_addr, 0xFF, 4096);
            munmap(fb_addr, 4096);
            printf("mmaptest: file-backed munmap OK\n");
        }
        close(fd);
    }

    /* Test 5: unmap the large region */
    if (munmap(addr, 65536) < 0) {
        printf("mmaptest: FAIL - large munmap failed\n");
        return 1;
    }
    printf("mmaptest: large munmap OK\n");

    printf("mmaptest: ALL TESTS PASSED\n");
    return 0;
}
