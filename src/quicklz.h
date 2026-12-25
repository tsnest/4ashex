#pragma once
// Minimal bounds-checked decompressor for QuickLZ 1.5.x, compression level 3.
#include <cstddef>
#include <cstdint>
#include <cstring>

inline uint32_t QlzReadLE(const uint8_t* p, const uint8_t* end) {
    uint32_t v = 0;
    for (int i = 0; i < 4 && p + i < end; ++i) {
        v |= static_cast<uint32_t>(p[i]) << (8 * i);
    }
    return v;
}

// Block layout: flags (1), compressed size (4), decompressed size (4), data.
// compressed size includes this 9-byte header.
inline bool IsQuickLZ(const uint8_t* src, size_t srcSize, size_t dstSize) {
    if (srcSize < 9 || !(src[0] & 0x02)) {          // long header only
        return false;
    }
    if (((src[0] >> 2) & 0x03) != 3) {              // level 3 only
        return false;
    }
    return QlzReadLE(src + 1, src + srcSize) == srcSize &&
           QlzReadLE(src + 5, src + srcSize) == dstSize;
}

// Returns the number of bytes written, or -1 if the data is damaged.
inline int QuickLZDecompress(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t dstSize) {
    if (!IsQuickLZ(src, srcSize, dstSize)) {
        return -1;
    }

    const uint8_t* const srcEnd = src + srcSize;
    const uint8_t* ip = src + 9;
    size_t op = 0;

    if (!(src[0] & 0x01)) {                         // stored without compression
        if (srcSize - 9 != dstSize) {
            return -1;
        }
        std::memcpy(dst, ip, dstSize);
        return static_cast<int>(dstSize);
    }

    uint32_t control = 1;
    while (op < dstSize) {
        if (control == 1) {
            if (srcEnd - ip < 4) {
                return -1;
            }
            control = QlzReadLE(ip, srcEnd);
            ip += 4;
        }

        if (control & 1) {                          // back reference
            const uint32_t fetch = QlzReadLE(ip, srcEnd);
            size_t offset, length, used;

            if ((fetch & 3) == 0) {
                offset = (fetch & 0xff) >> 2;
                length = 3;
                used = 1;
            } else if ((fetch & 2) == 0) {
                offset = (fetch & 0xffff) >> 2;
                length = 3;
                used = 2;
            } else if ((fetch & 1) == 0) {
                offset = (fetch & 0xffff) >> 6;
                length = ((fetch >> 2) & 15) + 3;
                used = 2;
            } else if ((fetch & 127) != 3) {
                offset = (fetch >> 7) & 0x1ffff;
                length = ((fetch >> 2) & 0x1f) + 2;
                used = 3;
            } else {
                offset = fetch >> 15;
                length = ((fetch >> 7) & 255) + 3;
                used = 4;
            }

            if (static_cast<size_t>(srcEnd - ip) < used || offset == 0 || offset > op || length > dstSize - op) {
                return -1;
            }
            ip += used;

            // byte by byte: source and destination may overlap
            for (size_t i = 0; i < length; ++i, ++op) {
                dst[op] = dst[op - offset];
            }
        } else {                                    // literal
            if (ip >= srcEnd) {
                return -1;
            }
            dst[op++] = *ip++;
        }
        control >>= 1;
    }

    return static_cast<int>(op);
}
