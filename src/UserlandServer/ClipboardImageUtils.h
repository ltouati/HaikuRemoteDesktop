#ifndef CLIPBOARD_IMAGE_UTILS_H
#define CLIPBOARD_IMAGE_UTILS_H

#include <cstddef>
#include <cstdint>

namespace ClipboardImageUtils {

static constexpr size_t kMaxClipboardImageBytes = 8U * 1024U * 1024U; // 8 MiB
static constexpr size_t kMinPngBytes = 24U;

inline bool
IsValidPng(const uint8_t *data, size_t len) {
    if (!data || len < kMinPngBytes || len > kMaxClipboardImageBytes)
        return false;
    static constexpr uint8_t kPngMagic[8] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A
    };
    for (size_t i = 0; i < 8; i++) {
        if (data[i] != kPngMagic[i])
            return false;
    }
    return true;
}

inline uint64_t
ComputeHash(const uint8_t *data, size_t len) {
    if (!data || len == 0)
        return 0;
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= 1099511628211ULL;
    }
    return h == 0 ? 1 : h;
}

} // namespace ClipboardImageUtils

#endif // CLIPBOARD_IMAGE_UTILS_H
