#ifndef INPUT_VALIDATION_H
#define INPUT_VALIDATION_H

#include <cmath>
#include <cstdint>
#include <cstring>

namespace InputValidation {

inline float
ClampUnitCoord(float v, float fallback) {
    if (!std::isfinite(v))
        return fallback;
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

inline float
ClampWheelDelta(float v) {
    if (!std::isfinite(v))
        return 0.0f;
    if (v < -100.0f) return -100.0f;
    if (v > 100.0f) return 100.0f;
    return v;
}

inline bool
IsValidResolution(int32_t w, int32_t h) {
    return w >= 320 && w <= 7680 && h >= 240 && h <= 4320;
}

inline uint32_t
SanitizeUnicodeScalar(uint32_t cp) {
    if (cp > 0x10FFFFU)
        return 0;
    if (cp >= 0xD800U && cp <= 0xDFFFU)
        return 0;
    return cp;
}

inline bool
IsAllowedCodec(const char *codec) {
    if (!codec || codec[0] == '\0')
        return false;
    return strcmp(codec, "h264") == 0
        || strcmp(codec, "hevc") == 0
        || strcmp(codec, "vp8") == 0
        || strcmp(codec, "vp9") == 0
        || strcmp(codec, "av1") == 0;
}

} // namespace InputValidation

#endif // INPUT_VALIDATION_H
