// Unit tests for FrameChangeDetector and AdaptiveFramePacer (Host CPU optimization)
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../src/UserlandServer/FrameOptimizer.h"

static void testFrameChangeDetector() {
    FrameChangeDetector det;
    const int32_t w = 64, h = 32, stride = 64 * 4 + 16; // padded stride
    std::vector<uint8_t> frame(static_cast<size_t>(stride) * h, 0x11);

    // First frame is always treated as changed
    assert(det.HasChangedAndUpdate(frame.data(), w, h, stride, false) == true);

    // Identical second frame -> unchanged (skip YUV + encode!)
    assert(det.HasChangedAndUpdate(frame.data(), w, h, stride, false) == false);

    // Padding bytes outside active width*4 should NOT trigger false positives
    frame[w * 4 + 3] = 0xFF;
    assert(det.HasChangedAndUpdate(frame.data(), w, h, stride, false) == false);

    // Force update (e.g. forced keyframe) always returns true
    assert(det.HasChangedAndUpdate(frame.data(), w, h, stride, true) == true);
    assert(det.HasChangedAndUpdate(frame.data(), w, h, stride, false) == false);

    // Single pixel change on last row -> detected as changed, then unchanged again
    frame[static_cast<size_t>(h - 1) * stride + (w - 1) * 4] = 0x99;
    assert(det.HasChangedAndUpdate(frame.data(), w, h, stride, false) == true);
    assert(det.HasChangedAndUpdate(frame.data(), w, h, stride, false) == false);

    // Resolution change -> detected as changed
    std::vector<uint8_t> smaller(32 * 16 * 4, 0x11);
    assert(det.HasChangedAndUpdate(smaller.data(), 32, 16, 32 * 4, false) == true);
    assert(det.HasChangedAndUpdate(smaller.data(), 32, 16, 32 * 4, false) == false);

    // Reset forces next frame to be treated as changed
    det.Reset();
    assert(det.HasChangedAndUpdate(smaller.data(), 32, 16, 32 * 4, false) == true);

    printf("[PASS] testFrameChangeDetector\n");
}

static void testAdaptiveFramePacer() {
    AdaptiveFramePacer pacer;
    const int64_t base30 = 33333; // 30 FPS

    // Active frames stay at base interval
    assert(pacer.NextWaitUs(true, base30) == base30);
    assert(pacer.NextWaitUs(true, base30) == base30);
    assert(pacer.IsIdleBackedOff() == false);

    // After enough consecutive unchanged frames, backs off smoothly to 250ms (4 FPS)
    int64_t wait = base30;
    for (int i = 0; i < 60; i++) {
        wait = pacer.NextWaitUs(false, base30);
    }
    assert(wait == 250000);
    assert(pacer.IsIdleBackedOff() == true);

    // Input activity immediately snaps back to full base FPS
    pacer.OnInputActivity();
    assert(pacer.IsIdleBackedOff() == false);
    assert(pacer.NextWaitUs(false, base30) == base30);

    // If user configured slow FPS (e.g. 2 FPS = 500ms), never go faster than base
    pacer.Reset();
    const int64_t base2 = 500000;
    for (int i = 0; i < 30; i++) {
        wait = pacer.NextWaitUs(false, base2);
        assert(wait >= base2);
    }

    printf("[PASS] testAdaptiveFramePacer\n");
}

int main() {
    testFrameChangeDetector();
    testAdaptiveFramePacer();
    return 0;
}
