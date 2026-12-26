#ifndef AUDIO_FRAMER_H
#define AUDIO_FRAMER_H

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

static constexpr uint8_t kAudioPacketTypeByte = 0x02;
static constexpr uint8_t kAudioMagicBytes[4] = {0xA0, 0xD1, 0x0F, 0xF0};

// Accumulates arbitrary Media Kit PCM chunks (float32 or int16, mono or stereo,
// any sample rate) into exact 20ms 48kHz stereo float32 frames (960 samples/ch)
// for Opus encoding, with a lightweight digital-silence gate.
class AudioRingAccumulator {
public:
    static constexpr int32_t kTargetSampleRate = 48000;
    static constexpr size_t kOpusFrameSamples = 960; // 20ms @ 48kHz
    static constexpr size_t kChannels = 2;
    static constexpr size_t kOpusFrameFloats = kOpusFrameSamples * kChannels;
    static constexpr int kSilenceHangoverFrames = 15; // 300ms tail before gating

    AudioRingAccumulator()
        : fResamplePhase(0.0),
          fPrevL(0.0f),
          fPrevR(0.0f),
          fHasPrev(false),
          fSilentFrames(0) {
        fBuf.reserve(kOpusFrameFloats * 4);
    }

    void Reset() {
        fBuf.clear();
        fResamplePhase = 0.0;
        fPrevL = 0.0f;
        fPrevR = 0.0f;
        fHasPrev = false;
        fSilentFrames = 0;
    }

    template <typename EmitFn>
    void PushFloat32(const float *samples, size_t frameCount, int channels,
                     int sampleRate, EmitFn &&onFrame) {
        if (!samples || frameCount == 0 || channels <= 0 || sampleRate <= 0)
            return;

        if (sampleRate == kTargetSampleRate) {
            for (size_t i = 0; i < frameCount; i++) {
                float l = samples[i * static_cast<size_t>(channels)];
                float r = (channels >= 2)
                    ? samples[i * static_cast<size_t>(channels) + 1]
                    : l;
                _PushStereoSample(l, r, onFrame);
            }
            return;
        }

        // Linear resampling from sampleRate -> 48000 Hz
        const double step = static_cast<double>(sampleRate) / static_cast<double>(kTargetSampleRate);
        for (size_t i = 0; i < frameCount; i++) {
            float curL = samples[i * static_cast<size_t>(channels)];
            float curR = (channels >= 2)
                ? samples[i * static_cast<size_t>(channels) + 1]
                : curL;

            if (!fHasPrev) {
                fPrevL = curL;
                fPrevR = curR;
                fHasPrev = true;
            }

            while (fResamplePhase < 1.0) {
                float t = static_cast<float>(fResamplePhase);
                float outL = fPrevL + (curL - fPrevL) * t;
                float outR = fPrevR + (curR - fPrevR) * t;
                _PushStereoSample(outL, outR, onFrame);
                fResamplePhase += step;
            }
            fResamplePhase -= 1.0;
            fPrevL = curL;
            fPrevR = curR;
        }
    }

    template <typename EmitFn>
    void PushInt16(const int16_t *samples, size_t frameCount, int channels,
                   int sampleRate, EmitFn &&onFrame) {
        if (!samples || frameCount == 0 || channels <= 0 || sampleRate <= 0)
            return;

        constexpr float kScale = 1.0f / 32768.0f;
        std::vector<float> tmp(frameCount * static_cast<size_t>(channels));
        for (size_t i = 0; i < tmp.size(); i++) {
            tmp[i] = static_cast<float>(samples[i]) * kScale;
        }
        PushFloat32(tmp.data(), frameCount, channels, sampleRate, onFrame);
    }

    template <typename EmitFn>
    void PushInt32(const int32_t *samples, size_t frameCount, int channels,
                   int sampleRate, EmitFn &&onFrame) {
        if (!samples || frameCount == 0 || channels <= 0 || sampleRate <= 0)
            return;

        constexpr float kScale = 1.0f / 2147483648.0f;
        std::vector<float> tmp(frameCount * static_cast<size_t>(channels));
        for (size_t i = 0; i < tmp.size(); i++) {
            tmp[i] = static_cast<float>(samples[i]) * kScale;
        }
        PushFloat32(tmp.data(), frameCount, channels, sampleRate, onFrame);
    }

private:
    template <typename EmitFn>
    void _PushStereoSample(float l, float r, EmitFn &&onFrame) {
        fBuf.push_back(l);
        fBuf.push_back(r);
        if (fBuf.size() >= kOpusFrameFloats) {
            if (_ShouldEmit(fBuf.data(), kOpusFrameFloats)) {
                onFrame(fBuf.data(), kOpusFrameSamples);
            }
            fBuf.erase(fBuf.begin(), fBuf.begin() + static_cast<std::ptrdiff_t>(kOpusFrameFloats));
        }
    }

    bool _ShouldEmit(const float *pcm, size_t count) {
        float peak = 0.0f;
        for (size_t i = 0; i < count; i++) {
            float a = std::fabs(pcm[i]);
            if (a > peak) peak = a;
        }
        if (peak < 1e-5f) {
            if (fSilentFrames >= kSilenceHangoverFrames) {
                return false;
            }
            fSilentFrames++;
            return true;
        }
        fSilentFrames = 0;
        return true;
    }

    std::vector<float> fBuf;
    double fResamplePhase;
    float fPrevL;
    float fPrevR;
    bool fHasPrev;
    int fSilentFrames;
};

#endif // AUDIO_FRAMER_H
