#ifndef CLIPBOARD_IMAGE_UTILS_H
#define CLIPBOARD_IMAGE_UTILS_H

#include <cstddef>
#include <cstdint>

namespace ClipboardImageUtils {

static constexpr size_t kMaxClipboardImageBytes = 8U * 1024U * 1024U; // 8 MiB
static constexpr size_t kMinPngBytes = 24U;
static constexpr uint32_t kMaxPngDimension = 8192U;
static constexpr uint64_t kMaxPngPixels = 32ULL * 1024ULL * 1024ULL; // 32 MP decompression bomb cap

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

    // Verify IHDR chunk header (bytes 8..15: length=13, type="IHDR")
    uint32_t ihdrLen = (static_cast<uint32_t>(data[8]) << 24)
                     | (static_cast<uint32_t>(data[9]) << 16)
                     | (static_cast<uint32_t>(data[10]) << 8)
                     | static_cast<uint32_t>(data[11]);
    if (ihdrLen != 13U || data[12] != 'I' || data[13] != 'H'
        || data[14] != 'D' || data[15] != 'R') {
        return false;
    }

    uint32_t width = (static_cast<uint32_t>(data[16]) << 24)
                   | (static_cast<uint32_t>(data[17]) << 16)
                   | (static_cast<uint32_t>(data[18]) << 8)
                   | static_cast<uint32_t>(data[19]);
    uint32_t height = (static_cast<uint32_t>(data[20]) << 24)
                    | (static_cast<uint32_t>(data[21]) << 16)
                    | (static_cast<uint32_t>(data[22]) << 8)
                    | static_cast<uint32_t>(data[23]);

    if (width == 0 || height == 0 || width > kMaxPngDimension || height > kMaxPngDimension)
        return false;
    if (static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > kMaxPngPixels)
        return false;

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
