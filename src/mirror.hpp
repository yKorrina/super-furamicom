// Address mirroring for ROM images whose size is not a power of two.
//
// A 1.5 MB image, for example, fills the first 1 MB normally and then
// repeats its last 512 KB to cover the 1-2 MB range.

#pragma once

#include <cstddef>

inline std::size_t mirrorOffset(std::size_t offset, std::size_t size) {
    if (size == 0) return 0;
    std::size_t base = 0;
    while (offset >= size) {
        std::size_t chunk = 1;
        while (chunk * 2 <= size) chunk *= 2;
        if (chunk == size) {
            offset %= size;
            break;
        }
        offset -= chunk;
        base += chunk;
        size -= chunk;
    }
    return base + offset;
}
