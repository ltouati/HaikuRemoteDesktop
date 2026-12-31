#include <Application.h>
#include <OS.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <atomic>
#include <Notification.h>

#include "ScreenCapture.h"
#include "VideoEncoder.h"
#include "NetworkServer.h"
#include "InputDriverManager.h"
#include "NetworkUtils.h"
#include "InputValidation.h"
#include "KmsCropUtils.h"
#include <Screen.h>
#include <Clipboard.h>
#include <Bitmap.h>
#include <DataIO.h>
#include <TranslationUtils.h>
#include <Deskbar.h>
#include <Roster.h>
#include <ifaddrs.h>
#include <arpa/inet.h>
#include "Settings.h"
#include "FrameOptimizer.h"
#include "AudioCapture.h"
#include "DeskbarTrayView.h"

#define APP_SIGNATURE "application/x-vnd.Haiku-ScreenCaster"
#define AREA_NAME "screen_capture_shm"
#define RING_BUFFER_SIZE (16 * 1024 * 1024)

#define MSG_SETTINGS_CHANGED 'stch'
#define MSG_KMS_RESIZE 'krsz'

static volatile sig_atomic_t gShutdownRequested = 0;

class ScreenApp : public BApplication {
public:
    ScreenApp() : BApplication(APP_SIGNATURE) {
        fNetworkThread = -1;
        fCaptureThread = -1;
        fTerminating.store(false);
        fNetworkStopping.store(false);
        fCapturing.store(false);
        fScreenCapture = new ScreenCapture();
        fVideoEncoder = new VideoEncoder();
        fNetworkServer = nullptr;
        fAudioCapture = nullptr;
        fInputManager = new InputDriverManager();
        fSettings = new Settings();
        fCurrentCodec = "h264";
        fTargetFps = 30;
        fFrameWaitTime.store(33333); // ~30 FPS
        fForceNextKeyframe = 0;
        fCaptureIdleSleeping = 0;
        fInputActive = 0;
        fLastKmsRestartTime = 0;
        fKmsRestartCount = 0;
        fCaptureSem = create_sem(0, "CaptureSignal");
    }

    ~ScreenApp() {
        if (fScreenCapture) {
            delete fScreenCapture;
        }
        if (fVideoEncoder) {
            delete fVideoEncoder;
        }
        if (fAudioCapture) {
            fAudioCapture->StopCapture();
            fAudioCapture->Release();
            fAudioCapture = nullptr;
        }
        if (fNetworkServer) {
            delete fNetworkServer;
        }
        if (fInputManager) {
            delete fInputManager;
        }
        if (fSettings) {
            delete fSettings;
        }
        delete_sem(fCaptureSem);
    }

    virtual void ReadyToRun() {
        status_t err = _InitResources();
        if (err < B_OK) {
            fprintf(stderr, "Failed to initialize resources: %s\n", strerror(err));
            Quit();
            return;
        }


        fSettings->Load();

        // 1. Install Driver & Restart Input Server
#ifndef RELEASE_MODE
        fInputManager->InstallDriver();

        // Wait for Input Server to come up? InstallDriver snoozes 1s.
        snooze(1000000);
#endif

        // 2. Start Network Server
        // Retry finding port loop? Input Server might take a moment to create the port.
        port_id inputPort = -1;
        for (int i = 0; i < 20 && !fTerminating; i++) {
            inputPort = find_port("virtual_mouse_input");
            if (inputPort >= 0) break;
            printf("Waiting for virtual_mouse_input port... (%d/20)\n", i + 1);
            snooze(500000);
        }
        if (fTerminating) return;

        if (inputPort < B_OK) {
            fprintf(stderr, "Warning: VirtualMouse input port not found after install.\n");
        }

        fNetworkServer = new NetworkServer(inputPort);
        fNetworkServer->SetPasswordHash(fSettings->PasswordHash());
        if (fNetworkServer->Start(fSettings->Port(), fSettings->SSLCertPath(), fSettings->SSLKeyPath()) < B_OK) {
            fprintf(stderr, "Failed to bind to port 8443\n");
            Quit();
            return;
        } else {
             BNotification notification(B_INFORMATION_NOTIFICATION);
             notification.SetGroup("Remote Desktop");
             notification.SetTitle("Remote Desktop");
             BString content;
             content.SetToFormat("Server started.\nListening on port %d", fSettings->Port());
             notification.SetContent(content);
             notification.Send();
        }

        fNetworkServer->SetTarget(BMessenger(this));
        fNetworkServer->SetCaptureWakeState(fCaptureSem, &fCaptureIdleSleeping, &fInputActive);
        
        fNetworkThread = spawn_thread(_NetworkLoopSync, "Network Server",
                                      B_NORMAL_PRIORITY, this);

        if (fNetworkThread < B_OK) {
            fprintf(stderr, "Failed to spawn network thread\n");
            Quit();
            return;
        }

        resume_thread(fNetworkThread);


        // Waiting for client...
        _InstallDeskbarTray();
        printf("Screen Capture Server Running on 0.0.0.0:%d (Waiting for client)\n", fSettings->Port());
    }

    virtual void MessageReceived(BMessage *msg) {
        switch (msg->what) {
            case MSG_CLIENTS_CONNECTED:
                if (fCapturing) {
                    printf("Additional Client Connected: Forcing Keyframe\n");
                    atomic_set(&fForceNextKeyframe, 1);
                    release_sem(fCaptureSem);
                } else {
                    printf("Client Connected: Starting Capture\n");
                    _StartCapture();
                }
                break;
            case MSG_KMS_RESIZE:
                if (fCapturing.load()) {
                    bigtime_t now = system_time();
                    if (now - fLastKmsRestartTime < 5000000) {
                        fKmsRestartCount++;
                    } else {
                        fKmsRestartCount = 1;
                    }
                    fLastKmsRestartTime = now;
                    if (fKmsRestartCount > 5) {
                        fprintf(stderr, "KMS Resize: too many consecutive restarts, stopping capture\n");
                        _StopCapture();
                        break;
                    }
                    printf("KMS Resize / Encoder Recovery: Restarting Capture (%d/5)\n", fKmsRestartCount);
                    _StartCapture();
                }
                break;
            case MSG_NO_CLIENTS:
                printf("No Clients: Stopping Capture\n");
                if (fAudioCapture) {
                    fAudioCapture->SetEnabled(false);
                }
                _StopCapture();
                break;
            case MSG_UPDATE_BITRATE: {
                int32 bitrate;
                if (msg->FindInt32("bitrate", &bitrate) == B_OK) {
                    if (fVideoEncoder) fVideoEncoder->SetBitrate(bitrate);
                }
                break;
            }
            case MSG_UPDATE_QUALITY: {
                int32 bitrate = 0;
                if (msg->FindInt32("bitrate", &bitrate) == B_OK && bitrate > 0) {
                    if (fVideoEncoder) fVideoEncoder->SetBitrate(bitrate);
                }
                bool reqKf = false;
                if (msg->FindBool("request_keyframe", &reqKf) == B_OK && reqKf && fCapturing) {
                    atomic_set(&fForceNextKeyframe, 1);
                    release_sem(fCaptureSem);
                }
                break;
            }
            case MSG_CHANGE_RESOLUTION: {
                int32 width, height;
                if (msg->FindInt32("width", &width) == B_OK &&
                    msg->FindInt32("height", &height) == B_OK) {
                    _ChangeResolution(width, height);
                }
                break;
            }
            case MSG_CHANGE_CODEC: {
                BString codec;
                if (msg->FindString("codec", &codec) == B_OK) {
                    _ChangeCodec(codec.String());
                }
                break;
            }
            case MSG_CLIPBOARD_EVENT: {
                const void *imgData = nullptr;
                ssize_t imgLen = 0;
                if (msg->FindData("image_png", B_MIME_TYPE, &imgData, &imgLen) == B_OK
                    && imgData && imgLen > 0) {
                    _HandleClipboardImage(imgData, (size_t)imgLen);
                    break;
                }
                const char *text;
                if (msg->FindString("text", &text) == B_OK) {
                    _HandleClipboard(text);
                }
                break;
            }
            case MSG_WAKE_CAPTURE:
                release_sem(fCaptureSem);
                break;
            case MSG_CHANGE_FPS: {
                int32 fps;
                if (msg->FindInt32("fps", &fps) == B_OK) {
                    _ChangeFps(fps);
                }
                break;
            }
            case MSG_SETTINGS_CHANGED:
                _RestartServer();
                break;
            case MSG_TOGGLE_AUDIO: {
                bool enabled = false;
                if (msg->FindBool("enabled", &enabled) == B_OK) {
                    _SetAudioEnabled(enabled);
                }
                break;
            }
            case MSG_QUERY_STATUS: {
                BMessage reply(B_REPLY);
                int32 clients = fNetworkServer ? fNetworkServer->GetWebSocketClientCount() : 0;
                reply.AddInt32("clients", clients);
                reply.AddInt32("port", fSettings ? (int32)fSettings->Port() : 8443);
                reply.AddString("url", _BuildLanUrl());
                reply.AddString("codec", fCurrentCodec.String());
                msg->SendReply(&reply);
                break;
            }
            default:
                BApplication::MessageReceived(msg);
        }
    }

    virtual bool QuitRequested() {
        fTerminating.store(true);
        fNetworkStopping.store(true);
        _RemoveDeskbarTray();
        if (fAudioCapture) {
            fAudioCapture->StopCapture();
            fAudioCapture->Release();
            fAudioCapture = nullptr;
        }
        if (fNetworkServer) {
            fNetworkServer->RequestStop();
        }

        // Stop capture first so no thread is calling Broadcast() or Capture()
        // while we tear down NetworkServer and ScreenCapture.
        _StopCapture();

        if (fNetworkServer) {
            fNetworkServer->Stop();
        }

        status_t exitValue;
        if (fNetworkThread > 0) {
            wait_for_thread(fNetworkThread, &exitValue);
            fNetworkThread = -1;
        }

        if (fScreenCapture) {
            if (fScreenCapture->Lock()) {
                fScreenCapture->Quit();
            }
            fScreenCapture = nullptr;
        }

        // Uninstall Driver (Optional? Or keep it for next time)
#ifndef RELEASE_MODE
        fInputManager->UninstallDriver();
#endif

        _Cleanup();
        return true;
    }

    void _RestartServer() {
        printf("Restarting Server with new settings...\n");

        _StopCapture();

        if (fAudioCapture) {
            fAudioCapture->StopCapture();
            fAudioCapture->Release();
            fAudioCapture = nullptr;
        }
        if (fNetworkServer) {
            fNetworkStopping.store(true);
            fNetworkServer->RequestStop();
            fNetworkServer->Stop();
            if (fNetworkThread > 0) {
                status_t exitVal;
                wait_for_thread(fNetworkThread, &exitVal);
                fNetworkThread = -1;
            }
            delete fNetworkServer;
            fNetworkServer = nullptr;
        }
        fNetworkStopping.store(false);

        // Reload settings in case they changed on disk
        fSettings->Load();

        // Re-init Network Server
        port_id inputPort = find_port("virtual_mouse_input");
        if (inputPort < 0) {
             fprintf(stderr, "VirtualMouse port lost?\n");
             // Retry or fail?
        }

        fNetworkServer = new NetworkServer(inputPort);
        fNetworkServer->SetPasswordHash(fSettings->PasswordHash());
        status_t status = fNetworkServer->Start(fSettings->Port(), fSettings->SSLCertPath(), fSettings->SSLKeyPath());
        if (status != B_OK) {
            fprintf(stderr, "Failed to restart network server: %s\n", strerror(status));
             // Show alert?
        } else {
             fNetworkServer->SetTarget(BMessenger(this));
             fNetworkServer->SetCaptureWakeState(fCaptureSem, &fCaptureIdleSleeping, &fInputActive);
             fNetworkThread = spawn_thread(_NetworkLoopSync, "Network Server", B_NORMAL_PRIORITY, this);
             if (fNetworkThread >= B_OK) {
                 resume_thread(fNetworkThread);
             } else {
                 fprintf(stderr, "Failed to spawn network thread on restart\n");
                 fNetworkThread = -1;
             }
             BNotification notification(B_INFORMATION_NOTIFICATION);
             notification.SetGroup("Remote Desktop");
             notification.SetTitle("Remote Desktop");
             BString content;
             content.SetToFormat("Server restarted.\nListening on port %d", fSettings->Port());
             notification.SetContent(content);
             notification.Send();
        }
    }

private:
    thread_id fNetworkThread;
    thread_id fCaptureThread;

    std::atomic<bool> fTerminating;
    std::atomic<bool> fNetworkStopping;
    std::atomic<bool> fCapturing;

    ScreenCapture *fScreenCapture;
    VideoEncoder *fVideoEncoder;
    NetworkServer *fNetworkServer;
    AudioCaptureNode *fAudioCapture;
    InputDriverManager *fInputManager;
    Settings *fSettings;
    BString fCurrentCodec;
    int32 fTargetFps;
    std::atomic<bigtime_t> fFrameWaitTime;

    int fFrameCount;
    int32 fForceNextKeyframe;
    int32 fCaptureIdleSleeping;
    int32 fInputActive;
    bigtime_t fLastKmsRestartTime;
    int32 fKmsRestartCount;
    AdaptiveFramePacer fFramePacer;
    sem_id fCaptureSem;

    static status_t _NetworkLoopSync(void *data) {
        return ((ScreenApp *) data)->_NetworkLoop();
    }

    static status_t _CaptureLoopSync(void *data) {
        return ((ScreenApp *) data)->_CaptureLoop();
    }

	status_t _InitResources() {
		return B_OK;
	}

    status_t _NetworkLoop() {
        while (!fTerminating.load() && !fNetworkStopping.load() && fNetworkServer) {
            if (gShutdownRequested) {
                gShutdownRequested = 0;
                PostMessage(B_QUIT_REQUESTED);
                break;
            }
            fNetworkServer->ProcessEvents();
        }
        return B_OK;
    }

    BString _BuildInitConfig(const NormalizedRect &contentRect) const {
        uint32_t hwMask = fVideoEncoder->GetVenusCodecMask();
        BString hwCodecs("[");
        bool firstHw = true;
        auto appendCodec = [&](uint32_t bit, const char *name) {
            if ((hwMask & (1U << bit)) != 0) {
                if (!firstHw) hwCodecs << ",";
                hwCodecs << "\"" << name << "\"";
                firstHw = false;
            }
        };
        appendCodec(1, "h264");
        appendCodec(2, "hevc");
        appendCodec(3, "vp9");
        appendCodec(4, "av1");
        hwCodecs << "]";

        int32 encW = fVideoEncoder->EncodedWidth();
        int32 encH = fVideoEncoder->EncodedHeight();
        if (encW <= 0) encW = fScreenCapture->Width();
        if (encH <= 0) encH = fScreenCapture->Height();

        BString config;
        config << "{\"type\": \"init\", \"width\": " << encW
                << ", \"height\": " << encH
                << ", \"codec\": \"" << fVideoEncoder->GetCodecName() << "\""
                << ", \"backend\": \"" << fVideoEncoder->GetBackendName() << "\""
                << ", \"kmsCapture\": " << (fVideoEncoder->UsesKmsCapture() ? "true" : "false")
                << ", \"hwCodecs\": " << hwCodecs;
        if (!contentRect.IsFullFrame()) {
            char rectBuf[160];
            snprintf(rectBuf, sizeof(rectBuf),
                     ", \"contentRect\": {\"x\": %.6f, \"y\": %.6f, \"w\": %.6f, \"h\": %.6f}",
                     contentRect.x, contentRect.y, contentRect.w, contentRect.h);
            config << rectBuf;
        }
        config << "}";
        return config;
    }

    void _StartCapture() {
        _StopCapture();

        if (!fNetworkServer) return;

        if (fScreenCapture->Init() != B_OK) {
            fprintf(stderr, "Failed to init ScreenCapture\n");
            return;
        }

        fNetworkServer->SetScreenCapture(fScreenCapture);

        int32 bitrate = fNetworkServer ? fNetworkServer->GetBitrate() : 2000;
        if (fVideoEncoder->Init(fScreenCapture->Width(), fScreenCapture->Height(),
                                bitrate, fCurrentCodec.String(), fTargetFps) != B_OK) {
            fprintf(stderr, "Failed to init VideoEncoder for '%s', falling back to h264\n",
                    fCurrentCodec.String());
            fCurrentCodec = "h264";
            if (fVideoEncoder->Init(fScreenCapture->Width(), fScreenCapture->Height(),
                                    bitrate, "h264", fTargetFps) != B_OK) {
                fprintf(stderr, "Failed to init h264, falling back to vp8\n");
                fCurrentCodec = "vp8";
                if (fVideoEncoder->Init(fScreenCapture->Width(), fScreenCapture->Height(),
                                        bitrate, "vp8", fTargetFps) != B_OK) {
                    fprintf(stderr, "Failed to init VideoEncoder\n");
                    return;
                }
            }
        }

        fFrameCount = 0;
        atomic_set(&fForceNextKeyframe, 1);

        // Send Init Config to Client BEFORE starting capture thread so frames never precede init
        NormalizedRect fullRect = {0.0, 0.0, 1.0, 1.0};
        BString config = _BuildInitConfig(fullRect);

        uint8 headerBuf[16];
        size_t headerLen = NetworkUtils::MakeWebSocketHeader(config.Length(), headerBuf, 0x01); // 0x01 = Text

        fNetworkServer->Broadcast(headerBuf, headerLen, config.String(), config.Length());
        fNetworkServer->SetWelcomeMessage(config.String(), config.Length());

        fCapturing.store(true);
        fCaptureThread = spawn_thread(_CaptureLoopSync, "Screen Capture",
                                      B_DISPLAY_PRIORITY, this);

        if (fCaptureThread >= B_OK) resume_thread(fCaptureThread);
        else fCapturing.store(false);
    }

    void _StopCapture() {
        fCapturing = false;
        release_sem(fCaptureSem);
        if (fCaptureThread > 0) {
            status_t exitVal;
            wait_for_thread(fCaptureThread, &exitVal);
            fCaptureThread = -1;
        }
        if (fScreenCapture)
            fScreenCapture->Stop();
    }

    status_t _CaptureLoop() {
        fFramePacer.Reset();
        atomic_set(&fCaptureIdleSleeping, 0);
        atomic_set(&fInputActive, 0);
        bigtime_t nextFrameTime = system_time();
        bool lastFrameChanged = true;
        bool kmsContentRectResolved = false;

        while (fCapturing && !fTerminating) {
            if (atomic_get_and_set(&fInputActive, 0) != 0) {
                fFramePacer.OnInputActivity();
                lastFrameChanged = true;
            }

            const bigtime_t targetWait = (bigtime_t)fFramePacer.NextWaitUs(
                lastFrameChanged, (int64_t)fFrameWaitTime.load());

            // Absolute Timing Loop: Sleep only the remainder of the frame budget
            bigtime_t now = system_time();
            bigtime_t waitTime = nextFrameTime - now;

            if (waitTime < 0) {
                // If extremely late (e.g. paused/lag spike > 100ms), reset schedule
                if (waitTime < -100000) nextFrameTime = now;
                waitTime = 0;
            } else if (waitTime > targetWait) {
                waitTime = targetWait;
                nextFrameTime = now + waitTime;
            }

            if (fFramePacer.IsIdleBackedOff() && waitTime > 0) {
                atomic_set(&fCaptureIdleSleeping, 1);
                if (atomic_get(&fInputActive) != 0) {
                    atomic_set(&fCaptureIdleSleeping, 0);
                    waitTime = 0;
                }
            }
            status_t semStatus = acquire_sem_etc(fCaptureSem, 1, B_RELATIVE_TIMEOUT, waitTime);
            atomic_set(&fCaptureIdleSleeping, 0);
            if (!fCapturing.load() || fTerminating.load())
                break;

            if (semStatus == B_OK && atomic_get_and_set(&fInputActive, 0) != 0) {
                // Woken early by mouse/keyboard input during idle backoff
                fFramePacer.OnInputActivity();
                nextFrameTime = system_time() + fFrameWaitTime.load();
            } else {
                // Advance schedule for next frame
                nextFrameTime += targetWait;
            }

            int64 pts = fFrameCount++;

            const uint8 *frameBits = nullptr;
            int32 frameStride = 0;
            const bool kmsCapture = fVideoEncoder->UsesKmsCapture();

            if (!kmsCapture) {
                if (fScreenCapture->Capture(false) != B_OK) {
                    snooze(10000);
                    continue;
                }

                if (!fScreenCapture->IsConnected()) {
                    snooze(10000);
                    continue;
                }

                frameBits = fScreenCapture->GetScreenBits();
                frameStride = (int32)fScreenCapture->GetRowBytes();
            }

            bool forceKeyframe = (atomic_get_and_set(&fForceNextKeyframe, 0) != 0);

            status_t encStatus = fVideoEncoder->Encode(frameBits, frameStride, pts, forceKeyframe);
            if (encStatus != B_OK) {
                if (fVideoEncoder->UsesVenus()) {
                    fprintf(stderr, "Venus encode error, triggering recovery...\n");
                    PostMessage(MSG_KMS_RESIZE);
                    break;
                }
                snooze(10000);
                continue;
            }

            int32 newW = 0, newH = 0;
            if (fVideoEncoder->HasPendingResize(&newW, &newH)) {
                printf("KMS source resized to %" B_PRId32 "x%" B_PRId32 ", restarting encoder\n", newW, newH);
                PostMessage(MSG_KMS_RESIZE);
                break;
            }

            if (kmsCapture && !kmsContentRectResolved) {
                int32 actualW = fVideoEncoder->KmsActualWidth();
                int32 actualH = fVideoEncoder->KmsActualHeight();
                if (actualW > 0 && actualH > 0) {
                    kmsContentRectResolved = true;
                    NormalizedRect rect = ComputeKmsContentRect(
                        fScreenCapture->Width(), fScreenCapture->Height(),
                        actualW, actualH);
                    if (!rect.IsFullFrame()) {
                        printf("KMS aspect mismatch (BScreen %" B_PRId32 "x%" B_PRId32
                               " vs scanout %" B_PRId32 "x%" B_PRId32
                               "): cropping contentRect=(%.4f, %.4f, %.4f, %.4f)\n",
                               fScreenCapture->Width(), fScreenCapture->Height(),
                               actualW, actualH, rect.x, rect.y, rect.w, rect.h);
                        fflush(stdout);

                        BString welcome = _BuildInitConfig(rect);
                        fNetworkServer->SetWelcomeMessage(welcome.String(), welcome.Length());

                        char rectMsg[192];
                        int rectLen = snprintf(rectMsg, sizeof(rectMsg),
                            "{\"type\": \"content_rect\", \"x\": %.6f, \"y\": %.6f, \"w\": %.6f, \"h\": %.6f}",
                            rect.x, rect.y, rect.w, rect.h);
                        if (rectLen > 0 && (size_t)rectLen < sizeof(rectMsg)) {
                            uint8 rectHdr[16];
                            size_t rectHdrLen = NetworkUtils::MakeWebSocketHeader(
                                (size_t)rectLen, rectHdr, 0x01);
                            fNetworkServer->Broadcast(rectHdr, rectHdrLen, rectMsg, (size_t)rectLen);
                        }
                    }
                }
            }

            if (fVideoEncoder->LastFrameUnchanged()) {
                lastFrameChanged = false;
                continue;
            }

            lastFrameChanged = true;

            vpx_codec_iter_t iter = nullptr;
            const vpx_codec_cx_pkt_t *pkt = nullptr;

            while ((pkt = fVideoEncoder->GetNextPacket(&iter)) != nullptr) {
                if (pkt->kind == VPX_CODEC_CX_FRAME_PKT) {
                    bool isKey = (pkt->data.frame.flags & VPX_FRAME_IS_KEY);

                    // Construct Payload: [Meta(1)] + [Frame(N)] + [Magic(4)]
                    size_t frameSz = pkt->data.frame.sz;
                    size_t payloadSz = 1 + frameSz + 4;

                    // Construct WebSocket Header
                    uint8 headerBuf[16];
                    size_t headerLen = NetworkUtils::MakeWebSocketHeader(payloadSz, headerBuf, 0x02); // Binary

                    // Prepare Data Chunks (Scatter/Gather)
                    uint8 metaByte = isKey ? 0x01 : 0x00;
                    static const uint8 magicBytes[] = {0xDE, 0xAD, 0xBE, 0xEF};

                    struct iovec vec[4];

                    // 1. WebSocket Frame Header
                    vec[0].iov_base = headerBuf;
                    vec[0].iov_len = headerLen;

                    // 2. Meta
                    vec[1].iov_base = &metaByte;
                    vec[1].iov_len = 1;

                    // 3. Video Frame (Zero Copy from Encoder output)
                    vec[2].iov_base = pkt->data.frame.buf;
                    vec[2].iov_len = frameSz;

                    // 4. Magic
                    vec[3].iov_base = (void *) magicBytes;
                    vec[3].iov_len = 4;

                    // Broadcast (non-blocking enqueue; mark keyframes as critical)
                    fNetworkServer->Broadcast(vec, 4, isKey);
                }
            }
        }
        return B_OK;
    }

    void _ChangeResolution(int32 width, int32 height) {
        if (!InputValidation::IsValidResolution(width, height)) {
            fprintf(stderr, "Ignoring out-of-range resolution request: %ldx%ld\n",
                    (long)width, (long)height);
            return;
        }
        printf("Resolution Change Requested: %ldx%ld\n", (long)width, (long)height);

        BScreen screen(B_MAIN_SCREEN_ID);
        if (!screen.IsValid()) {
            fprintf(stderr, "BScreen is invalid\n");
            return;
        }

        display_mode *modeList = nullptr;
        display_mode targetMode;
        display_mode currentMode;

        screen.GetMode(&currentMode);

        uint32 count = 0;
        if (screen.GetModeList(&modeList, &count) != B_OK || !modeList) {
            fprintf(stderr, "Failed to get mode list\n");
            return;
        }

        // Find closest mode using 64-bit arithmetic to avoid signed overflow
        int64 bestDiff = INT64_MAX;
        int32 bestIndex = -1;

        for (uint32 i = 0; i < count; i++) {
            int64 w = modeList[i].virtual_width;
            int64 h = modeList[i].virtual_height;

            if (w == width && h == height) {
                bestIndex = (int32)i;
                break;
            }

            int64 diff = llabs(w - (int64)width) + llabs(h - (int64)height);
            if (diff < bestDiff) {
                bestDiff = diff;
                bestIndex = (int32)i;
            }
        }

        if (bestIndex >= 0) {
            targetMode = modeList[bestIndex];
        }

        free(modeList);

        if (bestIndex >= 0) {
            printf("Switching to closest mode: %dx%d\n",
                   targetMode.virtual_width, targetMode.virtual_height);

            if (targetMode.virtual_width == currentMode.virtual_width &&
                targetMode.virtual_height == currentMode.virtual_height) {
                printf("Already in requested mode.\n");
                return;
            }

            // Stop Capture First
            bool wasCapturing = fCapturing;
            if (wasCapturing) _StopCapture();

            screen.SetMode(&targetMode);

            // Give it a moment to settle
            snooze(200000);

            if (wasCapturing) _StartCapture();
        } else {
            fprintf(stderr, "No suitable mode found\n");
        }
    }

    void _ChangeCodec(const char *codec) {
        printf("Codec Change Requested: %s\n", codec);
        if (fCurrentCodec == codec) return;
        fCurrentCodec = codec;
        // Restart Capture
        bool wasCapturing = fCapturing;
        if (wasCapturing) _StopCapture();
        if (wasCapturing) _StartCapture();
        // If not capturing, it will be used next start
    }

    void _ChangeFps(int32 fps) {
        if (fps < 1) fps = 1;
        if (fps > 120) fps = 120;
        
        fTargetFps = fps;
        fFrameWaitTime.store(1000000 / fps); // microseconds per frame
        if (fVideoEncoder)
            fVideoEncoder->SetFps(fps);
        
        printf("FPS Changed to %ld (WaitTime: %lld us)\n",
               (long)fTargetFps, (long long)fFrameWaitTime.load());
    }

    void _SetAudioEnabled(bool enabled) {
        if (!fNetworkServer) return;
        if (!enabled) {
            if (fAudioCapture) {
                fAudioCapture->SetEnabled(false);
            }
            return;
        }
        if (!fAudioCapture) {
            fAudioCapture = new AudioCaptureNode(fNetworkServer);
        }
        if (fAudioCapture->StartCapture() == B_OK) {
            fAudioCapture->SetEnabled(true);
        } else {
            fprintf(stderr, "AudioCapture: failed to start system audio capture\n");
        }
    }

    void _InstallDeskbarTray() {
        BDeskbar deskbar;
        if (!deskbar.IsRunning()) return;
        if (deskbar.HasItem(kDeskbarTrayItemName)) return;
        app_info info;
        if (be_app && be_app->GetAppInfo(&info) == B_OK) {
            status_t err = deskbar.AddItem(&info.ref);
            if (err != B_OK) {
                fprintf(stderr, "Deskbar: AddItem failed (%s)\n", strerror(err));
            }
        }
    }

    void _RemoveDeskbarTray() {
        BDeskbar deskbar;
        if (deskbar.IsRunning() && deskbar.HasItem(kDeskbarTrayItemName)) {
            deskbar.RemoveItem(kDeskbarTrayItemName);
        }
    }

    BString _BuildLanUrl() const {
        BString ip("127.0.0.1");
        struct ifaddrs *ifaddr = nullptr;
        if (getifaddrs(&ifaddr) == 0 && ifaddr) {
            for (struct ifaddrs *ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
                if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET)
                    continue;
                auto *sin = reinterpret_cast<struct sockaddr_in *>(ifa->ifa_addr);
                char buf[INET_ADDRSTRLEN];
                if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
                    if (strncmp(buf, "127.", 4) != 0 && strncmp(buf, "0.", 2) != 0) {
                        ip = buf;
                        break;
                    }
                }
            }
            freeifaddrs(ifaddr);
        }
        BString url;
        url.SetToFormat("https://%s:%u", ip.String(), fSettings ? fSettings->Port() : 8443);
        return url;
    }

    void _Cleanup() {
    }

    void _HandleClipboardImage(const void *pngData, size_t pngLen) {
        if (!pngData || pngLen == 0) return;

        BClipboard clipboard("system");
        if (clipboard.Lock()) {
            clipboard.Clear();
            BMessage *clipMsg = clipboard.Data();
            if (clipMsg) {
                clipMsg->AddData("image/png", B_MIME_TYPE, pngData, pngLen);

                // Also decode into archived BBitmap for Haiku apps that read image/x-be-bitmap
                BMemoryIO memIo(pngData, pngLen);
                BBitmap *bmp = BTranslationUtils::GetBitmap(&memIo);
                if (bmp && bmp->InitCheck() == B_OK) {
                    BMessage bmpArchive;
                    if (bmp->Archive(&bmpArchive) == B_OK) {
                        clipMsg->AddMessage("image/x-be-bitmap", &bmpArchive);
                    }
                }
                delete bmp;

                status_t res = clipboard.Commit();
                printf("[Server] Clipboard PNG updated (%zu bytes, commit=%s)\n",
                       pngLen, strerror(res));
            }
            clipboard.Unlock();
        }
    }

    void _HandleClipboard(const char *text) {
        if (!text) return;
        const size_t textLen = strlen(text);
        if (textLen == 0 || textLen > 1024U * 1024U) return;

        BClipboard clipboard("system");
        if (clipboard.Lock()) {
            clipboard.Clear();
            BMessage *clipMsg = clipboard.Data();
            if (clipMsg) {
                clipMsg->AddData("text/plain", B_MIME_TYPE, text, textLen);
                status_t res = clipboard.Commit();
                printf("[Server] Clipboard text updated (%zu bytes, commit=%s)\n",
                       textLen, strerror(res));
            }
            clipboard.Unlock();
        }
    }
};

void signal_handler(int sig) {
    (void)sig;
    gShutdownRequested = 1;
}

int main() {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    rename_thread(find_thread(nullptr), "Screen Server");
    ScreenApp app;
    app.Run();
    return 0;
}