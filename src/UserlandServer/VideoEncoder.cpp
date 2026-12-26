/*
 * VideoEncoder.cpp
 */
#include "VideoEncoder.h"
#include <OS.h>
#include <stdio.h>
#include <string.h>

// Attempt to include VP9 header
#if __has_include(<vpx/vp9cx.h>)
#include <vpx/vp9cx.h>
#else
extern "C" vpx_codec_iface_t *vpx_codec_vp9_cx(void);
#endif

VideoEncoder::VideoEncoder()
    : fUseVenus(false),
      fLastFrameUnchanged(false),
      fPendingResize(false),
      fPendingWidth(0),
      fPendingHeight(0),
      fVpxCfg(),
      fVpxImg(nullptr),
      fX264Codec(nullptr),
      fNals(nullptr),
      fNalCount(0),
      fCurrentNal(0),
      fInitialized(false),
      fFps(30),
      fEncWidth(0),
      fEncHeight(0),
      fPendingBitrateKbps(0),
      fPendingFps(0),
      fCodecName("h264") {
    memset(&fCodec, 0, sizeof(fCodec));
    memset(&fX264Param, 0, sizeof(fX264Param));
    memset(&fX264PicIn, 0, sizeof(fX264PicIn));
    memset(&fX264PicOut, 0, sizeof(fX264PicOut));
    memset(&fFakePkt, 0, sizeof(fFakePkt));
}

VideoEncoder::~VideoEncoder() {
    _Cleanup();
}

void
VideoEncoder::_Cleanup() {
    if (fUseVenus) {
        fVenusEncoder.Shutdown();
        fUseVenus = false;
    }
    if (fInitialized) {
        if (fX264Codec) {
            x264_encoder_close(fX264Codec);
            x264_picture_clean(&fX264PicIn);
            fX264Codec = nullptr;
        } else if (fVpxImg != nullptr || fCodec.iface != nullptr) {
            if (fCodec.iface != nullptr) {
                vpx_codec_destroy(&fCodec);
                memset(&fCodec, 0, sizeof(fCodec));
            }
            if (fVpxImg) {
                vpx_img_free(fVpxImg);
                fVpxImg = nullptr;
            }
        }
        fInitialized = false;
    }
    fCurrentNal = 0;
    fLastFrameUnchanged = false;
    fPendingResize = false;
    fPendingWidth = 0;
    fPendingHeight = 0;
    atomic_set(&fPendingBitrateKbps, 0);
    atomic_set(&fPendingFps, 0);
    fChangeDetector.Reset();
}

status_t
VideoEncoder::Init(const int width, const int height, int32 bitrateKbps,
                   const char *codec, int32 fps) {
    _Cleanup();

    if (fps < 1) fps = 30;
    if (fps > 120) fps = 120;
    fFps = fps;
    fEncWidth = width;
    fEncHeight = height;
    fCodecName = (codec && codec[0] != '\0') ? codec : "h264";

    // 1. Try Reverse-Venus VA-API hardware encoder first for supported codecs
    if (fCodecName == "h264" || fCodecName == "vp9"
        || fCodecName == "av1" || fCodecName == "hevc") {
        if (fVenusEncoder.Init(width, height, bitrateKbps, fFps, fCodecName.String()) == B_OK) {
            fUseVenus = true;
            fInitialized = true;
            return B_OK;
        }
    }

    // 2. Software fallback: x264 for H.264
    if (fCodecName == "h264") {
        system_info sysInfo;
        int x264Threads = 2;
        if (get_system_info(&sysInfo) == B_OK && sysInfo.cpu_count > 0) {
            x264Threads = (int)sysInfo.cpu_count;
            if (x264Threads > 4) x264Threads = 4;
        }

        x264_param_default_preset(&fX264Param, "ultrafast", "zerolatency");
        fX264Param.i_width = width;
        fX264Param.i_height = height;
        fX264Param.i_threads = x264Threads;
        fX264Param.b_sliced_threads = 1;
        fX264Param.i_fps_num = (uint32_t)fFps;
        fX264Param.i_fps_den = 1;
        fX264Param.i_keyint_max = fFps * 10;
        fX264Param.b_intra_refresh = 0;
        fX264Param.rc.i_rc_method = X264_RC_ABR;
        fX264Param.rc.i_bitrate = bitrateKbps;
        fX264Param.rc.i_vbv_max_bitrate = bitrateKbps;
        fX264Param.rc.i_vbv_buffer_size = bitrateKbps / 2;
        fX264Param.b_repeat_headers = 1; // Annex B in-band SPS/PPS on every IDR

        x264_param_apply_profile(&fX264Param, "baseline");

        if (x264_picture_alloc(&fX264PicIn, X264_CSP_I420, width, height) < 0) {
            return B_NO_MEMORY;
        }

        fX264Codec = x264_encoder_open(&fX264Param);
        if (!fX264Codec) {
            x264_picture_clean(&fX264PicIn);
            return B_ERROR;
        }

        fInitialized = true;
        printf("VideoEncoder: active (x264 software, %dx%d @ %dfps %dkbps, %d threads)\n",
               width, height, fFps, bitrateKbps, x264Threads);
        fflush(stdout);
        return B_OK;
    }

    // 3. Software fallback: libvpx for VP8 / VP9
    vpx_codec_iface_t *iface = nullptr;
    if (fCodecName == "vp8") {
        iface = vpx_codec_vp8_cx();
    } else if (fCodecName == "vp9") {
        iface = vpx_codec_vp9_cx();
    } else {
        fprintf(stderr, "VideoEncoder: Unsupported software codec '%s'\n", fCodecName.String());
        return B_UNSUPPORTED;
    }

    if (const vpx_codec_err_t res = vpx_codec_enc_config_default(iface, &fVpxCfg, 0)) {
        fprintf(stderr, "Failed to get config: %s\n", vpx_codec_err_to_string(res));
        return B_ERROR;
    }

    system_info sysInfo;
    uint32 threads = 2;
    if (get_system_info(&sysInfo) == B_OK && sysInfo.cpu_count > 0) {
        threads = sysInfo.cpu_count;
        if (threads > 4) threads = 4;
    }

    fVpxCfg.g_w = width;
    fVpxCfg.g_h = height;
    fVpxCfg.rc_end_usage = VPX_CBR;
    fVpxCfg.rc_target_bitrate = bitrateKbps;
    fVpxCfg.rc_buf_initial_sz = 500;
    fVpxCfg.rc_buf_optimal_sz = 600;
    fVpxCfg.rc_buf_sz = 1000;
    fVpxCfg.g_timebase.num = 1;
    fVpxCfg.g_timebase.den = fFps;
    fVpxCfg.g_threads = threads;
    fVpxCfg.g_lag_in_frames = 0;
    fVpxCfg.g_error_resilient = VPX_ERROR_RESILIENT_DEFAULT;
    fVpxCfg.kf_mode = VPX_KF_AUTO;
    fVpxCfg.kf_max_dist = fFps * 5;

    if (vpx_codec_enc_init(&fCodec, iface, &fVpxCfg, 0)) {
        fprintf(stderr, "Failed to init codec: %s\n", vpx_codec_error(&fCodec));
        memset(&fCodec, 0, sizeof(fCodec));
        return B_ERROR;
    }

    if (fCodecName == "vp8") {
        vpx_codec_control(&fCodec, VP8E_SET_CPUUSED, 12);
        vpx_codec_control(&fCodec, VP8E_SET_STATIC_THRESHOLD, 1000);
        vpx_codec_control(&fCodec, VP8E_SET_NOISE_SENSITIVITY, 0);
        vpx_codec_control(&fCodec, VP8E_SET_TOKEN_PARTITIONS, 2);
    } else {
        vpx_codec_control(&fCodec, VP8E_SET_CPUUSED, 8);
#ifdef VP9E_SET_TILE_COLUMNS
        vpx_codec_control(&fCodec, VP9E_SET_TILE_COLUMNS, 2);
#endif
#ifdef VP9E_SET_ROW_MT
        vpx_codec_control(&fCodec, VP9E_SET_ROW_MT, 1);
#endif
#ifdef VP9E_SET_AQ_MODE
        vpx_codec_control(&fCodec, VP9E_SET_AQ_MODE, 3);
#endif
#ifdef VP9E_SET_FRAME_PARALLEL_DECODING
        vpx_codec_control(&fCodec, VP9E_SET_FRAME_PARALLEL_DECODING, 1);
#endif
    }

    fVpxImg = vpx_img_alloc(nullptr, VPX_IMG_FMT_I420, width, height, 1);
    if (!fVpxImg) {
        vpx_codec_destroy(&fCodec);
        memset(&fCodec, 0, sizeof(fCodec));
        return B_NO_MEMORY;
    }

    fInitialized = true;
    printf("VideoEncoder: active (libvpx %s software, %dx%d @ %dfps %dkbps, %u threads)\n",
           fCodecName.String(), width, height, fFps, bitrateKbps, threads);
    fflush(stdout);
    return B_OK;
}

void
VideoEncoder::SetBitrate(int32 kbps) {
    if (kbps < 250) kbps = 250;
    if (kbps > 30000) kbps = 30000;
    atomic_set(&fPendingBitrateKbps, kbps);
}

void
VideoEncoder::SetFps(int32 fps) {
    if (fps < 1) fps = 1;
    if (fps > 120) fps = 120;
    atomic_set(&fPendingFps, fps);
}

void
VideoEncoder::_ApplyPendingReconfig() {
    if (!fInitialized) return;

    int32 newFps = atomic_get_and_set(&fPendingFps, 0);
    if (newFps > 0 && newFps != fFps) {
        fFps = newFps;
        if (fUseVenus) {
            fVenusEncoder.SetFps(fFps);
        }
    }

    int32 kbps = atomic_get_and_set(&fPendingBitrateKbps, 0);
    if (kbps <= 0) return;

    if (fUseVenus) {
        fVenusEncoder.SetBitrate(kbps);
        return;
    }

    if (fX264Codec) {
        fX264Param.rc.i_bitrate = kbps;
        fX264Param.rc.i_vbv_max_bitrate = kbps;
        fX264Param.rc.i_vbv_buffer_size = kbps / 2;
        x264_encoder_reconfig(fX264Codec, &fX264Param);
        return;
    }

    if (fCodec.iface != nullptr) {
        fVpxCfg.rc_target_bitrate = kbps;
        if (const vpx_codec_err_t res = vpx_codec_enc_config_set(&fCodec, &fVpxCfg)) {
            fprintf(stderr, "Failed to update bitrate: %s\n", vpx_codec_err_to_string(res));
        }
    }
}

const char *
VideoEncoder::GetCodecName() const {
    return fCodecName.String();
}

const char *
VideoEncoder::GetBackendName() const {
    if (!fInitialized) return "none";
    if (fUseVenus) return fVenusEncoder.BackendLabel();
    if (fX264Codec) return "x264";
    return "libvpx";
}

bool
VideoEncoder::HasPendingResize(int32 *outWidth, int32 *outHeight) const {
    if (!fPendingResize) return false;
    if (outWidth) *outWidth = fPendingWidth;
    if (outHeight) *outHeight = fPendingHeight;
    return true;
}

status_t
VideoEncoder::Encode(const uint8 *bits, int32 stride, int64 pts, const bool forceKeyframe) {
    fLastFrameUnchanged = false;
    fPendingResize = false;

    if (!fInitialized) return B_NO_INIT;

    _ApplyPendingReconfig();

    // Skip RGB->YUV420 conversion, SHM upload, and encoding on static frames
    // (KMS capture does its own frame-sequence skip on the host GPU side).
    if (!UsesKmsCapture()) {
        if (!bits || stride < 0 || (size_t)stride < (size_t)fEncWidth * 4U)
            return B_BAD_VALUE;
        if (!fChangeDetector.HasChangedAndUpdate(bits, fEncWidth, fEncHeight, stride, forceKeyframe)) {
            fLastFrameUnchanged = true;
            fCurrentNal = 0;
            return B_OK;
        }
    }

    if (fUseVenus) {
        const uint8 *pktData = nullptr;
        size_t pktSize = 0;
        bool isKey = false;
        VenusEncodeResult res = fVenusEncoder.Encode(bits, stride, pts, forceKeyframe,
                                                     &pktData, &pktSize, &isKey);
        if (res == VENUS_ENC_UNCHANGED) {
            fLastFrameUnchanged = true;
            fCurrentNal = 0;
            return B_OK;
        }
        if (res == VENUS_ENC_NEED_MORE) {
            fCurrentNal = 0;
            return B_OK;
        }
        if (res == VENUS_ENC_RESIZE) {
            fPendingResize = true;
            fPendingWidth = fVenusEncoder.ActualWidth();
            fPendingHeight = fVenusEncoder.ActualHeight();
            fCurrentNal = 0;
            return B_OK;
        }
        if (res != VENUS_ENC_PACKET_READY || !pktData || pktSize == 0) {
            fCurrentNal = 0;
            return B_ERROR;
        }

        fFakePkt.kind = VPX_CODEC_CX_FRAME_PKT;
        fFakePkt.data.frame.buf = const_cast<uint8 *>(pktData);
        fFakePkt.data.frame.sz = pktSize;
        fFakePkt.data.frame.pts = pts;
        fFakePkt.data.frame.duration = 1;
        fFakePkt.data.frame.flags = isKey ? VPX_FRAME_IS_KEY : 0;
        fCurrentNal = 1;
        return B_OK;
    }

    if (!bits) return B_BAD_VALUE;

    if (fX264Codec) {
        _RGBToYUV420Planes(bits, stride,
                           fX264PicIn.img.plane[0], fX264PicIn.img.i_stride[0],
                           fX264PicIn.img.plane[1], fX264PicIn.img.i_stride[1],
                           fX264PicIn.img.plane[2], fX264PicIn.img.i_stride[2],
                           fX264Param.i_width, fX264Param.i_height);

        fX264PicIn.i_pts = pts;
        fX264PicIn.i_type = forceKeyframe ? X264_TYPE_IDR : X264_TYPE_AUTO;

        int frameSize = x264_encoder_encode(fX264Codec, &fNals, &fNalCount, &fX264PicIn, &fX264PicOut);
        if (frameSize < 0) return B_ERROR;

        if (frameSize > 0) {
            fFakePkt.kind = VPX_CODEC_CX_FRAME_PKT;
            fFakePkt.data.frame.buf = fNals[0].p_payload;
            fFakePkt.data.frame.sz = frameSize;
            fFakePkt.data.frame.pts = fX264PicOut.i_pts;
            fFakePkt.data.frame.duration = 1;
            fFakePkt.data.frame.flags = fX264PicOut.b_keyframe ? VPX_FRAME_IS_KEY : 0;
            fCurrentNal = 1;
        } else {
            fCurrentNal = 0;
        }
        return B_OK;
    }

    _RGBToYUV420Planes(bits, stride,
                       fVpxImg->planes[VPX_PLANE_Y], fVpxImg->stride[VPX_PLANE_Y],
                       fVpxImg->planes[VPX_PLANE_U], fVpxImg->stride[VPX_PLANE_U],
                       fVpxImg->planes[VPX_PLANE_V], fVpxImg->stride[VPX_PLANE_V],
                       fVpxImg->d_w, fVpxImg->d_h);

    vpx_codec_err_t res = vpx_codec_encode(&fCodec, fVpxImg, pts, 1,
                                           forceKeyframe ? VPX_EFLAG_FORCE_KF : 0,
                                           VPX_DL_REALTIME);
    return res == VPX_CODEC_OK ? B_OK : B_ERROR;
}

const vpx_codec_cx_pkt_t *
VideoEncoder::GetNextPacket(vpx_codec_iter_t *iter) {
    if (fUseVenus || fX264Codec) {
        if (fCurrentNal == 1) {
            fCurrentNal = 0;
            return &fFakePkt;
        }
        return nullptr;
    }

    return vpx_codec_get_cx_data(&fCodec, iter);
}

bool
VideoEncoder::GetExtraData(uint8 **data, size_t *size) {
    // Both x264 (b_repeat_headers=1) and VA-API (GLOBAL_HEADER unset) emit
    // Annex-B SPS/PPS in-band on every IDR keyframe.
    return false;
}

// Runtime-dispatched BGRA32 (B_RGB32) -> I420 (Y, U, V)
void
VideoEncoder::_RGBToYUV420Planes(const uint8 *rgb, int32 stride,
                                 uint8 *yPlane, int yStride,
                                 uint8 *uPlane, int uStride,
                                 uint8 *vPlane, int vStride,
                                 int width, int height) {
#if defined(__x86_64__) || defined(__i386__)
    if (__builtin_cpu_supports("avx2")) {
        _RGBToYUV420PlanesAVX2(rgb, stride, yPlane, yStride, uPlane, uStride, vPlane, vStride, width, height);
        return;
    }
#endif
    for (int y = 0; y < height; y++) {
        const uint8 *rowPtr = rgb + (size_t)y * (size_t)stride;
        uint8 *yDest = yPlane + (size_t)y * (size_t)yStride;
        const bool doChroma = (y & 1) == 0;
        uint8 *uDest = doChroma ? (uPlane + (size_t)(y >> 1) * (size_t)uStride) : nullptr;
        uint8 *vDest = doChroma ? (vPlane + (size_t)(y >> 1) * (size_t)vStride) : nullptr;
        for (int x = 0; x < width; x++) {
            const uint8 *p = rowPtr + x * 4;
            int B = p[0];
            int G = p[1];
            int R = p[2];
            yDest[x] = (uint8)(((66 * R + 129 * G + 25 * B + 128) >> 8) + 16);
            if (doChroma && (x & 1) == 0) {
                uDest[x >> 1] = (uint8)(((-38 * R - 74 * G + 112 * B + 128) >> 8) + 128);
                vDest[x >> 1] = (uint8)(((112 * R - 94 * G - 18 * B + 128) >> 8) + 128);
            }
        }
    }
}

__attribute__((target("avx2")))
void
VideoEncoder::_RGBToYUV420PlanesAVX2(const uint8 *rgb, int32 stride,
                                     uint8 *yPlane, int yStride,
                                     uint8 *uPlane, int uStride,
                                     uint8 *vPlane, int vStride,
                                     int width, int height) {
    const __m256i kYCoeffs256 = _mm256_setr_epi16(
        25, 129, 66, 0, 25, 129, 66, 0,
        25, 129, 66, 0, 25, 129, 66, 0);
    const __m256i kAdd128_256 = _mm256_set1_epi32(128);
    const __m256i kZero256 = _mm256_setzero_si256();

    const __m128i kUCoeffs = _mm_setr_epi16(112, -74, -38, 0, 112, -74, -38, 0);
    const __m128i kVCoeffs = _mm_setr_epi16(-18, -94, 112, 0, -18, -94, 112, 0);
    const __m128i kAdd128_128 = _mm_set1_epi32(128);
    const __m128i kAdd16_128 = _mm_set1_epi16(16);
    const __m128i kZero128 = _mm_setzero_si128();

    for (int y = 0; y < height; y++) {
        const uint8 *rowPtr = rgb + (size_t)y * (size_t)stride;
        uint8 *yDest = yPlane + (size_t)y * (size_t)yStride;
        const bool doChroma = (y & 1) == 0;
        uint8 *uDest = doChroma ? (uPlane + (size_t)(y >> 1) * (size_t)uStride) : nullptr;
        uint8 *vDest = doChroma ? (vPlane + (size_t)(y >> 1) * (size_t)vStride) : nullptr;

        int x = 0;
        for (; x <= width - 8; x += 8) {
            __m256i px = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(rowPtr + x * 4));

            // Luma (8 pixels in-order across both 128-bit lanes)
            __m256i lo = _mm256_madd_epi16(_mm256_unpacklo_epi8(px, kZero256), kYCoeffs256);
            __m256i hi = _mm256_madd_epi16(_mm256_unpackhi_epi8(px, kZero256), kYCoeffs256);
            __m256i y32 = _mm256_hadd_epi32(lo, hi);
            y32 = _mm256_srli_epi32(_mm256_add_epi32(y32, kAdd128_256), 8);

            __m128i y16 = _mm_packus_epi32(_mm256_castsi256_si128(y32),
                                           _mm256_extracti128_si256(y32, 1));
            y16 = _mm_add_epi16(y16, kAdd16_128);
            __m128i y8 = _mm_packus_epi16(y16, kZero128);
            _mm_storel_epi64(reinterpret_cast<__m128i *>(yDest + x), y8);

            // Chroma (4 subsampled pixels from even columns: px0, px2, px4, px6)
            if (doChroma) {
                __m256i even = _mm256_shuffle_epi32(px, _MM_SHUFFLE(2, 0, 2, 0));
                __m128i even128 = _mm_unpacklo_epi64(_mm256_castsi256_si128(even),
                                                     _mm256_extracti128_si256(even, 1));
                __m128i eLo = _mm_unpacklo_epi8(even128, kZero128);
                __m128i eHi = _mm_unpackhi_epi8(even128, kZero128);

                __m128i u32 = _mm_hadd_epi32(_mm_madd_epi16(eLo, kUCoeffs),
                                             _mm_madd_epi16(eHi, kUCoeffs));
                __m128i v32 = _mm_hadd_epi32(_mm_madd_epi16(eLo, kVCoeffs),
                                             _mm_madd_epi16(eHi, kVCoeffs));

                u32 = _mm_add_epi32(_mm_srai_epi32(_mm_add_epi32(u32, kAdd128_128), 8), kAdd128_128);
                v32 = _mm_add_epi32(_mm_srai_epi32(_mm_add_epi32(v32, kAdd128_128), 8), kAdd128_128);

                __m128i uv16 = _mm_packs_epi32(u32, v32);
                __m128i uv8 = _mm_packus_epi16(uv16, kZero128);

                int32_t u4 = _mm_cvtsi128_si32(uv8);
                int32_t v4 = _mm_extract_epi32(uv8, 1);
                memcpy(uDest + (x >> 1), &u4, 4);
                memcpy(vDest + (x >> 1), &v4, 4);
            }
        }

        // Scalar tail for widths not divisible by 8
        for (; x < width; x++) {
            const uint8 *p = rowPtr + x * 4;
            int B = p[0];
            int G = p[1];
            int R = p[2];
            yDest[x] = (uint8)(((66 * R + 129 * G + 25 * B + 128) >> 8) + 16);
            if (doChroma && (x & 1) == 0) {
                uDest[x >> 1] = (uint8)(((-38 * R - 74 * G + 112 * B + 128) >> 8) + 128);
                vDest[x >> 1] = (uint8)(((112 * R - 94 * G - 18 * B + 128) >> 8) + 128);
            }
        }
    }
}
