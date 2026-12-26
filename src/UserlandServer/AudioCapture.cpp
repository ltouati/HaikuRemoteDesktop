#include "AudioCapture.h"
#include "NetworkServer.h"
#include "NetworkUtils.h"

#include <Buffer.h>
#include <ParameterWeb.h>
#include <TimeSource.h>
#include <stdio.h>
#include <string.h>

AudioCaptureNode::AudioCaptureNode(NetworkServer *networkServer)
    : BMediaNode("DesktopSharingAudioCapture"),
      BBufferConsumer(B_MEDIA_RAW_AUDIO),
      BMediaEventLooper(),
      fNetworkServer(networkServer),
      fAudioLock("AudioCaptureLock"),
      fRegistered(false),
      fConnected(false),
      fEnabled(false),
      fHostOutputMuted(false) {
    memset(&fInput, 0, sizeof(fInput));
    memset(&fProducerOutput, 0, sizeof(fProducerOutput));
    fProducerNode = media_node::null;
    fMutedOutputNode = media_node::null;
}

AudioCaptureNode::~AudioCaptureNode() {
    StopCapture();
    Quit();
}

BMediaAddOn *
AudioCaptureNode::AddOn(int32 *internalId) const {
    if (internalId) *internalId = 0;
    return nullptr;
}

void
AudioCaptureNode::NodeRegistered() {
    SetPriority(B_REAL_TIME_PRIORITY);
    Run();

    fInput.node = Node();
    fInput.source = media_source::null;
    fInput.destination.port = ControlPort();
    fInput.destination.id = 0;
    fInput.format.type = B_MEDIA_RAW_AUDIO;
    fInput.format.u.raw_audio = media_raw_audio_format::wildcard;
    strlcpy(fInput.name, "Desktop Sharing Audio In", sizeof(fInput.name));
}

void
AudioCaptureNode::HandleEvent(const media_timed_event *event,
                              bigtime_t lateness, bool realTimeEvent) {
    (void)event;
    (void)lateness;
    (void)realTimeEvent;
}

status_t
AudioCaptureNode::AcceptFormat(const media_destination &dest, media_format *format) {
    if (dest != fInput.destination)
        return B_MEDIA_BAD_DESTINATION;
    if (!format)
        return B_BAD_VALUE;
    if (format->type != B_MEDIA_RAW_AUDIO && format->type != B_MEDIA_UNKNOWN_TYPE)
        return B_MEDIA_BAD_FORMAT;

    format->type = B_MEDIA_RAW_AUDIO;
    if (format->u.raw_audio.format == media_raw_audio_format::wildcard.format)
        format->u.raw_audio.format = media_raw_audio_format::B_AUDIO_FLOAT;
    if (format->u.raw_audio.format != media_raw_audio_format::B_AUDIO_FLOAT
        && format->u.raw_audio.format != media_raw_audio_format::B_AUDIO_SHORT
        && format->u.raw_audio.format != media_raw_audio_format::B_AUDIO_INT) {
        return B_MEDIA_BAD_FORMAT;
    }
    return B_OK;
}

status_t
AudioCaptureNode::GetNextInput(int32 *cookie, media_input *outInput) {
    if (!cookie || !outInput) return B_BAD_VALUE;
    if (*cookie != 0) return B_BAD_INDEX;
    *outInput = fInput;
    *cookie = 1;
    return B_OK;
}

void
AudioCaptureNode::DisposeInputCookie(int32 cookie) {
    (void)cookie;
}

status_t
AudioCaptureNode::Connected(const media_source &producer, const media_destination &where,
                            const media_format &withFormat, media_input *outInput) {
    if (where != fInput.destination)
        return B_MEDIA_BAD_DESTINATION;

    fAudioLock.Lock();
    fInput.source = producer;
    fInput.format = withFormat;
    fAccumulator.Reset();
    fConnected = true;
    if (outInput) *outInput = fInput;
    fAudioLock.Unlock();

    printf("AudioCapture: connected (%.0f Hz, %u ch, fmt=0x%x)\n",
           withFormat.u.raw_audio.frame_rate,
           withFormat.u.raw_audio.channel_count,
           withFormat.u.raw_audio.format);
    fflush(stdout);
    return B_OK;
}

void
AudioCaptureNode::Disconnected(const media_source &producer, const media_destination &where) {
    if (where != fInput.destination || producer != fInput.source)
        return;
    fAudioLock.Lock();
    fInput.source = media_source::null;
    fConnected = false;
    fAccumulator.Reset();
    fAudioLock.Unlock();
}

status_t
AudioCaptureNode::FormatChanged(const media_source &producer, const media_destination &consumer,
                                int32 changeTag, const media_format &format) {
    (void)producer;
    (void)changeTag;
    if (consumer != fInput.destination)
        return B_MEDIA_BAD_DESTINATION;
    fAudioLock.Lock();
    fInput.format = format;
    fAccumulator.Reset();
    fAudioLock.Unlock();
    return B_OK;
}

void
AudioCaptureNode::ProducerDataStatus(const media_destination &forWhom, int32 status,
                                     bigtime_t atPerformanceTime) {
    (void)forWhom;
    (void)status;
    (void)atPerformanceTime;
}

status_t
AudioCaptureNode::GetLatencyFor(const media_destination &forWhom, bigtime_t *outLatency,
                                media_node_id *outTimesource) {
    if (forWhom != fInput.destination)
        return B_MEDIA_BAD_DESTINATION;
    if (outLatency) *outLatency = 20000; // 20ms
    if (outTimesource) *outTimesource = TimeSource()->ID();
    return B_OK;
}

void
AudioCaptureNode::SetEnabled(bool enabled) {
    fEnabled = enabled;
    if (enabled) {
        fAudioLock.Lock();
        fAccumulator.Reset();
        fAudioLock.Unlock();
        _SetHostOutputMuted(true);
    } else {
        _SetHostOutputMuted(false);
    }
}

void
AudioCaptureNode::_SetHostOutputMuted(bool mute) {
    status_t err = B_OK;
    BMediaRoster *roster = BMediaRoster::Roster(&err);
    if (!roster || err != B_OK)
        return;

    if (mute) {
        if (fHostOutputMuted)
            return;

        fSavedMutes.clear();
        fSavedGains.clear();
        const bigtime_t now = system_time();

        // 1. Prefer hardware B_MUTE / B_GAIN controls on the physical audio output node
        media_node outNode = media_node::null;
        if (roster->GetAudioOutput(&outNode) == B_OK) {
            BParameterWeb *web = nullptr;
            if (roster->GetParameterWebFor(outNode, &web) == B_OK && web) {
                for (int32 i = 0; i < web->CountParameters(); i++) {
                    BParameter *param = web->ParameterAt(i);
                    if (!param || !param->Kind())
                        continue;
                    if (strcmp(param->Kind(), B_MUTE) == 0 && param->Type() == BParameter::B_DISCRETE_PARAMETER) {
                        int32 oldVal = 0;
                        size_t sz = sizeof(oldVal);
                        bigtime_t when = 0;
                        if (param->GetValue(&oldVal, &sz, &when) == B_OK) {
                            fSavedMutes.push_back({param->ID(), oldVal});
                            if (oldVal == 0) {
                                int32 muted = 1;
                                param->SetValue(&muted, sizeof(muted), now);
                            }
                        }
                    }
                }

                // 2. Fallback: if the hardware output exposes only B_GAIN controls, lower them to MinValue
                if (fSavedMutes.empty()) {
                    for (int32 i = 0; i < web->CountParameters(); i++) {
                        BParameter *param = web->ParameterAt(i);
                        if (!param || !param->Kind())
                            continue;
                        if ((strcmp(param->Kind(), B_GAIN) == 0 || strcmp(param->Kind(), B_MASTER_GAIN) == 0)
                            && param->Type() == BParameter::B_CONTINUOUS_PARAMETER) {
                            auto *cp = static_cast<BContinuousParameter *>(param);
                            int32 ch = cp->CountChannels();
                            if (ch <= 0 || ch > 16) ch = 2;
                            std::vector<float> oldVals((size_t)ch, 0.0f);
                            size_t sz = oldVals.size() * sizeof(float);
                            bigtime_t when = 0;
                            if (cp->GetValue(oldVals.data(), &sz, &when) == B_OK) {
                                fSavedGains.push_back({cp->ID(), oldVals});
                                std::vector<float> minVals((size_t)ch, cp->MinValue());
                                cp->SetValue(minVals.data(), minVals.size() * sizeof(float), now);
                            }
                        }
                    }
                }
                delete web;
            }
            if (!fSavedMutes.empty() || !fSavedGains.empty()) {
                fMutedOutputNode = outNode;
                fHostOutputMuted = true;
                printf("AudioCapture: muted host audio output (%zu mute, %zu gain controls)\n",
                       fSavedMutes.size(), fSavedGains.size());
                fflush(stdout);
                return;
            }
            roster->ReleaseNode(outNode);
        }

        // 3. Universal fallback: lower AudioMixer's primary output B_MASTER_GAIN
        //    (silences physical Output #0 without muting secondary AudioCaptureNode tap!).
        media_node mixerNode = media_node::null;
        if (roster->GetAudioMixer(&mixerNode) == B_OK) {
            BParameterWeb *mixerWeb = nullptr;
            if (roster->GetParameterWebFor(mixerNode, &mixerWeb) == B_OK && mixerWeb) {
                for (int32 i = 0; i < mixerWeb->CountParameters(); i++) {
                    BParameter *param = mixerWeb->ParameterAt(i);
                    if (!param || !param->Kind())
                        continue;
                    if (strcmp(param->Kind(), B_MASTER_GAIN) == 0
                        && param->Type() == BParameter::B_CONTINUOUS_PARAMETER) {
                        auto *cp = static_cast<BContinuousParameter *>(param);
                        int32 ch = cp->CountChannels();
                        if (ch <= 0 || ch > 16) ch = 1;
                        std::vector<float> oldVals((size_t)ch, 0.0f);
                        size_t sz = oldVals.size() * sizeof(float);
                        bigtime_t when = 0;
                        if (cp->GetValue(oldVals.data(), &sz, &when) == B_OK) {
                            fSavedGains.push_back({cp->ID(), oldVals});
                            std::vector<float> minVals((size_t)ch, cp->MinValue());
                            cp->SetValue(minVals.data(), minVals.size() * sizeof(float), now);
                        }
                    }
                }
                delete mixerWeb;
            }
            if (!fSavedGains.empty()) {
                fMutedOutputNode = mixerNode;
                fHostOutputMuted = true;
                printf("AudioCapture: muted host mixer master output (%zu gain controls)\n",
                       fSavedGains.size());
                fflush(stdout);
            } else {
                roster->ReleaseNode(mixerNode);
            }
        }
        return;
    }

    // Restore host audio output
    if (!fHostOutputMuted)
        return;

    BParameterWeb *web = nullptr;
    if (fMutedOutputNode != media_node::null
        && roster->GetParameterWebFor(fMutedOutputNode, &web) == B_OK && web) {
        const bigtime_t now = system_time();
        for (const auto &saved : fSavedMutes) {
            for (int32 i = 0; i < web->CountParameters(); i++) {
                BParameter *param = web->ParameterAt(i);
                if (param && param->ID() == saved.id) {
                    int32 val = saved.value;
                    param->SetValue(&val, sizeof(val), now);
                    break;
                }
            }
        }
        for (const auto &saved : fSavedGains) {
            for (int32 i = 0; i < web->CountParameters(); i++) {
                BParameter *param = web->ParameterAt(i);
                if (param && param->ID() == saved.id && !saved.values.empty()) {
                    param->SetValue(saved.values.data(),
                                    saved.values.size() * sizeof(float), now);
                    break;
                }
            }
        }
        delete web;
    }

    if (fMutedOutputNode != media_node::null) {
        roster->ReleaseNode(fMutedOutputNode);
        fMutedOutputNode = media_node::null;
    }
    fSavedMutes.clear();
    fSavedGains.clear();
    fHostOutputMuted = false;
    printf("AudioCapture: restored host audio output\n");
    fflush(stdout);
}

status_t
AudioCaptureNode::StartCapture() {
    if (fConnected)
        return B_OK;

    if (!fOpus.IsInitialized()) {
        status_t opusErr = fOpus.Init(48000, 2, 128000);
        if (opusErr != B_OK) {
            return opusErr;
        }
    }

    status_t err = B_OK;
    BMediaRoster *roster = BMediaRoster::Roster(&err);
    if (!roster || err != B_OK) {
        fprintf(stderr, "AudioCapture: BMediaRoster unavailable (%s)\n", strerror(err));
        return err != B_OK ? err : B_ERROR;
    }

    if (!fRegistered) {
        err = roster->RegisterNode(this);
        if (err != B_OK) {
            fprintf(stderr, "AudioCapture: RegisterNode failed (%s)\n", strerror(err));
            return err;
        }
        fRegistered = true;
    }

    // Prefer system Audio Mixer (captures system playback audio!) and fall back
    // to system Audio Input if the mixer has no free outputs.
    media_node producer = media_node::null;
    media_output outputs[8];
    int32 outputCount = 0;

    if (roster->GetAudioMixer(&producer) == B_OK) {
        err = roster->GetFreeOutputsFor(producer, outputs, 8, &outputCount, B_MEDIA_RAW_AUDIO);
        if (err != B_OK || outputCount <= 0) {
            roster->ReleaseNode(producer);
            producer = media_node::null;
            outputCount = 0;
        }
    }

    if (producer == media_node::null) {
        if (roster->GetAudioInput(&producer) == B_OK) {
            err = roster->GetFreeOutputsFor(producer, outputs, 8, &outputCount, B_MEDIA_RAW_AUDIO);
            if (err != B_OK || outputCount <= 0) {
                roster->ReleaseNode(producer);
                producer = media_node::null;
                outputCount = 0;
            }
        }
    }

    if (producer == media_node::null || outputCount <= 0) {
        fprintf(stderr, "AudioCapture: no free raw audio output on mixer or input\n");
        return B_ERROR;
    }

    media_node timeSource;
    if (roster->GetTimeSource(&timeSource) == B_OK) {
        roster->SetTimeSourceFor(Node().node, timeSource.node);
        roster->ReleaseNode(timeSource);
    }

    media_input freeInputs[4];
    int32 inputCount = 0;
    err = roster->GetFreeInputsFor(Node(), freeInputs, 4, &inputCount, B_MEDIA_RAW_AUDIO);
    if (err != B_OK || inputCount <= 0) {
        roster->ReleaseNode(producer);
        fprintf(stderr, "AudioCapture: GetFreeInputsFor failed (%s, count=%ld)\n",
                strerror(err), (long)inputCount);
        return err != B_OK ? err : B_ERROR;
    }

    media_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = B_MEDIA_RAW_AUDIO;
    fmt.u.raw_audio = media_raw_audio_format::wildcard;

    media_input connectedInput;
    media_output connectedOutput;
    err = roster->Connect(outputs[0].source, freeInputs[0].destination, &fmt,
                          &connectedOutput, &connectedInput);
    if (err != B_OK) {
        roster->ReleaseNode(producer);
        fprintf(stderr, "AudioCapture: Connect failed (%s)\n", strerror(err));
        return err;
    }

    fProducerNode = producer;
    fProducerOutput = connectedOutput;

    roster->StartNode(Node(), 0);
    return B_OK;
}

void
AudioCaptureNode::StopCapture() {
    fAudioLock.Lock();
    fEnabled = false;
    fNetworkServer = nullptr;
    fAudioLock.Unlock();

    _SetHostOutputMuted(false);

    status_t err = B_OK;
    BMediaRoster *roster = BMediaRoster::Roster(&err);
    if (roster && err == B_OK) {
        if (fConnected) {
            roster->StopNode(Node(), 0, true);
            roster->Disconnect(fProducerNode.node, fProducerOutput.source,
                               Node().node, fInput.destination);
            fConnected = false;
        }
        if (fProducerNode != media_node::null) {
            roster->ReleaseNode(fProducerNode);
            fProducerNode = media_node::null;
        }
        if (fRegistered) {
            roster->UnregisterNode(this);
            fRegistered = false;
        }
    }

    fAudioLock.Lock();
    fOpus.Shutdown();
    fAudioLock.Unlock();
}

void
AudioCaptureNode::BufferReceived(BBuffer *buffer) {
    if (!buffer) return;

    const size_t sizeUsed = buffer->SizeUsed();
    const void *data = buffer->Data();
    if (data && sizeUsed > 0) {
        fAudioLock.Lock();
        if (fEnabled && fNetworkServer && fOpus.IsInitialized()) {
            const media_raw_audio_format &fmt = fInput.format.u.raw_audio;
            int channels = (fmt.channel_count > 0 && fmt.channel_count <= 8)
                ? (int)fmt.channel_count : 2;
            int rate = (fmt.frame_rate >= 8000.0f && fmt.frame_rate <= 384000.0f)
                ? (int)fmt.frame_rate : 48000;

            if (fmt.format == media_raw_audio_format::B_AUDIO_FLOAT) {
                const size_t frames = sizeUsed / (sizeof(float) * (size_t)channels);
                fAccumulator.PushFloat32(static_cast<const float *>(data), frames, channels, rate,
                    [this](const float *pcm, size_t f) { _EncodeAndBroadcast(pcm, f); });
            } else if (fmt.format == media_raw_audio_format::B_AUDIO_SHORT) {
                const size_t frames = sizeUsed / (sizeof(int16_t) * (size_t)channels);
                fAccumulator.PushInt16(static_cast<const int16_t *>(data), frames, channels, rate,
                    [this](const float *pcm, size_t f) { _EncodeAndBroadcast(pcm, f); });
            } else if (fmt.format == media_raw_audio_format::B_AUDIO_INT) {
                const size_t frames = sizeUsed / (sizeof(int32_t) * (size_t)channels);
                fAccumulator.PushInt32(static_cast<const int32_t *>(data), frames, channels, rate,
                    [this](const float *pcm, size_t f) { _EncodeAndBroadcast(pcm, f); });
            }
        }
        fAudioLock.Unlock();
    }

    buffer->Recycle();
}

void
AudioCaptureNode::_EncodeAndBroadcast(const float *pcm, size_t frames) {
    if (!fNetworkServer || !fEnabled)
        return;

    uint8 opusBuf[1276];
    int32 encoded = fOpus.EncodeFloat(pcm, (int32)frames, opusBuf, sizeof(opusBuf));
    if (encoded <= 0)
        return;

    // Payload: [Type(1) = 0x02] + [Opus(N)] + [AudioMagic(4) = 0xA0 0xD1 0x0F 0xF0]
    const size_t payloadSz = 1 + (size_t)encoded + 4;
    uint8 headerBuf[16];
    size_t headerLen = NetworkUtils::MakeWebSocketHeader(payloadSz, headerBuf, 0x02);

    uint8 typeByte = kAudioPacketTypeByte;
    struct iovec vec[4];
    vec[0].iov_base = headerBuf;
    vec[0].iov_len = headerLen;
    vec[1].iov_base = &typeByte;
    vec[1].iov_len = 1;
    vec[2].iov_base = opusBuf;
    vec[2].iov_len = (size_t)encoded;
    vec[3].iov_base = (void *)kAudioMagicBytes;
    vec[3].iov_len = 4;

    fNetworkServer->Broadcast(vec, 4, false);
}
