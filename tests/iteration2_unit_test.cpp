// Unit tests for Iteration 2: AudioRingAccumulator, resampling, silence gate, and wire framing
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../src/UserlandServer/AudioFramer.h"

static void testStereo48kChunking() {
    AudioRingAccumulator acc;
    int framesEmitted = 0;
    std::vector<float> lastFrame;

    // Feed 3 chunks of 512 stereo frames = 1536 frames -> should emit 1 full 960-frame packet (576 leftover)
    std::vector<float> chunk(512 * 2, 0.25f);
    for (int i = 0; i < 3; i++) {
        acc.PushFloat32(chunk.data(), 512, 2, 48000, [&](const float *pcm, size_t frames) {
            assert(frames == AudioRingAccumulator::kOpusFrameSamples);
            framesEmitted++;
            lastFrame.assign(pcm, pcm + frames * 2);
        });
    }
    assert(framesEmitted == 1);
    assert(lastFrame.size() == 960 * 2);
    assert(std::fabs(lastFrame[0] - 0.25f) < 1e-5f);

    // Feed 1 more chunk of 512 -> 576 + 512 = 1088 -> emits 2nd frame (128 leftover)
    acc.PushFloat32(chunk.data(), 512, 2, 48000, [&](const float *, size_t frames) {
        assert(frames == 960);
        framesEmitted++;
    });
    assert(framesEmitted == 2);
    printf("[PASS] testStereo48kChunking\n");
}

static void testMonoAndInt16AndResample() {
    AudioRingAccumulator acc;
    int framesEmitted = 0;

    // 44100 Hz mono int16 (1 second = 44100 samples) -> resampled to 48000 Hz stereo -> ~50 frames of 960
    std::vector<int16_t> mono(44100);
    for (size_t i = 0; i < mono.size(); i++) {
        mono[i] = static_cast<int16_t>(16384.0 * std::sin(2.0 * 3.14159265 * 440.0 * i / 44100.0));
    }

    bool stereoBalanced = true;
    acc.PushInt16(mono.data(), mono.size(), 1, 44100, [&](const float *pcm, size_t frames) {
        assert(frames == 960);
        for (size_t i = 0; i < frames; i++) {
            if (std::fabs(pcm[i * 2] - pcm[i * 2 + 1]) > 1e-5f) {
                stereoBalanced = false;
            }
        }
        framesEmitted++;
    });

    assert(stereoBalanced);
    assert(framesEmitted >= 48 && framesEmitted <= 51);
    printf("[PASS] testMonoAndInt16AndResample (%d frames)\n", framesEmitted);
}

static void testSilenceGate() {
    AudioRingAccumulator acc;
    std::vector<float> quiet(960 * 2, 0.0f);
    int emitted = 0;

    // First kSilenceHangoverFrames silent frames still emit (clean tail), then gate suppresses silence
    for (int i = 0; i < 40; i++) {
        acc.PushFloat32(quiet.data(), 960, 2, 48000, [&](const float *, size_t) {
            emitted++;
        });
    }
    assert(emitted == AudioRingAccumulator::kSilenceHangoverFrames);

    // Non-silent audio wakes immediately
    std::vector<float> loud(960 * 2, 0.2f);
    acc.PushFloat32(loud.data(), 960, 2, 48000, [&](const float *, size_t) {
        emitted++;
    });
    assert(emitted == AudioRingAccumulator::kSilenceHangoverFrames + 1);
    printf("[PASS] testSilenceGate\n");
}

static void testAudioWireMagic() {
    assert(kAudioPacketTypeByte == 0x02);
    assert(kAudioMagicBytes[0] == 0xA0 && kAudioMagicBytes[1] == 0xD1
           && kAudioMagicBytes[2] == 0x0F && kAudioMagicBytes[3] == 0xF0);
    // Must not collide with video magic 0xDE 0xAD 0xBE 0xEF
    assert(kAudioMagicBytes[0] != 0xDE);
    printf("[PASS] testAudioWireMagic\n");
}

int main() {
    testStereo48kChunking();
    testMonoAndInt16AndResample();
    testSilenceGate();
    testAudioWireMagic();
    return 0;
}
