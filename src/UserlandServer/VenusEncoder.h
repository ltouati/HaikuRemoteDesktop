/*
 * VenusEncoder.h
 * Dynamic Reverse-Venus VA-API hardware encoder backend (dlopen'd
 * libvenus_transport.so). Supports Mode-B zero-readback KMS scanout capture
 * and BAR4 SHM input encoding with automatic fallback when Venus is absent.
 */
#ifndef VENUS_ENCODER_H
#define VENUS_ENCODER_H

#include <SupportDefs.h>
#include <stddef.h>
#include <stdint.h>

struct venus_client;
struct venus_blob;

enum VenusEncodeResult {
    VENUS_ENC_PACKET_READY = 0,
    VENUS_ENC_UNCHANGED    = 1,
    VENUS_ENC_NEED_MORE    = 2,
    VENUS_ENC_RESIZE       = 3,
    VENUS_ENC_ERROR        = -1
};

class VenusEncoder {
public:
    VenusEncoder();
    ~VenusEncoder();

    // Attempts to connect to Reverse-Venus and open a hardware encode session
    // for the given codec ("h264", "vp9", "av1", "hevc").
    // Returns B_OK on success, or an error status if Venus or the codec is
    // unavailable (caller should fall back to software encoding).
    status_t Init(int width, int height, int32 bitrateKbps, int32 fps,
                  const char *codec, uint32_t kmsOutputId = 0);

    void Shutdown();

    // Encodes either from KMS scanout (when UsesKmsCapture() is true; rgbBits
    // and stride may be nullptr/0) or from host BGRA32 rgbBits via BAR4 SHM.
    // On VENUS_ENC_PACKET_READY, *outData points directly into the BAR4 output
    // blob (valid until the next Encode() or Shutdown() call).
    VenusEncodeResult Encode(const uint8 *rgbBits, int32 stride, int64 pts,
                             bool forceKeyframe, const uint8 **outData,
                             size_t *outSize, bool *outIsKey);

    void SetBitrate(int32 kbps);
    void SetFps(int32 fps);

    bool IsInitialized() const { return fInitialized; }
    bool UsesKmsCapture() const { return fUsesKmsCapture; }
    bool IsHardwareActive() const { return fHwActive; }
    const char *BackendLabel() const { return fBackendLabel; }
    const char *DriverName() const { return fDriverName; }
    uint32_t SupportedCodecMask() const { return fCodecMask; }

    int32 Width() const { return fWidth; }
    int32 Height() const { return fHeight; }
    int32 EncWidth() const { return fEncWidth; }
    int32 EncHeight() const { return fEncHeight; }
    int32 ActualWidth() const { return fActualWidth; }
    int32 ActualHeight() const { return fActualHeight; }

    // Lightweight check for whether Venus VA-API encode is available and which
    // codecs it supports (VENUS_VIDEO_CODEC_BIT bitmask).
    static bool ProbeAvailable(uint32_t *outCodecMask, bool *outHasKmsCapture,
                               char *outDriver = nullptr, size_t driverCap = 0);

private:
    bool _EnsureInputBlob(size_t neededBytes);
    bool _EnsureOutputBlob(size_t neededBytes);
    void _SendReconfig();

    struct venus_client *fClient;
    uint32_t fCtxId;
    uint32_t fSessionId;
    struct venus_blob *fInputBlob;
    struct venus_blob *fOutputBlob;

    bool fInitialized;
    bool fUsesKmsCapture;
    bool fHwActive;

    int32 fWidth;
    int32 fHeight;
    int32 fEncWidth;
    int32 fEncHeight;
    int32 fActualWidth;
    int32 fActualHeight;
    int32 fBitrateKbps;
    int32 fFps;
    uint32_t fCodecId;
    uint32_t fCodecMask;
    uint32_t fKmsOutputId;
    uint64_t fLastKmsFrameSeq;

    char fBackendLabel[24];
    char fDriverName[48];
};

#endif // VENUS_ENCODER_H
