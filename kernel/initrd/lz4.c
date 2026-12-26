#include <stdint.h>
#include <stddef.h>

static uint8_t* lz4_decompress_block(const uint8_t* source, uint8_t* dest, uint8_t* oend, size_t isize) {
    const uint8_t* ip = source;
    const uint8_t* const iend = ip + isize;
    uint8_t* op = dest;

    while (ip < iend) {
        uint8_t token = *ip++;
        size_t lit_len = token >> 4;

        if (lit_len == 15) {
            uint8_t s;
            do {
                if (ip >= iend) return NULL;
                s = *ip++;
                lit_len += s;
            } while (s == 255);
        }

        if (ip + lit_len > iend || op + lit_len > oend) return NULL;
        for (size_t i = 0; i < lit_len; i++) *op++ = *ip++;

        if (ip >= iend) break;

        if (ip + 2 > iend) return NULL;
        uint16_t offset = ip[0] | (ip[1] << 8);
        ip += 2;
        if (offset == 0 || (size_t)(op - dest) < offset) return NULL;

        size_t mat_len = token & 0x0F;
        if (mat_len == 15) {
            uint8_t s;
            do {
                if (ip >= iend) return NULL;
                s = *ip++;
                mat_len += s;
            } while (s == 255);
        }
        mat_len += 4;

        if (op + mat_len > oend) return NULL;
        uint8_t* ref = op - offset;
        for (size_t i = 0; i < mat_len; i++) *op++ = *ref++;
    }
    return op;
}

int64_t lz4_unframe(const uint8_t* source, uint8_t* dest, size_t input_size, size_t max_output) {
    const uint8_t* ip = source;
    const uint8_t* iend = source + input_size;
    uint8_t* op = dest;
    uint8_t* oend = dest + max_output;

    if (input_size < 7) return -1;

    uint32_t magic = ip[0] | (ip[1] << 8) | (ip[2] << 16) | (ip[3] << 24);

    // Legacy Frame: 0x184C2102
    if (magic == 0x184C2102) {
        ip += 4;
        while (ip < iend) {
            if (ip + 4 > iend) break;
            uint32_t block_size = ip[0] | (ip[1] << 8) | (ip[2] << 16) | (ip[3] << 24);
            ip += 4;
            if (block_size == 0) break;
            if (ip + block_size > iend) return -3;

            op = lz4_decompress_block(ip, op, oend, block_size);
            if (!op) return -4;
            ip += block_size;
        }
        return (int64_t)(op - dest);
    }

    // Standard Frame: 0x184D2204
    if (magic != 0x184D2204) return -1;
    ip += 4;

    uint8_t flg = *ip++;
    uint8_t bd  = *ip++; (void)bd;

    uint8_t block_checksum   = (flg >> 2) & 1; // Bit 2: B.Checksum
    uint8_t content_size     = (flg >> 3) & 1; // Bit 3: C.Size
    uint8_t content_checksum = (flg >> 4) & 1; // Bit 4: C.Checksum
    uint8_t dict_id          = (flg >> 0) & 1; // Bit 0: DictID

    if (content_size) ip += 8;
    if (dict_id)      ip += 4;
    ip++; // skip header chksum

    while (ip < iend) {
        if (ip + 4 > iend) break;
        uint32_t block_size = ip[0] | (ip[1] << 8) | (ip[2] << 16) | (ip[3] << 24);
        ip += 4;

        if (block_size == 0) {
            if (content_checksum && ip + 4 <= iend) ip += 4;
            break; // EndMark
        }

        if (block_size & 0x80000000) {
            uint32_t real_size = block_size & 0x7FFFFFFF;
            if (ip + real_size > iend || op + real_size > oend) return -2;
            for (uint32_t i = 0; i < real_size; i++) *op++ = *ip++;
        } else {
            if (ip + block_size > iend) return -3;
            op = lz4_decompress_block(ip, op, oend, block_size);
            if (!op) return -4;
            ip += block_size;
        }

        if (block_checksum) {
            if (ip + 4 > iend) return -3;
            ip += 4;
        }
    }

    return (int64_t)(op - dest);
}

/* Return the uncompressed size declared in a standard LZ4 frame, or 0 if unknown. */
size_t lz4_unframe_size(const uint8_t* source, size_t input_size) {
    if (input_size < 7) return 0;

    uint32_t magic = source[0] | (source[1] << 8) | (source[2] << 16) | (source[3] << 24);
    if (magic != 0x184D2204) return 0;

    uint8_t flg = source[4];
    if (!((flg >> 3) & 1)) return 0; // C.Size flag not set

    uint64_t size = 0;
    for (int i = 0; i < 8; i++)
        size |= (uint64_t)source[6 + i] << (8 * i);
    return (size_t)size;
}
