#ifndef OPUS_ENCODER_H
#define OPUS_ENCODER_H

#include <SupportDefs.h>
#include <stddef.h>
#include <stdint.h>

struct OpusEncoderOpaque;

// Dynamic dlopen("libopus.so.0") wrapper for 48kHz stereo low-delay Opus encoding.
class OpusAudioEncoder {
public:
    OpusAudioEncoder();
    ~OpusAudioEncoder();

    status_t Init(int32 sampleRate = 48000, int32 channels = 2, int32 bitrateBps = 128000);
    void Shutdown();

    bool IsInitialized() const { return fEncoder != nullptr; }

    // Encodes `frameSamples` per channel (e.g. 960 for 20ms @ 48kHz) interleaved float32 PCM.
    // Returns encoded byte length (>0) on success, or <=0 on error.
    int32 EncodeFloat(const float *pcm, int32 frameSamples, uint8 *outBuf, size_t outCap);

private:
    OpusEncoderOpaque *fEncoder;
    int32 fSampleRate;
    int32 fChannels;
};

#endif // OPUS_ENCODER_H
