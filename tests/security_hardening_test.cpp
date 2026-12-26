// TDD unit tests for P0/P1 security & stability hardening
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "../src/UserlandServer/ClipboardImageUtils.h"
#include "../src/UserlandServer/FileBrowserUtils.h"
#include "../src/UserlandServer/InputValidation.h"

static std::vector<uint8_t> makePngWithIhdr(uint32_t w, uint32_t h) {
    std::vector<uint8_t> buf = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, // PNG signature
        0x00, 0x00, 0x00, 0x0D,                         // IHDR length = 13
        'I',  'H',  'D',  'R',                          // IHDR type
        static_cast<uint8_t>((w >> 24) & 0xFF),
        static_cast<uint8_t>((w >> 16) & 0xFF),
        static_cast<uint8_t>((w >> 8) & 0xFF),
        static_cast<uint8_t>(w & 0xFF),
        static_cast<uint8_t>((h >> 24) & 0xFF),
        static_cast<uint8_t>((h >> 16) & 0xFF),
        static_cast<uint8_t>((h >> 8) & 0xFF),
        static_cast<uint8_t>(h & 0xFF),
        8, 6, 0, 0, 0                                   // bit depth, color, comp, filter, interlace
    };
    return buf;
}

static void testPngBombRejection() {
    auto ok = makePngWithIhdr(1920, 1080);
    assert(ClipboardImageUtils::IsValidPng(ok.data(), ok.size()) == true);

    // 0x0 dimensions rejected
    auto zero = makePngWithIhdr(0, 100);
    assert(ClipboardImageUtils::IsValidPng(zero.data(), zero.size()) == false);

    // >8192 dimension rejected (decompression bomb)
    auto hugeW = makePngWithIhdr(16384, 16384);
    assert(ClipboardImageUtils::IsValidPng(hugeW.data(), hugeW.size()) == false);

    // 8192x8192 = 67 MP > 32 MP cap rejected
    auto tooManyPx = makePngWithIhdr(8192, 8192);
    assert(ClipboardImageUtils::IsValidPng(tooManyPx.data(), tooManyPx.size()) == false);

    // Non-IHDR first chunk rejected
    auto badChunk = makePngWithIhdr(100, 100);
    badChunk[12] = 'X';
    assert(ClipboardImageUtils::IsValidPng(badChunk.data(), badChunk.size()) == false);

    printf("[PASS] testPngBombRejection\n");
}

static void testFileBrowserSensitiveBlocksAndStaticAllowlist() {
    std::string out;
    // Sensitive Haiku config/settings paths must be blocked even inside /boot/home
    assert(FileBrowserUtils::IsBlockedHomeSubpath("config") == true);
    assert(FileBrowserUtils::IsBlockedHomeSubpath("config/settings") == true);
    assert(FileBrowserUtils::IsBlockedHomeSubpath("config/settings/HaikuRemoteDesktop") == true);
    assert(FileBrowserUtils::IsBlockedHomeSubpath("config/settings/boot/launch") == true);
    assert(FileBrowserUtils::IsBlockedHomeSubpath("Desktop") == false);
    assert(FileBrowserUtils::IsBlockedHomeSubpath("Documents/configs") == false);

    // Static asset allowlist
    assert(FileBrowserUtils::IsAllowedStaticAsset("/index.html") == true);
    assert(FileBrowserUtils::IsAllowedStaticAsset("/style.css") == true);
    assert(FileBrowserUtils::IsAllowedStaticAsset("/messages.js") == true);
    assert(FileBrowserUtils::IsAllowedStaticAsset("/") == true);
    assert(FileBrowserUtils::IsAllowedStaticAsset("/protobuf.min.js") == true);
    assert(FileBrowserUtils::IsAllowedStaticAsset("/HaikuRemoteDesktop") == false);
    assert(FileBrowserUtils::IsAllowedStaticAsset("/server.key") == false);
    assert(FileBrowserUtils::IsAllowedStaticAsset("/../etc/passwd") == false);

    (void)out;
    printf("[PASS] testFileBrowserSensitiveBlocksAndStaticAllowlist\n");
}

static void testInputValidation() {
    // NaN / Inf mouse coordinates clamped cleanly
    float nan = std::numeric_limits<float>::quiet_NaN();
    float inf = std::numeric_limits<float>::infinity();
    assert(InputValidation::ClampUnitCoord(nan, 0.5f) == 0.5f);
    assert(InputValidation::ClampUnitCoord(inf, 0.5f) == 0.5f);
    assert(InputValidation::ClampUnitCoord(-0.5f, 0.5f) == 0.0f);
    assert(InputValidation::ClampUnitCoord(1.5f, 0.5f) == 1.0f);
    assert(InputValidation::ClampUnitCoord(0.25f, 0.5f) == 0.25f);

    // Wheel delta sanitization
    assert(InputValidation::ClampWheelDelta(nan) == 0.0f);
    assert(InputValidation::ClampWheelDelta(inf) == 0.0f);
    assert(InputValidation::ClampWheelDelta(500.0f) == 100.0f);
    assert(InputValidation::ClampWheelDelta(-500.0f) == -100.0f);

    // Resolution bounds
    assert(InputValidation::IsValidResolution(1920, 1080) == true);
    assert(InputValidation::IsValidResolution(0, 1080) == false);
    assert(InputValidation::IsValidResolution(-1, 1080) == false);
    assert(InputValidation::IsValidResolution(100000, 1080) == false);

    // Unicode scalar validation (reject surrogates and >0x10FFFF)
    assert(InputValidation::SanitizeUnicodeScalar('A') == 'A');
    assert(InputValidation::SanitizeUnicodeScalar(0x1F600) == 0x1F600);
    assert(InputValidation::SanitizeUnicodeScalar(0xD800) == 0);
    assert(InputValidation::SanitizeUnicodeScalar(0xDFFF) == 0);
    assert(InputValidation::SanitizeUnicodeScalar(0x110000) == 0);

    // Codec allowlist
    assert(InputValidation::IsAllowedCodec("h264") == true);
    assert(InputValidation::IsAllowedCodec("vp9") == true);
    assert(InputValidation::IsAllowedCodec("vp8") == true);
    assert(InputValidation::IsAllowedCodec("av1") == true);
    assert(InputValidation::IsAllowedCodec("hevc") == true);
    assert(InputValidation::IsAllowedCodec("bogus") == false);
    assert(InputValidation::IsAllowedCodec("") == false);

    printf("[PASS] testInputValidation\n");
}

int main() {
    testPngBombRejection();
    testFileBrowserSensitiveBlocksAndStaticAllowlist();
    testInputValidation();
    return 0;
}
