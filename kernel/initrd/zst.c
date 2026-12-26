#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <page.h>

#define ZSTD_PROGRESS_DOTS 20

/*
 * Map zstd's allocator to the kernel's kmalloc/kfree so the
 * amalgamated decompressor can run in freestanding kernel space.
 *
 * XXH_NO_STDLIB   -> xxHash uses stub malloc/free (not needed by one-shot decompress)
 * ZSTD_DEPS_MALLOC -> prevent zstd from defining its own ZSTD_malloc/free/calloc
 */
#define XXH_NO_STDLIB
#define ZSTD_DEPS_MALLOC
#define ZSTD_malloc(sz)    kmalloc((uint64_t)(sz))
#define ZSTD_free(p)       kfree(p)
#define ZSTD_calloc(n, s)  zstd_calloc((n), (s))

static void* zstd_calloc(size_t n, size_t s) {
    size_t size = n * s;
    void* ptr = kmalloc((uint64_t)size);
    if (ptr)
        memset(ptr, 0, size);
    return ptr;
}

#include <zstddeclib.c>

int64_t zstd_unframe(const uint8_t* source, uint8_t* dest, size_t input_size,
                     size_t max_output)
{
    /* Print progress bar dots using the streaming API */
    unsigned long long const content_size = ZSTD_getFrameContentSize(source, input_size);
    size_t const total = (content_size != ZSTD_CONTENTSIZE_UNKNOWN &&
                          content_size != ZSTD_CONTENTSIZE_ERROR)
                        ? (size_t)content_size : 0;

    ZSTD_DStream* const zds = ZSTD_createDStream();
    if (!zds) {
        return -1;
    }
    size_t const init_ret = ZSTD_initDStream(zds);
    if (ZSTD_isError(init_ret)) {
        ZSTD_freeDStream(zds);
        return -(int64_t)ZSTD_getErrorCode(init_ret);
    }

    ZSTD_inBuffer input = { source, input_size, 0 };
    ZSTD_outBuffer output = { dest, max_output, 0 };

    size_t last_progress = 0;
    size_t ret = 0;

    while (input.pos < input.size) {
        ret = ZSTD_decompressStream(zds, &output, &input);
        if (ZSTD_isError(ret)) {
            ZSTD_freeDStream(zds);
            return -(int64_t)ZSTD_getErrorCode(ret);
        }

        /* Print progress dots: one dot per 10% of decompressed output */
        if (total > 0) {
            size_t pct = (output.pos * 100) / total;
            while (last_progress + 10 <= pct && last_progress < 100) {
                debug_putchar('.');
                last_progress += 10;
            }
        } else {
            /* Unknown content size: print a dot every 16 MiB of output */
            size_t dot_threshold = (output.pos / (16 * 1024 * 1024)) * (16 * 1024 * 1024);
            static size_t last_dot = 0;
            if (dot_threshold > last_dot) {
                debug_putchar('.');
                last_dot = dot_threshold;
            }
        }

        if (ret == 0) {
            break;
        }
    }

    ZSTD_freeDStream(zds);
    debug_putchar('\n');
    return (int64_t)output.pos;
}

size_t zstd_decompressed_size(const uint8_t* source, size_t input_size)
{
    unsigned long long fcs = ZSTD_getFrameContentSize(source, input_size);
    if (fcs != ZSTD_CONTENTSIZE_UNKNOWN && fcs != ZSTD_CONTENTSIZE_ERROR)
        return (size_t)fcs;

    /* Fallback: count output of a single-pass decompress into a growing buffer.
     * This is approximate but good enough for sizing the output buffer. */
    size_t guess = 64 * 1024 * 1024; /* 64 MiB initial guess */
    void* tmp = kmalloc(guess);
    if (!tmp) return 0;

    size_t done = ZSTD_decompress(tmp, guess, source, input_size);
    kfree(tmp);
    if (ZSTD_isError(done)) return 0;
    return done;
}
