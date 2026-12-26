#ifndef AUDIO_CAPTURE_H
#define AUDIO_CAPTURE_H

#include <BufferConsumer.h>
#include <Locker.h>
#include <MediaEventLooper.h>
#include <MediaNode.h>
#include <MediaRoster.h>
#include <vector>

#include "AudioFramer.h"
#include "OpusEncoder.h"

class NetworkServer;

// Haiku Media Kit BBufferConsumer that taps system audio, frames it into
// 20ms 48kHz stereo Opus packets, and broadcasts them over WebSocket.
class AudioCaptureNode : public BBufferConsumer, public BMediaEventLooper {
public:
    explicit AudioCaptureNode(NetworkServer *networkServer);
    virtual ~AudioCaptureNode();

    status_t StartCapture();
    void StopCapture();
    void SetEnabled(bool enabled);
    bool IsEnabled() const { return fEnabled; }
    bool IsActive() const { return fConnected && fOpus.IsInitialized(); }

    // BMediaNode
    virtual BMediaAddOn *AddOn(int32 *internalId) const override;
    virtual void NodeRegistered() override;

    // BMediaEventLooper
    virtual void HandleEvent(const media_timed_event *event,
                             bigtime_t lateness, bool realTimeEvent = false) override;

    // BBufferConsumer
    virtual status_t AcceptFormat(const media_destination &dest, media_format *format) override;
    virtual status_t GetNextInput(int32 *cookie, media_input *outInput) override;
    virtual void DisposeInputCookie(int32 cookie) override;
    virtual void BufferReceived(BBuffer *buffer) override;
    virtual void ProducerDataStatus(const media_destination &forWhom, int32 status,
                                    bigtime_t atPerformanceTime) override;
    virtual status_t GetLatencyFor(const media_destination &forWhom, bigtime_t *outLatency,
                                   media_node_id *outTimesource) override;
    virtual status_t Connected(const media_source &producer, const media_destination &where,
                               const media_format &withFormat, media_input *outInput) override;
    virtual void Disconnected(const media_source &producer, const media_destination &where) override;
    virtual status_t FormatChanged(const media_source &producer, const media_destination &consumer,
                                   int32 changeTag, const media_format &format) override;

private:
    struct SavedMuteParam {
        int32 id;
        int32 value;
    };

    struct SavedGainParam {
        int32 id;
        std::vector<float> values;
    };

    void _EncodeAndBroadcast(const float *pcm, size_t frames);
    void _SetHostOutputMuted(bool mute);

    NetworkServer *fNetworkServer;
    OpusAudioEncoder fOpus;
    AudioRingAccumulator fAccumulator;
    BLocker fAudioLock;

    media_input fInput;
    media_output fProducerOutput;
    media_node fProducerNode;
    bool fRegistered;
    bool fConnected;
    volatile bool fEnabled;

    bool fHostOutputMuted;
    media_node fMutedOutputNode;
    std::vector<SavedMuteParam> fSavedMutes;
    std::vector<SavedGainParam> fSavedGains;
};

#endif // AUDIO_CAPTURE_H
