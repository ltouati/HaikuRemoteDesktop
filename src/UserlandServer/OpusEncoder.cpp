#include "OpusEncoder.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

namespace {

constexpr int kOpusApplicationRestrictedLowdelay = 2051;
constexpr int kOpusSetBitrateRequest = 4002;
constexpr int kOpusSetComplexityRequest = 4010;
constexpr int kOpusSetSignalRequest = 4024;
constexpr int kOpusSignalAuto = -1000;

struct OpusApi {
    void *dl;
    OpusEncoderOpaque *(*encoder_create)(int32_t Fs, int channels, int application, int *error);
    void (*encoder_destroy)(OpusEncoderOpaque *st);
    int32_t (*encode_float)(OpusEncoderOpaque *st, const float *pcm, int frame_size,
                            unsigned char *data, int32_t max_data_bytes);
    int (*encoder_ctl)(OpusEncoderOpaque *st, int request, ...);
    bool ready;
};

static const OpusApi &
GetOpusApi() {
    static OpusApi api = []() {
        OpusApi a;
        memset(&a, 0, sizeof(a));
        a.dl = dlopen("/boot/system/lib/libopus.so.0", RTLD_LAZY | RTLD_LOCAL);
        if (!a.dl)
            a.dl = dlopen("libopus.so.0", RTLD_LAZY | RTLD_LOCAL);
        if (!a.dl)
            return a;

        *(void **)(&a.encoder_create) = dlsym(a.dl, "opus_encoder_create");
        *(void **)(&a.encoder_destroy) = dlsym(a.dl, "opus_encoder_destroy");
        *(void **)(&a.encode_float) = dlsym(a.dl, "opus_encode_float");
        *(void **)(&a.encoder_ctl) = dlsym(a.dl, "opus_encoder_ctl");

        a.ready = (a.encoder_create != nullptr && a.encoder_destroy != nullptr
                   && a.encode_float != nullptr);
        if (!a.ready) {
            dlclose(a.dl);
            a.dl = nullptr;
        }
        return a;
    }();
    return api;
}

} // namespace

OpusAudioEncoder::OpusAudioEncoder()
    : fEncoder(nullptr),
      fSampleRate(48000),
      fChannels(2) {
}

OpusAudioEncoder::~OpusAudioEncoder() {
    Shutdown();
}

status_t
OpusAudioEncoder::Init(int32 sampleRate, int32 channels, int32 bitrateBps) {
    Shutdown();

    const OpusApi &api = GetOpusApi();
    if (!api.ready) {
        fprintf(stderr, "OpusAudioEncoder: libopus.so.0 not available\n");
        return B_UNSUPPORTED;
    }

    int err = 0;
    fEncoder = api.encoder_create(sampleRate, channels, kOpusApplicationRestrictedLowdelay, &err);
    if (!fEncoder || err != 0) {
        fprintf(stderr, "OpusAudioEncoder: opus_encoder_create failed (err=%d)\n", err);
        fEncoder = nullptr;
        return B_ERROR;
    }

    if (api.encoder_ctl) {
        api.encoder_ctl(fEncoder, kOpusSetBitrateRequest, (int32_t)bitrateBps);
        api.encoder_ctl(fEncoder, kOpusSetComplexityRequest, (int32_t)5);
        api.encoder_ctl(fEncoder, kOpusSetSignalRequest, (int32_t)kOpusSignalAuto);
    }

    fSampleRate = sampleRate;
    fChannels = channels;
    printf("OpusAudioEncoder: active (%ld Hz, %ld ch, %ld bps)\n",
           (long)sampleRate, (long)channels, (long)bitrateBps);
    fflush(stdout);
    return B_OK;
}

void
OpusAudioEncoder::Shutdown() {
    if (fEncoder) {
        const OpusApi &api = GetOpusApi();
        if (api.ready && api.encoder_destroy) {
            api.encoder_destroy(fEncoder);
        }
        fEncoder = nullptr;
    }
}

int32
OpusAudioEncoder::EncodeFloat(const float *pcm, int32 frameSamples, uint8 *outBuf, size_t outCap) {
    if (!fEncoder || !pcm || !outBuf || outCap == 0 || frameSamples <= 0 || outCap > INT32_MAX)
        return -1;
    const OpusApi &api = GetOpusApi();
    if (!api.ready)
        return -1;
    return api.encode_float(fEncoder, pcm, frameSamples, outBuf, (int32_t)outCap);
}
