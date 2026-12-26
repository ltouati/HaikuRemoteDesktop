/*
 * VenusEncoder.cpp
 * Dynamic Reverse-Venus VA-API hardware encoder backend.
 */
#include "VenusEncoder.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

// ---------------------------------------------------------------------------
// ABI-stable Reverse-Venus wire definitions (matches renku-venus protocol v1)
// ---------------------------------------------------------------------------

constexpr uint32_t kVenusCapsetIdVenus       = 4U;

constexpr uint32_t kVenusFeatVideoEncode     = (1U << 18);
constexpr uint32_t kVenusFeatKmsCapture      = (1U << 19);

constexpr uint32_t kVenusChanClassNormal     = 0U;
constexpr uint32_t kVenusChanClassCapture    = 3U;
constexpr uint32_t kVenusChanFlagCapture     = (1U << 3);

constexpr uint32_t kVenusBlobMemGuest        = 0x0001U;
constexpr uint32_t kVenusBlobFlagMappable    = (1U << 0);

constexpr uint32_t kVenusVideoCodecH264      = 1U;
constexpr uint32_t kVenusVideoCodecHevc      = 2U;
constexpr uint32_t kVenusVideoCodecVp9       = 3U;
constexpr uint32_t kVenusVideoCodecAv1       = 4U;

constexpr uint32_t kVenusPixfmtNV12          = 1U;
constexpr uint32_t kVenusPixfmtBGRA32        = 2U;

constexpr uint32_t kVenusEncFlagForceIdr      = (1U << 0);
constexpr uint32_t kVenusEncFlagLowLatency    = (1U << 1);
constexpr uint32_t kVenusEncFlagSkipUnchanged = (1U << 2);
constexpr uint32_t kVenusEncFlagSourceKms     = (1U << 3);

constexpr uint32_t kVenusEncCapKmsCapture     = (1U << 1);
constexpr uint32_t kVenusEncPktFlagKeyframe   = (1U << 0);

constexpr uint32_t kVenusEncStatusPacketReady   = 0U;
constexpr uint32_t kVenusEncStatusUnchanged     = 1U;
constexpr uint32_t kVenusEncStatusNeedMoreData  = 2U;

constexpr size_t kVenusDefaultOutBlobBytes = 4U * 1024U * 1024U; // 4 MiB bitstream cap

struct VenusBlobWire {
    uint32_t resource_id;
    uint64_t shm_offset;
    uint64_t size;
    void *host_ptr;
};
static_assert(sizeof(VenusBlobWire) == 32, "VenusBlobWire ABI mismatch");

struct VenusRspHello {
    uint32_t protocol_version;
    uint32_t server_features;
    uint32_t max_contexts;
    uint32_t vk_api_version;
    uint32_t vk_driver_version;
    uint32_t vk_vendor_id;
    uint32_t vk_device_id;
    uint32_t vk_device_type;
    char device_name[128];
    char backend_name[32];
};
static_assert(sizeof(VenusRspHello) == 192, "VenusRspHello ABI mismatch");

struct VenusRspVideoEncQueryCaps {
    uint32_t hw_backend;
    uint32_t codec_mask;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t in_pixfmt_mask;
    uint32_t flags;
    char driver_name[40];
};
static_assert(sizeof(VenusRspVideoEncQueryCaps) == 64, "VenusRspVideoEncQueryCaps ABI mismatch");

struct VenusCmdVideoEncSessionCreate {
    uint32_t codec;
    uint32_t src_width;
    uint32_t src_height;
    uint32_t enc_width;
    uint32_t enc_height;
    uint32_t in_pixfmt;
    uint32_t bitrate_kbps;
    uint32_t fps_num;
    uint32_t fps_den;
    uint32_t gop_size;
    uint32_t flags;
    uint32_t kms_output_id;
};
static_assert(sizeof(VenusCmdVideoEncSessionCreate) == 48, "VenusCmdVideoEncSessionCreate ABI mismatch");

struct VenusRspVideoEncSessionCreate {
    uint32_t session_id;
    uint32_t hw_active;
    uint32_t codec;
    uint32_t flags;
};
static_assert(sizeof(VenusRspVideoEncSessionCreate) == 16, "VenusRspVideoEncSessionCreate ABI mismatch");

struct VenusCmdVideoEncReconfig {
    uint32_t session_id;
    uint32_t bitrate_kbps;
    uint32_t fps_num;
    uint32_t fps_den;
    uint32_t gop_size;
    uint32_t flags;
};
static_assert(sizeof(VenusCmdVideoEncReconfig) == 24, "VenusCmdVideoEncReconfig ABI mismatch");

struct VenusCmdVideoEncEncode {
    uint32_t session_id;
    uint32_t flags;
    uint64_t in_shm_offset;
    uint32_t in_stride;
    uint32_t in_shm_size;
    int64_t pts;
    uint64_t last_kms_frame_seq;
    uint64_t out_shm_offset;
    uint64_t out_shm_size;
};
static_assert(sizeof(VenusCmdVideoEncEncode) == 56, "VenusCmdVideoEncEncode ABI mismatch");

struct VenusRspVideoEncEncode {
    uint32_t encode_status;
    uint32_t packet_bytes;
    uint32_t flags;
    uint32_t reserved;
    int64_t pts;
    uint64_t kms_frame_seq;
    uint64_t encode_time_ns;
    uint32_t src_width;
    uint32_t src_height;
};
static_assert(sizeof(VenusRspVideoEncEncode) == 48, "VenusRspVideoEncEncode ABI mismatch");

struct VenusTransportApi {
    void *dl;
    int (*connect)(const char *, const char *, struct venus_client **);
    int (*connect_ex)(const char *, const char *, uint32_t, struct venus_client **);
    void (*disconnect)(struct venus_client *);
    const VenusRspHello *(*info)(const struct venus_client *);
    uint32_t (*channel_flags)(const struct venus_client *);
    int (*ctx_create)(struct venus_client *, uint32_t, const char *, uint32_t *);
    int (*ctx_destroy)(struct venus_client *, uint32_t);
    int (*blob_create)(struct venus_client *, uint32_t, uint32_t, uint32_t,
                       uint64_t, uint64_t, VenusBlobWire *);
    int (*blob_destroy)(struct venus_client *, uint32_t, VenusBlobWire *);
    int (*enc_query_caps)(struct venus_client *, VenusRspVideoEncQueryCaps *);
    int (*enc_session_create)(struct venus_client *,
                              const VenusCmdVideoEncSessionCreate *,
                              VenusRspVideoEncSessionCreate *);
    int (*enc_reconfig)(struct venus_client *, const VenusCmdVideoEncReconfig *);
    int (*enc_encode)(struct venus_client *, const VenusCmdVideoEncEncode *,
                      VenusRspVideoEncEncode *);
    int (*enc_session_destroy)(struct venus_client *, uint32_t);
    bool ready;
};

static const VenusTransportApi &
GetVenusApi() {
    static VenusTransportApi api = []() {
        VenusTransportApi a;
        memset(&a, 0, sizeof(a));
        a.dl = dlopen("/boot/system/lib/libvenus_transport.so", RTLD_LAZY | RTLD_LOCAL);
        if (!a.dl)
            a.dl = dlopen("libvenus_transport.so", RTLD_LAZY | RTLD_LOCAL);
        if (!a.dl)
            return a;

        *(void **)(&a.connect) = dlsym(a.dl, "venus_client_connect");
        *(void **)(&a.connect_ex) = dlsym(a.dl, "venus_client_connect_ex");
        *(void **)(&a.disconnect) = dlsym(a.dl, "venus_client_disconnect");
        *(void **)(&a.info) = dlsym(a.dl, "venus_client_info");
        *(void **)(&a.channel_flags) = dlsym(a.dl, "venus_client_channel_flags");
        *(void **)(&a.ctx_create) = dlsym(a.dl, "venus_client_ctx_create");
        *(void **)(&a.ctx_destroy) = dlsym(a.dl, "venus_client_ctx_destroy");
        *(void **)(&a.blob_create) = dlsym(a.dl, "venus_client_blob_create");
        *(void **)(&a.blob_destroy) = dlsym(a.dl, "venus_client_blob_destroy");
        *(void **)(&a.enc_query_caps) = dlsym(a.dl, "venus_client_video_enc_query_caps");
        *(void **)(&a.enc_session_create) = dlsym(a.dl, "venus_client_video_enc_session_create");
        *(void **)(&a.enc_reconfig) = dlsym(a.dl, "venus_client_video_enc_reconfig");
        *(void **)(&a.enc_encode) = dlsym(a.dl, "venus_client_video_enc_encode");
        *(void **)(&a.enc_session_destroy) = dlsym(a.dl, "venus_client_video_enc_session_destroy");

        a.ready = (a.connect != nullptr && a.disconnect != nullptr && a.info != nullptr
                   && a.ctx_create != nullptr && a.ctx_destroy != nullptr
                   && a.blob_create != nullptr && a.blob_destroy != nullptr
                   && a.enc_query_caps != nullptr && a.enc_session_create != nullptr
                   && a.enc_reconfig != nullptr && a.enc_encode != nullptr
                   && a.enc_session_destroy != nullptr);
        if (!a.ready) {
            dlclose(a.dl);
            a.dl = nullptr;
        }
        return a;
    }();
    return api;
}

static uint32_t
CodecNameToVenusId(const char *codec) {
    if (!codec) return 0;
    if (strcmp(codec, "h264") == 0) return kVenusVideoCodecH264;
    if (strcmp(codec, "hevc") == 0) return kVenusVideoCodecHevc;
    if (strcmp(codec, "vp9") == 0)  return kVenusVideoCodecVp9;
    if (strcmp(codec, "av1") == 0)  return kVenusVideoCodecAv1;
    return 0;
}

static size_t
AlignPage(size_t n) {
    return (n + 4095U) & ~size_t(4095U);
}

static struct venus_client *
ConnectBestChannel(const VenusTransportApi &api, bool *outHasCaptureFlag) {
    *outHasCaptureFlag = false;
    struct venus_client *client = nullptr;
    const char *sock = getenv("RENKU_VENUS_SOCKET");

    // Try privileged zero-readback KMS capture channel first
    if (api.connect_ex != nullptr) {
        if (api.connect_ex(sock, "HaikuRemoteDesktop", kVenusChanClassCapture, &client) == 0
            && client != nullptr) {
            if (api.channel_flags != nullptr
                && (api.channel_flags(client) & kVenusChanFlagCapture) != 0) {
                *outHasCaptureFlag = true;
            }
            return client;
        }
    }

    // Fall back to standard isolated BAR4 client channel (SHM input HW encode)
    if (api.connect(sock, "HaikuRemoteDesktop", &client) == 0 && client != nullptr) {
        return client;
    }

    return nullptr;
}

} // namespace

VenusEncoder::VenusEncoder()
    : fClient(nullptr),
      fCtxId(0),
      fSessionId(0),
      fInputBlob(nullptr),
      fOutputBlob(nullptr),
      fInitialized(false),
      fUsesKmsCapture(false),
      fHwActive(false),
      fWidth(0),
      fHeight(0),
      fEncWidth(0),
      fEncHeight(0),
      fActualWidth(0),
      fActualHeight(0),
      fBitrateKbps(2000),
      fFps(30),
      fCodecId(0),
      fCodecMask(0),
      fKmsOutputId(0),
      fLastKmsFrameSeq(0) {
    snprintf(fBackendLabel, sizeof(fBackendLabel), "none");
    fDriverName[0] = '\0';
}

VenusEncoder::~VenusEncoder() {
    Shutdown();
}

bool
VenusEncoder::ProbeAvailable(uint32_t *outCodecMask, bool *outHasKmsCapture,
                             char *outDriver, size_t driverCap) {
    if (outCodecMask) *outCodecMask = 0;
    if (outHasKmsCapture) *outHasKmsCapture = false;
    if (outDriver && driverCap > 0) outDriver[0] = '\0';

    const VenusTransportApi &api = GetVenusApi();
    if (!api.ready) return false;

    bool hasCaptureFlag = false;
    struct venus_client *client = ConnectBestChannel(api, &hasCaptureFlag);
    if (!client) return false;

    const VenusRspHello *hello = api.info(client);
    VenusRspVideoEncQueryCaps caps;
    memset(&caps, 0, sizeof(caps));

    bool ok = false;
    if (hello && (hello->server_features & kVenusFeatVideoEncode) != 0
        && api.enc_query_caps(client, &caps) == 0
        && caps.codec_mask != 0) {
        ok = true;
        if (outCodecMask) *outCodecMask = caps.codec_mask;
        bool kmsReady = hasCaptureFlag
                        && (hello->server_features & kVenusFeatKmsCapture) != 0
                        && (caps.flags & kVenusEncCapKmsCapture) != 0;
        if (outHasKmsCapture) *outHasKmsCapture = kmsReady;
        if (outDriver && driverCap > 0) {
            snprintf(outDriver, driverCap, "%s", caps.driver_name);
        }
    }

    api.disconnect(client);
    return ok;
}

void
VenusEncoder::Shutdown() {
    const VenusTransportApi &api = GetVenusApi();
    if (api.ready && fClient != nullptr) {
        if (fSessionId != 0) {
            api.enc_session_destroy(fClient, fSessionId);
            fSessionId = 0;
        }
        if (fInputBlob != nullptr) {
            auto *b = reinterpret_cast<VenusBlobWire *>(fInputBlob);
            if (b->resource_id != 0)
                api.blob_destroy(fClient, fCtxId, b);
            delete b;
            fInputBlob = nullptr;
        }
        if (fOutputBlob != nullptr) {
            auto *b = reinterpret_cast<VenusBlobWire *>(fOutputBlob);
            if (b->resource_id != 0)
                api.blob_destroy(fClient, fCtxId, b);
            delete b;
            fOutputBlob = nullptr;
        }
        if (fCtxId != 0) {
            api.ctx_destroy(fClient, fCtxId);
            fCtxId = 0;
        }
        api.disconnect(fClient);
        fClient = nullptr;
    } else {
        delete reinterpret_cast<VenusBlobWire *>(fInputBlob);
        delete reinterpret_cast<VenusBlobWire *>(fOutputBlob);
        fInputBlob = nullptr;
        fOutputBlob = nullptr;
    }

    fInitialized = false;
    fUsesKmsCapture = false;
    fHwActive = false;
    fLastKmsFrameSeq = 0;
    snprintf(fBackendLabel, sizeof(fBackendLabel), "none");
}

bool
VenusEncoder::_EnsureInputBlob(size_t neededBytes) {
    const VenusTransportApi &api = GetVenusApi();
    if (!api.ready || !fClient || fCtxId == 0) return false;

    size_t allocBytes = AlignPage(neededBytes);
    auto *b = reinterpret_cast<VenusBlobWire *>(fInputBlob);
    if (b && b->resource_id != 0 && b->host_ptr != nullptr && b->size >= allocBytes) {
        return true;
    }

    if (b) {
        if (b->resource_id != 0)
            api.blob_destroy(fClient, fCtxId, b);
        memset(b, 0, sizeof(*b));
    } else {
        b = new VenusBlobWire();
        memset(b, 0, sizeof(*b));
        fInputBlob = reinterpret_cast<struct venus_blob *>(b);
    }

    if (api.blob_create(fClient, fCtxId, kVenusBlobMemGuest, kVenusBlobFlagMappable,
                        0, allocBytes, b) != 0 || b->host_ptr == nullptr || b->size < allocBytes) {
        if (b->resource_id != 0)
            api.blob_destroy(fClient, fCtxId, b);
        memset(b, 0, sizeof(*b));
        return false;
    }
    return true;
}

bool
VenusEncoder::_EnsureOutputBlob(size_t neededBytes) {
    const VenusTransportApi &api = GetVenusApi();
    if (!api.ready || !fClient || fCtxId == 0) return false;

    size_t allocBytes = AlignPage(neededBytes);
    auto *b = reinterpret_cast<VenusBlobWire *>(fOutputBlob);
    if (b && b->resource_id != 0 && b->host_ptr != nullptr && b->size >= allocBytes) {
        return true;
    }

    if (b) {
        if (b->resource_id != 0)
            api.blob_destroy(fClient, fCtxId, b);
        memset(b, 0, sizeof(*b));
    } else {
        b = new VenusBlobWire();
        memset(b, 0, sizeof(*b));
        fOutputBlob = reinterpret_cast<struct venus_blob *>(b);
    }

    if (api.blob_create(fClient, fCtxId, kVenusBlobMemGuest, kVenusBlobFlagMappable,
                        0, allocBytes, b) != 0 || b->host_ptr == nullptr || b->size < allocBytes) {
        if (b->resource_id != 0)
            api.blob_destroy(fClient, fCtxId, b);
        memset(b, 0, sizeof(*b));
        return false;
    }
    return true;
}

status_t
VenusEncoder::Init(int width, int height, int32 bitrateKbps, int32 fps,
                   const char *codec, uint32_t kmsOutputId) {
    Shutdown();

    uint32_t codecId = CodecNameToVenusId(codec);
    if (codecId == 0 || width <= 0 || height <= 0 || width > 16384 || height > 16384)
        return B_BAD_VALUE;

    const VenusTransportApi &api = GetVenusApi();
    if (!api.ready) {
        fprintf(stderr, "VenusEncoder: libvenus_transport.so unavailable or missing symbols\n");
        return B_UNSUPPORTED;
    }

    bool hasCaptureFlag = false;
    fClient = ConnectBestChannel(api, &hasCaptureFlag);
    if (!fClient) {
        fprintf(stderr, "VenusEncoder: failed to connect to Venus transport\n");
        return B_ERROR;
    }

    const VenusRspHello *hello = api.info(fClient);
    if (!hello || (hello->server_features & kVenusFeatVideoEncode) == 0) {
        fprintf(stderr, "VenusEncoder: server does not advertise VIDEO_ENCODE (features=0x%x)\n",
                hello ? hello->server_features : 0U);
        Shutdown();
        return B_UNSUPPORTED;
    }

    VenusRspVideoEncQueryCaps caps;
    memset(&caps, 0, sizeof(caps));
    if (api.enc_query_caps(fClient, &caps) != 0) {
        fprintf(stderr, "VenusEncoder: enc_query_caps failed (video worker unavailable?)\n");
        Shutdown();
        return B_ERROR;
    }

    fCodecMask = caps.codec_mask;
    caps.driver_name[sizeof(caps.driver_name) - 1] = '\0';
    snprintf(fDriverName, sizeof(fDriverName), "%s", caps.driver_name);

    if ((caps.codec_mask & (1U << codecId)) == 0) {
        printf("VenusEncoder: codec '%s' not supported by VA-API (mask=0x%x)\n",
               codec, caps.codec_mask);
        Shutdown();
        return B_UNSUPPORTED;
    }

    if ((uint32_t)width > caps.max_width || (uint32_t)height > caps.max_height) {
        fprintf(stderr, "VenusEncoder: %dx%d exceeds VA-API max %ux%u\n",
                width, height, caps.max_width, caps.max_height);
        Shutdown();
        return B_UNSUPPORTED;
    }

    if (api.ctx_create(fClient, kVenusCapsetIdVenus, "HaikuRemoteDesktop", &fCtxId) != 0) {
        Shutdown();
        return B_ERROR;
    }

    bool tryKms = hasCaptureFlag
                  && (hello->server_features & kVenusFeatKmsCapture) != 0
                  && (caps.flags & kVenusEncCapKmsCapture) != 0;

    if (fps < 1) fps = 30;
    if (bitrateKbps < 250) bitrateKbps = 2000;

    // Cap encode dimensions on legacy Intel i965 (Haswell/IvyBridge gen7/7.5 MFC
    // overflows and hangs vcs0 above 1920x1080). GPU VPP scales cleanly on-device.
    int32 encW = width;
    int32 encH = height;
    bool isLegacyI965 = (strstr(fDriverName, "i965") != nullptr);
    if (isLegacyI965 && (encW > 1920 || encH > 1080)) {
        double scaleW = 1920.0 / (double)encW;
        double scaleH = 1080.0 / (double)encH;
        double scale = (scaleW < scaleH) ? scaleW : scaleH;
        encW = ((int32)(encW * scale)) & ~15;
        encH = ((int32)(encH * scale)) & ~15;
        if (encW < 64) encW = 64;
        if (encH < 64) encH = 64;
    }

    VenusCmdVideoEncSessionCreate cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.codec = codecId;
    cmd.src_width = (uint32_t)width;
    cmd.src_height = (uint32_t)height;
    cmd.enc_width = (uint32_t)encW;
    cmd.enc_height = (uint32_t)encH;
    cmd.in_pixfmt = kVenusPixfmtBGRA32;
    cmd.bitrate_kbps = (uint32_t)bitrateKbps;
    cmd.fps_num = (uint32_t)fps;
    cmd.fps_den = 1U;
    cmd.gop_size = (uint32_t)(fps * 5); // 5s GOP; IDRs also forced on demand
    // Do NOT set SKIP_UNCHANGED at session level so forced IDRs always encode
    cmd.flags = kVenusEncFlagLowLatency | (tryKms ? kVenusEncFlagSourceKms : 0U);
    cmd.kms_output_id = kmsOutputId;

    VenusRspVideoEncSessionCreate rsp;
    memset(&rsp, 0, sizeof(rsp));
    int rc = api.enc_session_create(fClient, &cmd, &rsp);

    // If KMS capture session creation failed (e.g. headless/virtual or denied),
    // fall back cleanly to BAR4 SHM input hardware encode.
    if (rc != 0 && tryKms) {
        tryKms = false;
        cmd.flags = kVenusEncFlagLowLatency;
        memset(&rsp, 0, sizeof(rsp));
        rc = api.enc_session_create(fClient, &cmd, &rsp);
    }

    if (rc != 0 || rsp.session_id == 0) {
        fprintf(stderr, "VenusEncoder: enc_session_create failed (rc=%d)\n", rc);
        Shutdown();
        return B_ERROR;
    }

    fSessionId = rsp.session_id;
    fUsesKmsCapture = tryKms;
    fHwActive = (rsp.hw_active != 0);
    fWidth = width;
    fHeight = height;
    fEncWidth = encW;
    fEncHeight = encH;
    fActualWidth = 0;
    fActualHeight = 0;
    fBitrateKbps = bitrateKbps;
    fFps = fps;
    fCodecId = codecId;
    fKmsOutputId = kmsOutputId;
    fLastKmsFrameSeq = 0;

    if (!_EnsureOutputBlob(kVenusDefaultOutBlobBytes)) {
        fprintf(stderr, "VenusEncoder: failed to allocate BAR4 output blob\n");
        Shutdown();
        return B_NO_MEMORY;
    }

    if (!fUsesKmsCapture) {
        size_t inBytes = (size_t)width * (size_t)height * 4U;
        if (!_EnsureInputBlob(inBytes)) {
            fprintf(stderr, "VenusEncoder: failed to allocate BAR4 input blob (%zu bytes)\n",
                    inBytes);
            Shutdown();
            return B_NO_MEMORY;
        }
    }

    if (fHwActive) {
        snprintf(fBackendLabel, sizeof(fBackendLabel), "%s",
                 fUsesKmsCapture ? "vaapi-kms" : "vaapi-shm");
    } else {
        snprintf(fBackendLabel, sizeof(fBackendLabel), "%s",
                 fUsesKmsCapture ? "venus-kms" : "venus-sw");
    }

    fInitialized = true;
    printf("VenusEncoder: active (%s, codec=%s, %dx%d -> %dx%d @ %dfps %dkbps, driver='%s')\n",
           fBackendLabel, codec, width, height, encW, encH, fps, bitrateKbps, fDriverName);
    fflush(stdout);
    return B_OK;
}

void
VenusEncoder::_SendReconfig() {
    if (!fInitialized || !fClient || fSessionId == 0) return;
    const VenusTransportApi &api = GetVenusApi();
    if (!api.ready) return;

    VenusCmdVideoEncReconfig cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.session_id = fSessionId;
    cmd.bitrate_kbps = (uint32_t)fBitrateKbps;
    cmd.fps_num = (uint32_t)fFps;
    cmd.fps_den = 1U;
    cmd.gop_size = (uint32_t)(fFps * 5);
    cmd.flags = kVenusEncFlagLowLatency;

    int rc = api.enc_reconfig(fClient, &cmd);
    if (rc != 0) {
        fprintf(stderr, "VenusEncoder: enc_reconfig failed (rc=%d)\n", rc);
    }
}

void
VenusEncoder::SetBitrate(int32 kbps) {
    if (kbps < 250) kbps = 250;
    if (kbps == fBitrateKbps) return;
    fBitrateKbps = kbps;
    _SendReconfig();
}

void
VenusEncoder::SetFps(int32 fps) {
    if (fps < 1) fps = 1;
    if (fps > 120) fps = 120;
    if (fps == fFps) return;
    fFps = fps;
    _SendReconfig();
}

VenusEncodeResult
VenusEncoder::Encode(const uint8 *rgbBits, int32 stride, int64 pts,
                     bool forceKeyframe, const uint8 **outData,
                     size_t *outSize, bool *outIsKey) {
    if (outData) *outData = nullptr;
    if (outSize) *outSize = 0;
    if (outIsKey) *outIsKey = false;

    if (!fInitialized || !fClient || fSessionId == 0 || !fOutputBlob)
        return VENUS_ENC_ERROR;

    const VenusTransportApi &api = GetVenusApi();
    if (!api.ready)
        return VENUS_ENC_ERROR;

    auto *outBlob = reinterpret_cast<VenusBlobWire *>(fOutputBlob);
    if (!outBlob->host_ptr || outBlob->size == 0)
        return VENUS_ENC_ERROR;

    VenusCmdVideoEncEncode cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.session_id = fSessionId;
    cmd.flags = kVenusEncFlagLowLatency;
    if (forceKeyframe) {
        cmd.flags |= kVenusEncFlagForceIdr;
    }

    if (fUsesKmsCapture) {
        cmd.flags |= kVenusEncFlagSourceKms;
        if (!forceKeyframe && fLastKmsFrameSeq != 0) {
            cmd.flags |= kVenusEncFlagSkipUnchanged;
            cmd.last_kms_frame_seq = fLastKmsFrameSeq;
        }
    } else {
        if (!rgbBits || stride < 0 || (size_t)stride < (size_t)fWidth * 4U)
            return VENUS_ENC_ERROR;

        const size_t rowBytes = (size_t)fWidth * 4U;
        const size_t frameBytes = rowBytes * (size_t)fHeight;
        if (!_EnsureInputBlob(frameBytes))
            return VENUS_ENC_ERROR;

        auto *inBlob = reinterpret_cast<VenusBlobWire *>(fInputBlob);
        uint8 *dst = static_cast<uint8 *>(inBlob->host_ptr);
        if ((size_t)stride == rowBytes) {
            memcpy(dst, rgbBits, frameBytes);
        } else {
            for (int32 y = 0; y < fHeight; y++) {
                memcpy(dst + (size_t)y * rowBytes,
                       rgbBits + (size_t)y * (size_t)stride,
                       rowBytes);
            }
        }

        cmd.in_shm_offset = inBlob->shm_offset;
        cmd.in_stride = (uint32_t)rowBytes;
        cmd.in_shm_size = (uint32_t)frameBytes;
    }

    cmd.pts = pts;
    cmd.out_shm_offset = outBlob->shm_offset;
    cmd.out_shm_size = outBlob->size;

    VenusRspVideoEncEncode rsp;
    memset(&rsp, 0, sizeof(rsp));
    int rc = api.enc_encode(fClient, &cmd, &rsp);
    if (rc != 0) {
        return VENUS_ENC_ERROR;
    }

    if (fUsesKmsCapture && rsp.src_width > 0 && rsp.src_height > 0) {
        int32 newW = (int32)rsp.src_width;
        int32 newH = (int32)rsp.src_height;
        if (fActualWidth == 0 || fActualHeight == 0) {
            // First KMS frame: record physical scanout dimensions without triggering
            // a spurious resize loop when logical BScreen mode differs from eDP scanout.
            fActualWidth = newW;
            fActualHeight = newH;
        } else if (newW != fActualWidth || newH != fActualHeight) {
            fActualWidth = newW;
            fActualHeight = newH;
            return VENUS_ENC_RESIZE;
        }
    }

    if (rsp.encode_status == kVenusEncStatusUnchanged) {
        return VENUS_ENC_UNCHANGED;
    }

    if (rsp.encode_status == kVenusEncStatusNeedMoreData) {
        return VENUS_ENC_NEED_MORE;
    }

    if (rsp.encode_status != kVenusEncStatusPacketReady) {
        return VENUS_ENC_ERROR;
    }

    if (fUsesKmsCapture && rsp.kms_frame_seq != 0) {
        fLastKmsFrameSeq = rsp.kms_frame_seq;
    }

    if (rsp.packet_bytes == 0 || rsp.packet_bytes > outBlob->size) {
        return VENUS_ENC_ERROR;
    }

    if (outData) *outData = static_cast<const uint8 *>(outBlob->host_ptr);
    if (outSize) *outSize = rsp.packet_bytes;
    if (outIsKey) *outIsKey = (rsp.flags & kVenusEncPktFlagKeyframe) != 0;

    return VENUS_ENC_PACKET_READY;
}
