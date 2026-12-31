/*
 * VideoEncoder.h
 * Encapsulates Reverse-Venus HW Encoder, x264, and libvpx (VP8/VP9) + AVX2 YUV420
 */
#ifndef VIDEO_ENCODER_H
#define VIDEO_ENCODER_H

#include <vpx/vpx_encoder.h>
#include <vpx/vp8cx.h>
#include <smmintrin.h> // SSE4.1
#include <immintrin.h> // AVX / AVX2
#include <String.h>
#include <x264.h>

#include "VenusEncoder.h"
#include "FrameOptimizer.h"

class VideoEncoder {
public:
    VideoEncoder();
    ~VideoEncoder();

    status_t Init(const int width, const int height, int32 bitrateKbps = 2000,
                  const char *codec = "h264", int32 fps = 30);

    // Encodes raw RGB bits (or KMS scanout directly when UsesKmsCapture() is true).
    // Use GetNextPacket loop after calling Encode.
    status_t Encode(const uint8 *bits, int32 stride, int64 pts, const bool forceKeyframe);

    const vpx_codec_cx_pkt_t *GetNextPacket(vpx_codec_iter_t *iter);

    void SetBitrate(int32 kbps);
    void SetFps(int32 fps);

    const char *GetCodecName() const;
    const char *GetBackendName() const;

    bool UsesVenus() const { return fUseVenus; }
    bool UsesKmsCapture() const { return fUseVenus && fVenusEncoder.UsesKmsCapture(); }
    bool LastFrameUnchanged() const { return fLastFrameUnchanged; }
    bool HasPendingResize(int32 *outWidth, int32 *outHeight) const;
    int32 EncodedWidth() const { return fUseVenus ? fVenusEncoder.EncWidth() : fEncWidth; }
    int32 EncodedHeight() const { return fUseVenus ? fVenusEncoder.EncHeight() : fEncHeight; }
    int32 KmsActualWidth() const { return UsesKmsCapture() ? fVenusEncoder.ActualWidth() : 0; }
    int32 KmsActualHeight() const { return UsesKmsCapture() ? fVenusEncoder.ActualHeight() : 0; }
    uint32_t GetVenusCodecMask() const { return fVenusEncoder.SupportedCodecMask(); }

    // H.264 Specific
    bool GetExtraData(uint8 **data, size_t *size);

private:
    void _Cleanup();
    void _ApplyPendingReconfig();

    // Unified BGRA32 -> I420 converter (runtime AVX2 dispatch with scalar fallback)
    static void _RGBToYUV420Planes(const uint8 *rgb, int32 stride,
                                   uint8 *yPlane, int yStride,
                                   uint8 *uPlane, int uStride,
                                   uint8 *vPlane, int vStride,
                                   int width, int height);
    __attribute__((target("avx2")))
    static void _RGBToYUV420PlanesAVX2(const uint8 *rgb, int32 stride,
                                       uint8 *yPlane, int yStride,
                                       uint8 *uPlane, int uStride,
                                       uint8 *vPlane, int vStride,
                                       int width, int height);

    VenusEncoder fVenusEncoder;
    FrameChangeDetector fChangeDetector;
    bool fUseVenus;
    bool fLastFrameUnchanged;
    bool fPendingResize;
    int32 fPendingWidth;
    int32 fPendingHeight;

    vpx_codec_ctx_t fCodec;
    vpx_codec_enc_cfg_t fVpxCfg;
    vpx_image_t *fVpxImg;

    // H.264 Software State
    x264_t *fX264Codec;
    x264_param_t fX264Param;
    x264_picture_t fX264PicIn;
    x264_picture_t fX264PicOut;
    x264_nal_t *fNals;
    int fNalCount;
    int fCurrentNal;

    // Wrapper to return Venus / X264 data as VPX packet
    vpx_codec_cx_pkt_t fFakePkt;

    bool fInitialized;
    int32 fFps;
    int32 fEncWidth;
    int32 fEncHeight;
    int32 fPendingBitrateKbps;
    int32 fPendingFps;

    BString fCodecName;
};

#endif // VIDEO_ENCODER_H
