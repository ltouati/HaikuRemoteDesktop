// Unit tests for Iteration 3: Bidirectional PNG clipboard validation, sizing, and dedup hashing
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "../src/UserlandServer/ClipboardImageUtils.h"

static void testValidPngDetection() {
    // Minimal valid PNG header + 16 payload bytes (24 bytes total)
    std::vector<uint8_t> valid = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01
    };
    assert(ClipboardImageUtils::IsValidPng(valid.data(), valid.size()) == true);

    // Wrong magic (JPEG)
    std::vector<uint8_t> jpeg(32, 0);
    jpeg[0] = 0xFF; jpeg[1] = 0xD8; jpeg[2] = 0xFF;
    assert(ClipboardImageUtils::IsValidPng(jpeg.data(), jpeg.size()) == false);

    // Too short
    assert(ClipboardImageUtils::IsValidPng(valid.data(), 8) == false);
    assert(ClipboardImageUtils::IsValidPng(nullptr, 100) == false);

    // Exceeds 8 MiB safety cap
    assert(ClipboardImageUtils::IsValidPng(valid.data(),
           ClipboardImageUtils::kMaxClipboardImageBytes + 1) == false);

    printf("[PASS] testValidPngDetection\n");
}

static void testClipboardHashDedup() {
    std::vector<uint8_t> a = {0x89, 0x50, 0x4E, 0x47, 1, 2, 3, 4};
    std::vector<uint8_t> b = {0x89, 0x50, 0x4E, 0x47, 1, 2, 3, 5};

    uint64_t ha1 = ClipboardImageUtils::ComputeHash(a.data(), a.size());
    uint64_t ha2 = ClipboardImageUtils::ComputeHash(a.data(), a.size());
    uint64_t hb  = ClipboardImageUtils::ComputeHash(b.data(), b.size());

    assert(ha1 != 0);
    assert(ha1 == ha2);
    assert(ha1 != hb);
    assert(ClipboardImageUtils::ComputeHash(nullptr, 0) == 0);

    printf("[PASS] testClipboardHashDedup\n");
}

int main() {
    testValidPngDetection();
    testClipboardHashDedup();
    return 0;
}
