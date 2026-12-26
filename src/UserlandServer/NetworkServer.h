/*
 * NetworkServer.h
 * Handles Sockets, HTTP, and WebSocket Protocol (Custom Implementation)
 */
#ifndef NETWORK_SERVER_H
#define NETWORK_SERVER_H

#include <SupportDefs.h>
#include <OS.h>
#include <List.h>
#include <String.h>
#include <Messenger.h>
#include <Locker.h>
#include <atomic>
#include <deque>
#include <memory>
#include <vector>
#include <map>
#include <string>

#include <openssl/ssl.h>
#include <openssl/err.h>

#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/uio.h>

#include "VirtualMouse.h"
#include "ScreenCapture.h"
#include "QualityProfile.h"


enum {
    MSG_CLIENTS_CONNECTED = 'CLCN',
    MSG_NO_CLIENTS = 'NOCL',
    MSG_UPDATE_BITRATE = 'UPBR',
    MSG_CHANGE_RESOLUTION = 'CHRS',
    MSG_CHANGE_CODEC = 'CHCD',
    MSG_CLIPBOARD_EVENT = 'CLPB',
    MSG_CHANGE_FPS = 'CFPS',
    MSG_WAKE_CAPTURE = 'WKCP',
    MSG_UPDATE_QUALITY = 'UPQL',
    MSG_TOGGLE_AUDIO = 'AUDI',
    MSG_QUERY_STATUS = 'QSTS'
};

class NetworkServer {
public:
    NetworkServer(port_id inputPort);

    ~NetworkServer();

    status_t Start(uint16 port, const char* certPath = "server.crt", const char* keyPath = "server.key");

    void RequestStop();
    void Stop();

    void SetTarget(BMessenger target);

    void SetScreenCapture(ScreenCapture *screenCapture);

    void WakeCapture();
    void SetCaptureWakeState(sem_id captureSem, int32 *idleSleepingFlag, int32 *inputActiveFlag);
    void NotifyInputActivity();

    // Process socket events (Non-blocking)
    void ProcessEvents();

    // Broadcast frame to all WebSocket clients (Scatter/Gather, non-blocking enqueue)
    void Broadcast(const struct iovec *vec, int count, bool critical = true);

    // Legacy helper (wraps above)
    void Broadcast(const void *header, size_t headerLen, const void *data, size_t dataLen, bool critical = true);

    struct OutgoingFrame {
        std::shared_ptr<std::vector<uint8>> data;
        size_t offset;
        bool critical;
    };

    struct ClientState {
        int socket;
        bool isWebSocket;
        bool closing;
        bool closeAfterFlush;
        std::vector<uint8> buffer;
        std::deque<OutgoingFrame> sendQueue;
        bigtime_t connectedAt;
        bigtime_t lastWriteProgress;
        SSL *ssl;
        bool sslAccepted;
        std::string peerIp;
    };

    // Accessors for Handlers
    port_id GetInputPort() const { return fInputPort; }
    status_t WriteInputPacket(const void *data, size_t size);
    int32 GetWebSocketClientCount() const { return fWebSocketClientCount.load(); }
    int32 GetBitrate();
    void SetBitrate(int32 bitrate);
    void SetQualityPreset(const char *preset);
    void SetManualBitrate(int32 kbps);
    int32 AdaptBitrateForRtt(int32 rttMs);
    void SetLastClipboardImageHash(uint64 hash) { fLastClipboardImageHash = hash; }
    void SetLastClipboardText(const char *text) { fLastClipboardData = text ? text : ""; }

    void SendMessageToTarget(BMessage *msg);

    void SendToClient(ClientState *client, const void *data, size_t len);

    void SetWelcomeMessage(const char *msg, size_t len) {
        fLock.Lock();
        fWelcomeMessage.SetTo(msg, len);
        fLock.Unlock();
    }

    void SetPasswordHash(const char *hash);

    void SetCursor(float x, float y);

    bool GetLastCursor(float &x, float &y, bigtime_t &time);

private:
    SSL_CTX *fSSLContext;
    BString fWelcomeMessage;

    float fLastX, fLastY;
    bigtime_t fLastCursorTime;

    int fServerSocket;
    int fWakePipe[2];
    BList fClients; // List of ClientState*
    port_id fInputPort;
    std::atomic<bool> fRunning;

    void _RemoveClientLocked(int32 index);
    void _WakeSelect();
    void _EnqueueClientLocked(ClientState *client,
                              const std::shared_ptr<std::vector<uint8>> &frameData,
                              bool critical);
    bool _FlushClientLocked(ClientState *client);

    BMessenger fTarget;
    sem_id fCaptureWakeSem;
    int32 *fCaptureIdleSleepingFlag;
    int32 *fInputActiveFlag;
    std::atomic<int32> fWebSocketClientCount;
    BLocker fLock;
    QualityState fQuality;
    int32 fFailedAuthCount;
    bigtime_t fAuthLockoutUntil;

    void _HandleNewConnection();

    // Returns true if connection should be closed
    bool _ParseHTTP(ClientState *client, const char *headerData, size_t headerLen,
                    const uint8 *bodyData, size_t bodyLen);

    bool _IsAuthenticated(const BString &cookieHeader) const;
    BString _CreateSessionToken();
    void _SendHttpResponse(ClientState *client, int statusCode, const char *statusText,
                           const char *contentType, const void *body, size_t bodyLen,
                           const char *extraHeaders = nullptr);
    bool _HandleFileUpload(ClientState *client, const BString &query,
                           const uint8 *bodyData, size_t bodyLen);
    bool _HandleFileList(ClientState *client, const BString &query);
    bool _HandleFileDownload(ClientState *client, const BString &query);

    BString fPasswordHash;
    std::deque<std::string> fValidTokens;

    // Returns number of bytes consumed from buffer. 0 if incomplete.
    size_t _ParseWebSocketFrame(ClientState *client);

    void _HandleInputPacket(ClientState *client, uint8 opcode, const uint8 *data, size_t len);

    BString _MakeWebSocketResponse(const char *key);

    BString fLastClipboardData;
    uint64 fLastClipboardImageHash;

    void _CheckClipboard();

    ScreenCapture *fScreenCapture;
};

#endif // NETWORK_SERVER_H