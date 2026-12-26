/*
 * NetworkServer.cpp
 * Custom Socket Server
 */
#include "NetworkServer.h"
#include "NetworkUtils.h"
#include "messages.pb.h"
#include "handlers/PacketHandlerFactory.h"
#include "ScreenCapture.h"
#include "Settings.h"
#include "FileBrowserUtils.h"
#include <algorithm>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <Path.h>
#include <File.h>
#include <Directory.h>
#include <FindDirectory.h>
#include <Notification.h>
#include <Application.h>
#include <Roster.h>
#include <Entry.h>
#include <Clipboard.h>
#include <Bitmap.h>
#include <BitmapStream.h>
#include <DataIO.h>
#include <TranslatorRoster.h>
#include <TranslatorFormats.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>
#include "ClipboardImageUtils.h"
#define BUFFER_SIZE 16384

NetworkServer::NetworkServer(port_id inputPort)
    : fServerSocket(-1),
      fInputPort(inputPort),
      fRunning(false),
      fTarget(BMessenger()),
      fWebSocketClientCount(0),
      fLock("NetworkLock"),
      fSSLContext(nullptr),
      fLastX(0),
      fLastY(0),
      fLastCursorTime(0),
      fScreenCapture(nullptr) {
    fWakePipe[0] = -1;
    fWakePipe[1] = -1;
    fCaptureWakeSem = -1;
    fCaptureIdleSleepingFlag = nullptr;
    fInputActiveFlag = nullptr;
    fLastClipboardImageHash = 0;
    fFailedAuthCount = 0;
    fAuthLockoutUntil = 0;
    SSL_library_init();
    OpenSSL_add_all_algorithms();
    SSL_load_error_strings();

    // Context created in Start()
}

NetworkServer::~NetworkServer() {
    Stop();
    if (fSSLContext) SSL_CTX_free(fSSLContext);
    EVP_cleanup();
}

void
NetworkServer::SetTarget(BMessenger target) {
    fTarget = target;
}

void
NetworkServer::SetScreenCapture(ScreenCapture *screenCapture) {
    fScreenCapture = screenCapture;
}

void
NetworkServer::SetPasswordHash(const char *hash) {
    fLock.Lock();
    fPasswordHash = (hash && hash[0] != '\0') ? hash : "";
    fValidTokens.clear();
    fLock.Unlock();
}

void
NetworkServer::SetCursor(float x, float y) {
    fLastX = x;
    fLastY = y;
    fLastCursorTime = system_time();
}

bool
NetworkServer::GetLastCursor(float &x, float &y, bigtime_t &time) {
    if (fLastCursorTime == 0) return false;
    x = fLastX;
    y = fLastY;
    time = fLastCursorTime;
    return true;
}

int32
NetworkServer::GetBitrate() {
    fLock.Lock();
    int32 v = fQuality.EffectiveBitrateKbps();
    fLock.Unlock();
    return v;
}

void
NetworkServer::SetBitrate(int32 bitrate) {
    fLock.Lock();
    fQuality.currentBitrateKbps = bitrate;
    fLock.Unlock();
}

void
NetworkServer::SetQualityPreset(const char *preset) {
    fLock.Lock();
    fQuality.SetPreset(preset);
    fLock.Unlock();
}

void
NetworkServer::SetManualBitrate(int32 kbps) {
    fLock.Lock();
    fQuality.SetManualBitrate(kbps);
    fLock.Unlock();
}

int32
NetworkServer::AdaptBitrateForRtt(int32 rttMs) {
    fLock.Lock();
    int32 v = fQuality.AdaptForRtt(rttMs);
    fLock.Unlock();
    return v;
}

status_t
NetworkServer::Start(uint16 port, const char* certPath, const char* keyPath) {
    if (fSSLContext) {
        SSL_CTX_free(fSSLContext);
        fSSLContext = nullptr;
    }
    fSSLContext = SSL_CTX_new(TLS_server_method());
    if (!fSSLContext) {
        fprintf(stderr, "Unable to create SSL context\n");
        ERR_print_errors_fp(stderr);
        return B_ERROR;
    }

    SSL_CTX_set_min_proto_version(fSSLContext, TLS1_2_VERSION);
    SSL_CTX_set_mode(fSSLContext,
                     SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);

    if (SSL_CTX_use_certificate_file(fSSLContext, certPath, SSL_FILETYPE_PEM) <= 0) {
        fprintf(stderr, "Failed to load cert: %s\n", certPath);
        ERR_print_errors_fp(stderr);
        return B_ERROR;
    }
    if (SSL_CTX_use_PrivateKey_file(fSSLContext, keyPath, SSL_FILETYPE_PEM) <= 0) {
        fprintf(stderr, "Failed to load key: %s\n", keyPath);
        ERR_print_errors_fp(stderr);
        return B_ERROR;
    }
    if (SSL_CTX_check_private_key(fSSLContext) != 1) {
        fprintf(stderr, "Private key does not match certificate\n");
        ERR_print_errors_fp(stderr);
        return B_ERROR;
    }

    fServerSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (fServerSocket < 0) return B_ERROR;

    int opt = 1;
    setsockopt(fServerSocket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    setsockopt(fServerSocket, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt));

    int flags = fcntl(fServerSocket, F_GETFL, 0);
    fcntl(fServerSocket, F_SETFL, flags | O_NONBLOCK);

    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);

    if (bind(fServerSocket, (struct sockaddr *) &addr, sizeof(addr)) < 0) {
        close(fServerSocket);
        fServerSocket = -1;
        return B_ERROR;
    }

    if (listen(fServerSocket, 16) < 0) {
        close(fServerSocket);
        fServerSocket = -1;
        return B_ERROR;
    }

    for (int i = 0; i < 2; i++) {
        if (fWakePipe[i] >= 0) {
            close(fWakePipe[i]);
            fWakePipe[i] = -1;
        }
    }
    if (pipe(fWakePipe) == 0) {
        for (int i = 0; i < 2; i++) {
            int pflags = fcntl(fWakePipe[i], F_GETFL, 0);
            if (pflags >= 0) fcntl(fWakePipe[i], F_SETFL, pflags | O_NONBLOCK);
        }
    }

    fRunning.store(true);
    return B_OK;
}

void
NetworkServer::RequestStop() {
    fRunning = false;
    _WakeSelect();
}

void
NetworkServer::_WakeSelect() {
    int fd = __atomic_load_n(&fWakePipe[1], __ATOMIC_ACQUIRE);
    if (fd >= 0) {
        uint8 b = 1;
        ssize_t ignore = write(fd, &b, 1);
        (void)ignore;
    }
}

void
NetworkServer::Stop() {
    fLock.Lock();
    fRunning = false;
    if (fServerSocket >= 0) {
        close(fServerSocket);
        fServerSocket = -1;
    }
    int wakeRead = __atomic_exchange_n(&fWakePipe[0], -1, __ATOMIC_ACQ_REL);
    int wakeWrite = __atomic_exchange_n(&fWakePipe[1], -1, __ATOMIC_ACQ_REL);
    if (wakeRead >= 0) close(wakeRead);
    if (wakeWrite >= 0) close(wakeWrite);

    for (int32 i = 0; i < fClients.CountItems(); i++) {
        ClientState *client = (ClientState *) fClients.ItemAt(i);
        if (client->ssl) SSL_free(client->ssl);
        close(client->socket);
        delete client;
    }
    fClients.MakeEmpty();
    fWebSocketClientCount = 0;
    fLock.Unlock();
}

void
NetworkServer::_RemoveClientLocked(int32 index) {
    ClientState *client = (ClientState *) fClients.RemoveItem(index);
    if (!client) return;

    if (client->ssl) SSL_free(client->ssl);
    if (client->socket >= 0) close(client->socket);

    if (client->isWebSocket) {
        if (fWebSocketClientCount > 0)
            fWebSocketClientCount--;
        if (fWebSocketClientCount == 0) {
            // Release any mouse buttons that may have been held when the last client disconnected
            if (fLastCursorTime > 0) {
                input_packet releasePkt;
                memset(&releasePkt, 0, sizeof(releasePkt));
                releasePkt.type = PACKET_MOUSE;
                releasePkt.data.mouse.x = fLastX;
                releasePkt.data.mouse.y = fLastY;
                releasePkt.data.mouse.buttons = 0;
                WriteInputPacket(&releasePkt, sizeof(releasePkt));
            }

            if (fTarget.IsValid()) {
                fTarget.SendMessage(MSG_NO_CLIENTS);
            }
        }
    }
    delete client;
}

void
NetworkServer::_EnqueueClientLocked(ClientState *client,
                                    const std::shared_ptr<std::vector<uint8>> &frameData,
                                    bool critical) {
    if (!client || client->closing || !frameData || frameData->empty())
        return;

    static constexpr size_t kMaxDeltaPending = 12;
    static constexpr size_t kMaxTotalPending = 24;

    if (!critical) {
        // Drop stale delta frames for slow clients rather than building latency
        if (client->sendQueue.size() >= kMaxDeltaPending)
            return;
    } else if (client->sendQueue.size() >= 2) {
        // Evict unstarted non-critical delta frames so fresh keyframes / control
        // messages jump ahead without corrupting an in-flight partial TLS write.
        for (auto it = client->sendQueue.begin(); it != client->sendQueue.end(); ) {
            if (!it->critical && it->offset == 0) {
                it = client->sendQueue.erase(it);
            } else {
                ++it;
            }
        }
    }

    if (client->sendQueue.size() >= kMaxTotalPending) {
        printf("Broadcast: client %d send queue overflow, marking stalled\n", client->socket);
        client->closing = true;
        return;
    }

    if (client->sendQueue.empty()) {
        client->lastWriteProgress = system_time();
    }

    OutgoingFrame frame;
    frame.data = frameData;
    frame.offset = 0;
    frame.critical = critical;
    client->sendQueue.push_back(std::move(frame));
}

bool
NetworkServer::_FlushClientLocked(ClientState *client) {
    if (!client || !client->ssl || !client->sslAccepted)
        return true;

    while (!client->sendQueue.empty()) {
        OutgoingFrame &front = client->sendQueue.front();
        size_t remaining = front.data->size() - front.offset;
        if (remaining == 0) {
            client->sendQueue.pop_front();
            continue;
        }

        size_t chunk = remaining > 65536 ? 65536 : remaining;
        int written = SSL_write(client->ssl, front.data->data() + front.offset, (int)chunk);
        if (written > 0) {
            front.offset += (size_t)written;
            client->lastWriteProgress = system_time();
            if (front.offset >= front.data->size()) {
                client->sendQueue.pop_front();
            }
            continue;
        }

        int err = SSL_get_error(client->ssl, written);
        if (err == SSL_ERROR_WANT_WRITE || err == SSL_ERROR_WANT_READ) {
            if (system_time() - client->lastWriteProgress > 3000000) {
                printf("Broadcast: disconnecting stalled client %d\n", client->socket);
                return false;
            }
            return true; // Retry on next select() write readiness
        }

        client->closing = true;
        return false; // Hard socket / TLS error
    }
    if (client->closeAfterFlush) {
        if (!client->closing) {
            SSL_shutdown(client->ssl);
            client->closing = true;
        }
        return false;
    }
    return true;
}

void
NetworkServer::Broadcast(const struct iovec *vec, int count, bool critical) {
    size_t totalLen = 0;
    for (int k = 0; k < count; k++) totalLen += vec[k].iov_len;
    if (totalLen == 0) return;

    auto frameData = std::make_shared<std::vector<uint8>>(totalLen);
    size_t offset = 0;
    for (int k = 0; k < count; k++) {
        if (vec[k].iov_len > 0) {
            memcpy(frameData->data() + offset, vec[k].iov_base, vec[k].iov_len);
            offset += vec[k].iov_len;
        }
    }

    bool enqueuedAny = false;
    fLock.Lock();
    if (fRunning && fWebSocketClientCount > 0 && fClients.CountItems() > 0) {
        for (int32 i = 0; i < fClients.CountItems(); i++) {
            ClientState *client = (ClientState *) fClients.ItemAt(i);
            if (!client->isWebSocket || !client->sslAccepted || client->closing)
                continue;
            _EnqueueClientLocked(client, frameData, critical);
            enqueuedAny = true;
        }
    }
    fLock.Unlock();

    if (enqueuedAny) {
        _WakeSelect();
    }
}

void
NetworkServer::Broadcast(const void *header, size_t headerLen, const void *data, size_t dataLen, bool critical) {
    struct iovec vec[2];
    vec[0].iov_base = (void *) header;
    vec[0].iov_len = headerLen;
    vec[1].iov_base = (void *) data;
    vec[1].iov_len = dataLen;
    Broadcast(vec, 2, critical);
}

void
NetworkServer::ProcessEvents() {
    if (!fRunning) return;

    fLock.Lock(); // Protect fClients
    if (!fRunning || fServerSocket < 0) {
        fLock.Unlock();
        return;
    }

    if (fWebSocketClientCount > 0)
        _CheckClipboard();

    fd_set readSet;
    fd_set writeSet;
    FD_ZERO(&readSet);
    FD_ZERO(&writeSet);
    int serverSocket = fServerSocket;
    int wakeFd = fWakePipe[0];
    if (serverSocket >= 0 && serverSocket < FD_SETSIZE) {
        FD_SET(serverSocket, &readSet);
    }

    int maxFd = serverSocket;
    if (wakeFd >= 0 && wakeFd < FD_SETSIZE) {
        FD_SET(wakeFd, &readSet);
        if (wakeFd > maxFd) maxFd = wakeFd;
    }

    bool anyWrite = false;
    bool hasPendingWork = false;
    bigtime_t now = system_time();
    for (int32 i = 0; i < fClients.CountItems(); i++) {
        ClientState *client = (ClientState *) fClients.ItemAt(i);
        if (client->closing
            || (client->closeAfterFlush && client->sendQueue.empty())
            || (client->sslAccepted && client->ssl && SSL_pending(client->ssl) > 0)
            || (!client->sslAccepted && (now - client->connectedAt) > 10000000)) {
            hasPendingWork = true;
        }
        if (client->socket >= 0 && client->socket < FD_SETSIZE) {
            if (!client->closeAfterFlush) {
                FD_SET(client->socket, &readSet);
            }
            if (!client->sslAccepted || !client->sendQueue.empty()) {
                FD_SET(client->socket, &writeSet);
                anyWrite = true;
            }
            if (client->socket > maxFd) maxFd = client->socket;
        }
    }

    fLock.Unlock(); // Unlock for Select (Blocking-ish)

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = hasPendingWork ? 0 : 50000; // 50ms timeout

    int selRet = select(maxFd + 1, &readSet, anyWrite ? &writeSet : nullptr, nullptr, &tv);
    if (!fRunning) return;

    if (selRet > 0) {
        if (wakeFd >= 0 && wakeFd < FD_SETSIZE && FD_ISSET(wakeFd, &readSet)) {
            uint8 drain[64];
            while (read(wakeFd, drain, sizeof(drain)) > 0) {}
        }

        if (serverSocket >= 0 && serverSocket < FD_SETSIZE && FD_ISSET(serverSocket, &readSet)) {
            _HandleNewConnection();
        }
    }

    fLock.Lock(); // Lock again to iterate/modify clients
    now = system_time();
    for (int32 i = fClients.CountItems() - 1; i >= 0; i--) {
        ClientState *client = (ClientState *) fClients.ItemAt(i);

        if (client->closing || (client->closeAfterFlush && client->sendQueue.empty())) {
            if (client->ssl && client->sslAccepted)
                SSL_shutdown(client->ssl);
            _RemoveClientLocked(i);
            continue;
        }

        bool fdValid = (client->socket >= 0 && client->socket < FD_SETSIZE);

        // Handle SSL Handshake
        if (!client->sslAccepted) {
            if (now - client->connectedAt > 10000000) {
                printf("SSL Handshake timeout: %d\n", client->socket);
                _RemoveClientLocked(i);
                continue;
            }
            if (selRet > 0 && fdValid
                && (FD_ISSET(client->socket, &readSet) || (anyWrite && FD_ISSET(client->socket, &writeSet)))) {
                int ret = SSL_accept(client->ssl);
                if (ret <= 0) {
                    int err = SSL_get_error(client->ssl, ret);
                    if (err != SSL_ERROR_WANT_READ && err != SSL_ERROR_WANT_WRITE) {
                        printf("SSL Handshake failed: %d\n", err);
                        ERR_print_errors_fp(stdout);
                        _RemoveClientLocked(i);
                    }
                } else {
                    printf("SSL Handshake Success: %d\n", client->socket);
                    client->sslAccepted = true;
                    client->lastWriteProgress = system_time();
                }
            }
            continue; // Retry next loop
        }

        // Drain non-blocking outgoing frames
        if (!client->sendQueue.empty()) {
            if (!_FlushClientLocked(client)) {
                _RemoveClientLocked(i);
                continue;
            }
        }

        // Close idle non-WebSocket HTTP clients after 30s
        if (!client->isWebSocket && !client->closeAfterFlush && client->sendQueue.empty()
            && (now - client->connectedAt > 30000000)) {
            SSL_shutdown(client->ssl);
            _RemoveClientLocked(i);
            continue;
        }

        bool readable = !client->closeAfterFlush
            && ((selRet > 0 && fdValid && FD_ISSET(client->socket, &readSet))
                || SSL_pending(client->ssl) > 0);
        if (readable) {
            // Drain available decrypted TLS records (bounded per tick to avoid starving other clients)
            bool clientRemoved = false;
            for (int reads = 0; reads < 32 && !clientRemoved; reads++) {
                char buffer[BUFFER_SIZE];
                int bytesRead = SSL_read(client->ssl, buffer, BUFFER_SIZE - 1);

                if (bytesRead <= 0) {
                    int err = SSL_get_error(client->ssl, bytesRead);
                    if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
                        break;
                    }
                    _RemoveClientLocked(i);
                    clientRemoved = true;
                    break;
                }

                buffer[bytesRead] = 0;
                client->buffer.insert(client->buffer.end(), (uint8 *) buffer, (uint8 *) buffer + bytesRead);

                bool closeConn = false;
                if (!client->isWebSocket) {
                    // Wait for full HTTP header (\r\n\r\n = 0x0D 0x0A 0x0D 0x0A)
                    size_t headerEnd = 0;
                    if (client->buffer.size() >= 4) {
                        for (size_t k = 0; k <= client->buffer.size() - 4; k++) {
                            if (client->buffer[k] == 0x0D && client->buffer[k + 1] == 0x0A &&
                                client->buffer[k + 2] == 0x0D && client->buffer[k + 3] == 0x0A) {
                                headerEnd = k + 4;
                                break;
                            }
                        }
                    }

                    if (headerEnd > 0) {
                        BString hdrStr((const char *) client->buffer.data(), (int32) headerEnd);
                        BString lowerHdr = hdrStr;
                        lowerHdr.ToLower();
                        size_t contentLength = 0;
                        int32 clPos = lowerHdr.FindFirst("\ncontent-length:");
                        if (clPos != B_ERROR) {
                            contentLength = (size_t) strtoull(lowerHdr.String() + clPos + 16, nullptr, 10);
                        }

                        bool isUploadReq = lowerHdr.StartsWith("post /api/upload");
                        static constexpr size_t kMaxUploadBytes = 64U * 1024U * 1024U;
                        static constexpr size_t kMaxSmallBodyBytes = 4096U;
                        size_t maxAllowed = isUploadReq ? kMaxUploadBytes : kMaxSmallBodyBytes;

                        // Reject unauthenticated uploads BEFORE buffering body into RAM
                        if (isUploadReq && fPasswordHash.Length() > 0) {
                            BString cookieHdr;
                            int32 ckPos = lowerHdr.FindFirst("\ncookie:");
                            if (ckPos != B_ERROR) {
                                int32 lineStart = ckPos + 8;
                                int32 lineEnd = hdrStr.FindFirst('\n', lineStart);
                                if (lineEnd == B_ERROR) lineEnd = hdrStr.Length();
                                hdrStr.CopyInto(cookieHdr, lineStart, lineEnd - lineStart);
                                cookieHdr.RemoveAll("\r");
                                cookieHdr.Trim();
                            }
                            if (!_IsAuthenticated(cookieHdr)) {
                                const char *errBody = "{\"ok\":false,\"error\":\"Unauthorized\"}";
                                _SendHttpResponse(client, 401, "Unauthorized", "application/json",
                                                  errBody, strlen(errBody));
                                closeConn = true;
                            }
                        }

                        if (!closeConn && contentLength > maxAllowed) {
                            const char *errBody = "{\"ok\":false,\"error\":\"Payload too large\"}";
                            _SendHttpResponse(client, 413, "Payload Too Large", "application/json",
                                              errBody, strlen(errBody));
                            closeConn = true;
                        } else if (!closeConn && client->buffer.size() >= headerEnd + contentLength) {
                            const uint8 *bodyPtr = contentLength > 0
                                ? (client->buffer.data() + headerEnd) : nullptr;
                            closeConn = _ParseHTTP(client, (const char *) client->buffer.data(),
                                                   headerEnd, bodyPtr, contentLength);
                            if (!closeConn) {
                                client->buffer.clear();
                            }
                        }
                    } else if (client->buffer.size() > 65536) {
                        closeConn = true; // Oversized HTTP header
                    }
                } else {
                    // WS Data Parse
                    while (!client->closing && !client->closeAfterFlush) {
                        size_t consumed = _ParseWebSocketFrame(client);
                        if (consumed == 0) break; // Need more data
                        if (consumed <= client->buffer.size()) {
                            client->buffer.erase(client->buffer.begin(), client->buffer.begin() + consumed);
                        }
                        if (client->buffer.empty()) break;
                    }
                    if (client->closing)
                        closeConn = true;
                }

                if (closeConn) {
                    if (!client->sendQueue.empty()) {
                        client->closeAfterFlush = true;
                        if (!_FlushClientLocked(client)) {
                            _RemoveClientLocked(i);
                            clientRemoved = true;
                        }
                        break;
                    }
                    if (!client->closing && client->ssl && client->sslAccepted) {
                        SSL_shutdown(client->ssl);
                    }
                    _RemoveClientLocked(i);
                    clientRemoved = true;
                    break;
                }

                if (client->closeAfterFlush || SSL_pending(client->ssl) <= 0) {
                    break;
                }
            }
        }
    }
    fLock.Unlock();
}

void
NetworkServer::_HandleNewConnection() {
    sockaddr_in clientAddr;
    socklen_t addrLen = sizeof(clientAddr);
    int clientSocket = accept(fServerSocket, (struct sockaddr *) &clientAddr, &addrLen);

    if (clientSocket >= 0) {
        static constexpr int32 kMaxClients = 32;
        if (clientSocket >= FD_SETSIZE) {
            fprintf(stderr, "NetworkServer: rejecting socket %d >= FD_SETSIZE\n", clientSocket);
            close(clientSocket);
            return;
        }

        // Set non-blocking before SSL
        int flags = fcntl(clientSocket, F_GETFL, 0);
        if (flags >= 0) {
            fcntl(clientSocket, F_SETFL, flags | O_NONBLOCK);
        }

        int opt = 1;
        setsockopt(clientSocket, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt));

        fLock.Lock();
        if (fClients.CountItems() >= kMaxClients || !fSSLContext) {
            fLock.Unlock();
            close(clientSocket);
            return;
        }

        SSL *ssl = SSL_new(fSSLContext);
        if (!ssl) {
            fLock.Unlock();
            close(clientSocket);
            return;
        }

        ClientState *client = new ClientState();
        client->socket = clientSocket;
        client->isWebSocket = false;
        client->closing = false;
        client->closeAfterFlush = false;
        client->connectedAt = system_time();
        char ipBuf[INET_ADDRSTRLEN] = "unknown";
        inet_ntop(AF_INET, &clientAddr.sin_addr, ipBuf, sizeof(ipBuf));
        client->peerIp = ipBuf;
        client->lastWriteProgress = client->connectedAt;
        client->ssl = ssl;
        SSL_set_fd(client->ssl, clientSocket);
        client->sslAccepted = false; // Waiting for handshake

        fClients.AddItem(client);
        fLock.Unlock();

        printf("New connection: %d (SSL Pending)\n", clientSocket);
    }
}

namespace {

static int
HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static BString
UrlDecode(const BString &in) {
    BString out;
    const char *s = in.String();
    int32 len = in.Length();
    for (int32 i = 0; i < len; i++) {
        if (s[i] == '%' && i + 2 < len) {
            int hi = HexDigit(s[i + 1]);
            int lo = HexDigit(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                char ch = (char) ((hi << 4) | lo);
                if (ch != '\0') out << ch;
                i += 2;
                continue;
            }
        } else if (s[i] == '+') {
            out << ' ';
            continue;
        }
        out << s[i];
    }
    return out;
}

static BString
ExtractQueryParam(const BString &query, const char *key) {
    BString target;
    target << key << "=";
    int32 pos = 0;
    while (pos < query.Length()) {
        int32 amp = query.FindFirst('&', pos);
        int32 end = (amp == B_ERROR) ? query.Length() : amp;
        BString pair;
        query.CopyInto(pair, pos, end - pos);
        if (pair.StartsWith(target)) {
            BString val;
            pair.CopyInto(val, target.Length(), pair.Length() - target.Length());
            return UrlDecode(val);
        }
        if (amp == B_ERROR) break;
        pos = amp + 1;
    }
    return "";
}

static BString
SanitizeFilename(const BString &raw) {
    BString out;
    const char *s = raw.String();
    int32 len = raw.Length();
    for (int32 i = 0; i < len; i++) {
        unsigned char c = (unsigned char) s[i];
        if (c < 0x20 || c == '/' || c == '\\' || c == 0x7F)
            continue;
        out << (char) c;
    }
    while (out.StartsWith(".")) out.Remove(0, 1);
    out.Trim();
    if (out.Length() > 200) out.Truncate(200);
    return out;
}

static BString
JsonEscape(const char *s) {
    BString out;
    if (!s) return out;
    for (const char *p = s; *p; p++) {
        switch (*p) {
            case '"':  out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\n': out << "\\n";  break;
            case '\r': out << "\\r";  break;
            case '\t': out << "\\t";  break;
            default:
                if ((unsigned char)*p >= 0x20) out << *p;
                break;
        }
    }
    return out;
}

} // namespace

bool
NetworkServer::_IsAuthenticated(const BString &cookieHeader) const {
    if (fPasswordHash.Length() == 0) return true;
    if (cookieHeader.Length() == 0) return false;

    int32 pos = 0;
    while (pos < cookieHeader.Length()) {
        int32 semi = cookieHeader.FindFirst(';', pos);
        int32 end = (semi == B_ERROR) ? cookieHeader.Length() : semi;
        BString pair;
        cookieHeader.CopyInto(pair, pos, end - pos);
        pair.Trim();
        if (pair.StartsWith("hrd_session=")) {
            BString token;
            pair.CopyInto(token, 12, pair.Length() - 12);
            token.Trim();
            if (token.Length() == 64) {
                for (const auto &valid : fValidTokens) {
                    if (valid.size() == (size_t) token.Length()
                        && CRYPTO_memcmp(valid.data(), token.String(), valid.size()) == 0) {
                        return true;
                    }
                }
            }
        }
        if (semi == B_ERROR) break;
        pos = semi + 1;
    }
    return false;
}

BString
NetworkServer::_CreateSessionToken() {
    unsigned char raw[32];
    if (RAND_bytes(raw, sizeof(raw)) != 1) {
        return "";
    }
    char hex[65];
    for (int i = 0; i < 32; i++)
        snprintf(hex + i * 2, 3, "%02x", raw[i]);
    hex[64] = '\0';

    std::string tok(hex);
    fValidTokens.push_back(tok);
    while (fValidTokens.size() > 16)
        fValidTokens.pop_front();
    return BString(hex);
}

void
NetworkServer::_SendHttpResponse(ClientState *client, int statusCode, const char *statusText,
                                 const char *contentType, const void *body, size_t bodyLen,
                                 const char *extraHeaders) {
    if (!client || !client->ssl) return;
    BString header;
    header << "HTTP/1.1 " << statusCode << " " << statusText << "\r\n"
           << "Content-Type: " << contentType << "\r\n"
           << "Cache-Control: no-cache\r\n"
           << "Connection: close\r\n"
           << "Content-Length: " << (uint64) bodyLen << "\r\n";
    if (extraHeaders && extraHeaders[0] != '\0')
        header << extraHeaders;
    header << "\r\n";

    size_t hdrLen = (size_t) header.Length();
    auto respData = std::make_shared<std::vector<uint8>>(hdrLen + bodyLen);
    memcpy(respData->data(), header.String(), hdrLen);
    if (body && bodyLen > 0) {
        memcpy(respData->data() + hdrLen, body, bodyLen);
    }
    client->closeAfterFlush = true;
    _EnqueueClientLocked(client, respData, true);
    if (!client->sendQueue.empty()) {
        _FlushClientLocked(client);
        if (!client->sendQueue.empty()) {
            _WakeSelect();
        }
    }
}

static std::string
GetHomeRootDir() {
    BPath homePath;
    if (find_directory(B_USER_DIRECTORY, &homePath) == B_OK) {
        return std::string(homePath.Path());
    }
    return "/boot/home";
}

bool
NetworkServer::_HandleFileUpload(ClientState *client, const BString &query,
                                 const uint8 *bodyData, size_t bodyLen) {
    BString rawDir = ExtractQueryParam(query, "dir");
    if (rawDir.Length() == 0) rawDir = "Desktop";
    BString rawName = ExtractQueryParam(query, "name");
    std::string safeName = FileBrowserUtils::SanitizeName(rawName.String());
    if (safeName.empty()) {
        const char *msg = "{\"ok\":false,\"error\":\"Invalid filename\"}";
        _SendHttpResponse(client, 400, "Bad Request", "application/json", msg, strlen(msg));
        return true;
    }

    std::string fullPath;
    if (!FileBrowserUtils::ResolveFileInDir(GetHomeRootDir(), rawDir.String(),
                                            safeName, false, fullPath)) {
        const char *msg = "{\"ok\":false,\"error\":\"Invalid destination path\"}";
        _SendHttpResponse(client, 403, "Forbidden", "application/json", msg, strlen(msg));
        return true;
    }

    int fd = open(fullPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        const char *msg = "{\"ok\":false,\"error\":\"Could not create file\"}";
        _SendHttpResponse(client, 500, "Internal Server Error", "application/json", msg, strlen(msg));
        return true;
    }

    if (bodyData && bodyLen > 0) {
        size_t totalWritten = 0;
        while (totalWritten < bodyLen) {
            ssize_t written = write(fd, bodyData + totalWritten, bodyLen - totalWritten);
            if (written < 0) {
                if (errno == EINTR) continue;
                close(fd);
                unlink(fullPath.c_str());
                const char *msg = "{\"ok\":false,\"error\":\"Write failed\"}";
                _SendHttpResponse(client, 500, "Internal Server Error", "application/json", msg, strlen(msg));
                return true;
            }
            totalWritten += (size_t) written;
        }
    }
    close(fd);

    BNotification notif(B_INFORMATION_NOTIFICATION);
    notif.SetGroup("Desktop Sharing");
    notif.SetTitle("Desktop Sharing");
    BString content;
    content.SetToFormat("File received:\n%s", fullPath.c_str());
    notif.SetContent(content);
    notif.Send();

    BString resp;
    resp << "{\"ok\":true,\"name\":\"" << JsonEscape(safeName.c_str())
         << "\",\"bytes\":" << (uint64) bodyLen << "}";
    _SendHttpResponse(client, 200, "OK", "application/json", resp.String(), (size_t) resp.Length());
    return true;
}

bool
NetworkServer::_HandleFileList(ClientState *client, const BString &query) {
    BString rawDir = ExtractQueryParam(query, "dir");
    std::string normRel, fullDir;
    if (!FileBrowserUtils::ResolveDir(GetHomeRootDir(), rawDir.String(), normRel, fullDir)) {
        const char *msg = "{\"ok\":false,\"error\":\"Invalid directory\"}";
        _SendHttpResponse(client, 400, "Bad Request", "application/json", msg, strlen(msg));
        return true;
    }

    struct DirItem {
        std::string name;
        bool isDir;
        int64 size;
    };
    std::vector<DirItem> items;

    BDirectory dir(fullDir.c_str());
    if (dir.InitCheck() == B_OK) {
        BEntry entry;
        while (dir.GetNextEntry(&entry, false) == B_OK && items.size() < 400) {
            if (entry.IsSymLink()) continue;
            bool isDir = entry.IsDirectory();
            bool isFile = entry.IsFile();
            if (!isDir && !isFile) continue;

            char name[B_FILE_NAME_LENGTH];
            if (entry.GetName(name) != B_OK || name[0] == '.') continue;
            off_t sz = 0;
            if (isFile) entry.GetSize(&sz);
            items.push_back({name, isDir, (int64)sz});
        }
    }

    std::sort(items.begin(), items.end(), [](const DirItem &a, const DirItem &b) {
        if (a.isDir != b.isDir) return a.isDir > b.isDir;
        return a.name < b.name;
    });

    std::string parentRel = FileBrowserUtils::ParentRelDir(normRel);
    BString json;
    json << "{\"dir\":\"" << JsonEscape(normRel.c_str())
         << "\",\"parent\":\"" << JsonEscape(parentRel.c_str())
         << "\",\"entries\":[";
    for (size_t i = 0; i < items.size(); i++) {
        if (i > 0) json << ",";
        json << "{\"name\":\"" << JsonEscape(items[i].name.c_str())
             << "\",\"isDir\":" << (items[i].isDir ? "true" : "false")
             << ",\"size\":" << items[i].size << "}";
    }
    json << "]}";
    _SendHttpResponse(client, 200, "OK", "application/json", json.String(), (size_t) json.Length());
    return true;
}

bool
NetworkServer::_HandleFileDownload(ClientState *client, const BString &query) {
    BString rawDir = ExtractQueryParam(query, "dir");
    if (rawDir.Length() == 0) rawDir = "Desktop";
    BString rawName = ExtractQueryParam(query, "name");
    std::string safeName = FileBrowserUtils::SanitizeName(rawName.String());
    std::string fullPath;
    if (safeName.empty()
        || !FileBrowserUtils::ResolveFileInDir(GetHomeRootDir(), rawDir.String(),
                                               safeName, true, fullPath)) {
        const char *msg = "404 Not Found";
        _SendHttpResponse(client, 404, "Not Found", "text/plain", msg, strlen(msg));
        return true;
    }

    int fd = open(fullPath.c_str(), O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        const char *msg = "404 Not Found";
        _SendHttpResponse(client, 404, "Not Found", "text/plain", msg, strlen(msg));
        return true;
    }

    struct stat st;
    static constexpr off_t kMaxDownloadBytes = 64LL * 1024LL * 1024LL;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > kMaxDownloadBytes) {
        close(fd);
        const char *msg = "403 Forbidden";
        _SendHttpResponse(client, 403, "Forbidden", "text/plain", msg, strlen(msg));
        return true;
    }

    size_t fileSize = (size_t) st.st_size;
    std::vector<uint8> fileBuf(fileSize);
    size_t totalRead = 0;
    while (totalRead < fileSize) {
        ssize_t n = read(fd, fileBuf.data() + totalRead, fileSize - totalRead);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            const char *msg = "500 Read Error";
            _SendHttpResponse(client, 500, "Internal Server Error", "text/plain", msg, strlen(msg));
            return true;
        }
        if (n == 0) break;
        totalRead += (size_t) n;
    }
    close(fd);

    BString headerName(safeName.c_str());
    headerName.RemoveAll("\"");
    headerName.RemoveAll(";");
    headerName.RemoveAll("\r");
    headerName.RemoveAll("\n");

    BString extra;
    extra << "Content-Disposition: attachment; filename=\"" << headerName << "\"\r\n";
    _SendHttpResponse(client, 200, "OK", "application/octet-stream",
                      fileBuf.data(), totalRead, extra.String());
    return true;
}

bool
NetworkServer::_ParseHTTP(ClientState *client, const char *headerData, size_t headerLen,
                          const uint8 *bodyData, size_t bodyLen) {
    BString request(headerData, (int32) headerLen);

    // Split into lines
    int32 pos = 0;
    BString line;
    int32 lineEnd = request.FindFirst("\n", pos);

    BString method;
    BString rawPath;
    bool isUpgrade = false;
    BString wsKey = "";
    BString cookieHeader = "";

    int lineCount = 0;
    while (lineEnd != B_ERROR) {
        line.SetTo(request.String() + pos, lineEnd - pos);
        line.RemoveAll("\r"); // Remove CR

        if (lineCount == 0) {
            int32 firstSpace = line.FindFirst(" ");
            int32 secondSpace = line.FindFirst(" ", firstSpace + 1);
            if (firstSpace != B_ERROR && secondSpace != B_ERROR) {
                line.CopyInto(method, 0, firstSpace);
                line.CopyInto(rawPath, firstSpace + 1, secondSpace - firstSpace - 1);
            }
        } else {
            BString lowerLine = line;
            lowerLine.ToLower();

            if (lowerLine.FindFirst("upgrade:") == 0) {
                if (lowerLine.FindFirst("websocket") != B_ERROR) {
                    isUpgrade = true;
                }
            } else if (lowerLine.FindFirst("sec-websocket-key:") == 0) {
                int32 colonPos = line.FindFirst(":");
                if (colonPos != B_ERROR) {
                    wsKey.SetTo(line.String() + colonPos + 1);
                    wsKey.Trim();
                }
            } else if (lowerLine.FindFirst("cookie:") == 0) {
                int32 colonPos = line.FindFirst(":");
                if (colonPos != B_ERROR) {
                    cookieHeader.SetTo(line.String() + colonPos + 1);
                    cookieHeader.Trim();
                }
            }
        }

        pos = lineEnd + 1;
        lineEnd = request.FindFirst("\n", pos);
        lineCount++;
    }

    BString path = rawPath;
    BString query;
    int32 qPos = path.FindFirst("?");
    if (qPos != B_ERROR) {
        path.CopyInto(query, qPos + 1, path.Length() - qPos - 1);
        path.Truncate(qPos);
    }

    // Auth status API (always accessible)
    if (method == "GET" && path == "/api/auth/status") {
        bool authReq = (fPasswordHash.Length() > 0);
        bool authed = _IsAuthenticated(cookieHeader);
        BString body;
        body << "{\"authRequired\":" << (authReq ? "true" : "false")
             << ",\"authenticated\":" << (authed ? "true" : "false") << "}";
        _SendHttpResponse(client, 200, "OK", "application/json", body.String(), (size_t) body.Length());
        return true;
    }

    // Auth login API
    if (method == "POST" && path == "/api/auth") {
        bigtime_t now = system_time();
        if (fAuthLockoutUntil > now) {
            const char *resp = "{\"ok\":false,\"error\":\"Too many attempts, please wait\"}";
            _SendHttpResponse(client, 429, "Too Many Requests", "application/json", resp, strlen(resp));
            return true;
        }

        BString candidate;
        if (bodyData && bodyLen > 0 && bodyLen <= 512) {
            candidate.SetTo((const char *) bodyData, (int32) bodyLen);
        }
        bool ok = (fPasswordHash.Length() == 0);
        if (!ok && candidate.Length() > 0) {
            ok = Settings::VerifyPasswordHash(candidate.String(), fPasswordHash.String());
        }
        if (ok) {
            fFailedAuthCount = 0;
            fAuthLockoutUntil = 0;
            BString token = _CreateSessionToken();
            if (token.Length() == 0) {
                const char *resp = "{\"ok\":false,\"error\":\"Token generation failed\"}";
                _SendHttpResponse(client, 500, "Internal Server Error", "application/json", resp, strlen(resp));
                return true;
            }
            BString extra;
            extra << "Set-Cookie: hrd_session=" << token
                  << "; HttpOnly; Secure; SameSite=Strict; Path=/\r\n";
            const char *resp = "{\"ok\":true}";
            _SendHttpResponse(client, 200, "OK", "application/json", resp, strlen(resp), extra.String());
        } else {
            fFailedAuthCount++;
            if (fFailedAuthCount >= 5) {
                int32 shift = fFailedAuthCount - 5;
                if (shift > 6) shift = 6;
                bigtime_t backoffSec = (bigtime_t)1 << shift;
                if (backoffSec > 60) backoffSec = 60;
                fAuthLockoutUntil = now + backoffSec * 1000000LL;

                if (fFailedAuthCount == 5) {
                    BNotification alertNotif(B_IMPORTANT_NOTIFICATION);
                    alertNotif.SetGroup("Desktop Sharing");
                    alertNotif.SetTitle("Login temporarily locked");
                    BString alertBody;
                    alertBody.SetToFormat("Too many invalid password attempts from %s.",
                                          client->peerIp.empty() ? "unknown" : client->peerIp.c_str());
                    alertNotif.SetContent(alertBody);
                    alertNotif.Send();
                }
            }
            const char *resp = "{\"ok\":false,\"error\":\"Invalid password\"}";
            _SendHttpResponse(client, 401, "Unauthorized", "application/json", resp, strlen(resp));
        }
        return true;
    }

    // Protected File Transfer APIs
    if (path == "/api/upload" && method == "POST") {
        if (!_IsAuthenticated(cookieHeader)) {
            const char *resp = "{\"ok\":false,\"error\":\"Unauthorized\"}";
            _SendHttpResponse(client, 401, "Unauthorized", "application/json", resp, strlen(resp));
            return true;
        }
        return _HandleFileUpload(client, query, bodyData, bodyLen);
    }

    if (path == "/api/files" && method == "GET") {
        if (!_IsAuthenticated(cookieHeader)) {
            const char *resp = "{\"ok\":false,\"error\":\"Unauthorized\"}";
            _SendHttpResponse(client, 401, "Unauthorized", "application/json", resp, strlen(resp));
            return true;
        }
        return _HandleFileList(client, query);
    }

    if (path == "/api/download" && method == "GET") {
        if (!_IsAuthenticated(cookieHeader)) {
            const char *resp = "Unauthorized";
            _SendHttpResponse(client, 401, "Unauthorized", "text/plain", resp, strlen(resp));
            return true;
        }
        return _HandleFileDownload(client, query);
    }

    if (isUpgrade && wsKey.Length() > 0) {
        if (method != "GET" || (path != "/ws" && path != "/")) {
            const char *msg = "404 Not Found";
            _SendHttpResponse(client, 404, "Not Found", "text/plain", msg, strlen(msg));
            return true;
        }
        if (!_IsAuthenticated(cookieHeader)) {
            const char *msg = "Unauthorized";
            _SendHttpResponse(client, 401, "Unauthorized", "text/plain", msg, strlen(msg));
            return true;
        }

        printf("Performing WebSocket Handshake...\n");
        BString response = _MakeWebSocketResponse(wsKey.String());

        auto handshakeData = std::make_shared<std::vector<uint8>>(
            reinterpret_cast<const uint8 *>(response.String()),
            reinterpret_cast<const uint8 *>(response.String()) + response.Length());
        _EnqueueClientLocked(client, handshakeData, true);

        // Mark as upgraded
        client->isWebSocket = true;
        fWebSocketClientCount++;

        // Send Welcome Message (Init Config) immediately after 101 handshake
        if (fWelcomeMessage.Length() > 0) {
            uint8 headerBuf[16];
            size_t headerLen = NetworkUtils::MakeWebSocketHeader(fWelcomeMessage.Length(), headerBuf, 0x01); // Text

            auto welcome = std::make_shared<std::vector<uint8>>(headerLen + fWelcomeMessage.Length());
            memcpy(welcome->data(), headerBuf, headerLen);
            memcpy(welcome->data() + headerLen, fWelcomeMessage.String(), fWelcomeMessage.Length());
            _EnqueueClientLocked(client, welcome, true);
        }

        _FlushClientLocked(client);
        if (!client->sendQueue.empty()) {
            _WakeSelect();
        }

        if (fTarget.IsValid()) {
            fTarget.SendMessage(MSG_CLIENTS_CONNECTED);
        }

        BNotification connNotif(B_INFORMATION_NOTIFICATION);
        connNotif.SetGroup("Desktop Sharing");
        connNotif.SetTitle("Remote session started");
        BString connBody;
        int32 activeCount = fWebSocketClientCount.load();
        connBody.SetToFormat("Browser connected from %s (%" B_PRId32 " active).",
                             client->peerIp.empty() ? "unknown" : client->peerIp.c_str(),
                             activeCount);
        connNotif.SetContent(connBody);
        connNotif.Send();
        return false; // Keep open
    } else {
        // Static File Serving
        if (method != "GET") {
            const char *msg = "405 Method Not Allowed";
            _SendHttpResponse(client, 405, "Method Not Allowed", "text/plain", msg, strlen(msg));
            return true;
        }

        // Default to index.html
        if (path == "/" || path.Length() == 0) path = "/index.html";

        // Security: Strict allowlist of static asset filenames (prevents serving server binary/config)
        if (!FileBrowserUtils::IsAllowedStaticAsset(path.String())) {
            const char *msg = "404 Not Found";
            _SendHttpResponse(client, 404, "Not Found", "text/plain", msg, strlen(msg));
            return true;
        }

        // Resolve Path relative to executable (traversing boot/launch symlinks),
        // with fallback to the standard Haiku package install directory in case
        // pkgman replaced the package while the server was already running.
        app_info info;
        BPath filePath;
        int fd = -1;
        if (be_app->GetAppInfo(&info) == B_OK) {
            BEntry appEntry(&info.ref, true);
            if (appEntry.GetPath(&filePath) == B_OK
                && filePath.GetParent(&filePath) == B_OK
                && filePath.Append(path.String() + 1) == B_OK) {
                fd = open(filePath.Path(), O_RDONLY | O_NOFOLLOW);
            }
        }
        if (fd < 0) {
            filePath.SetTo("/boot/system/apps/HaikuRemoteDesktop");
            filePath.Append(path.String() + 1);
            fd = open(filePath.Path(), O_RDONLY | O_NOFOLLOW);
        }
        struct stat st;
        static constexpr off_t kMaxStaticBytes = 16LL * 1024LL * 1024LL;
        if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode)
            && st.st_size >= 0 && st.st_size <= kMaxStaticBytes) {
            size_t fileSize = (size_t) st.st_size;
            std::vector<uint8> fileBuf(fileSize);
            size_t totalRead = 0;
            while (totalRead < fileSize) {
                ssize_t n = read(fd, fileBuf.data() + totalRead, fileSize - totalRead);
                if (n < 0) {
                    if (errno == EINTR) continue;
                    break;
                }
                if (n == 0) break;
                totalRead += (size_t) n;
            }
            close(fd);

            const char *mime = "application/octet-stream";
            if (path.EndsWith(".html")) mime = "text/html";
            else if (path.EndsWith(".js")) mime = "application/javascript";
            else if (path.EndsWith(".css")) mime = "text/css";
            else if (path.EndsWith(".wasm")) mime = "application/wasm";
            else if (path.EndsWith(".png")) mime = "image/png";
            else if (path.EndsWith(".svg")) mime = "image/svg+xml";
            else if (path.EndsWith(".ico")) mime = "image/x-icon";
            else if (path.EndsWith(".json")) mime = "application/json";

            printf("Serving '%s' (%zu bytes, %s)\n", filePath.Path(), totalRead, mime);
            _SendHttpResponse(client, 200, "OK", mime, fileBuf.data(), totalRead);
            return true;
        } else {
            if (fd >= 0) close(fd);
            printf("File not found: %s\n", filePath.Path());
            const char *msg = "404 Not Found";
            _SendHttpResponse(client, 404, "Not Found", "text/plain", msg, strlen(msg));
            return true;
        }
    }
}

BString
NetworkServer::_MakeWebSocketResponse(const char *key) {
    BString magic = key;
    magic += "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

    uint8 hash[20]; // SHA1 20 bytes
    NetworkUtils::SHA1((uint8 *) magic.String(), magic.Length(), hash);

    BString acceptKey = NetworkUtils::Base64Encode(hash, 20);

    BString resp;
    resp << "HTTP/1.1 101 Switching Protocols\r\n"
            << "Upgrade: websocket\r\n"
            << "Connection: Upgrade\r\n"
            << "Sec-WebSocket-Accept: " << acceptKey << "\r\n\r\n";

    return resp;
}

size_t
NetworkServer::_ParseWebSocketFrame(ClientState *client) {
    if (client->buffer.empty()) return 0;
    const uint8 *buffer = client->buffer.data();
    size_t bufferLen = client->buffer.size();

    if (bufferLen < 2) return 0; // Incomplete Header

    // Byte 1: FIN(1) rsv(3) opcode(4)
    uint8 b1 = buffer[0];
    bool fin = (b1 & 0x80) != 0;
    uint8 opcode = b1 & 0x0F;

    // Byte 2: Mask(1) PayloadLen(7)
    uint8 b2 = buffer[1];
    bool masked = (b2 & 0x80) != 0;
    uint64 payloadLen = b2 & 0x7F;

    size_t headerSize = 2;

    if (payloadLen == 126) {
        if (bufferLen < 4) return 0;
        uint16 smallLen;
        memcpy(&smallLen, buffer + 2, 2);
        payloadLen = ntohs(smallLen);
        headerSize += 2;
    } else if (payloadLen == 127) {
        if (bufferLen < 10) return 0;
        // Manual Big Endian Unpack for 64-bit
        payloadLen = 0;
        for (int i = 0; i < 8; i++) {
            payloadLen = (payloadLen << 8) | buffer[2 + i];
        }
        headerSize += 8;
    }

    // RFC 6455 §5.1: client-to-server frames MUST be masked
    if (!masked) {
        client->closing = true;
        return 0;
    }

    uint8 maskKey[4];
    if (bufferLen < headerSize + 4) return 0; // Wait for mask key
    memcpy(maskKey, buffer + headerSize, 4);
    headerSize += 4;

    // Safety cap against oversized WebSocket frames (10 MiB)
    if (payloadLen > 10ULL * 1024ULL * 1024ULL) {
        client->closing = true;
        return 0;
    }

    // Check if full payload is available
    if (bufferLen < headerSize + payloadLen) return 0;

    // Extract & unmask payload
    std::vector<uint8> payload((size_t) payloadLen);
    if (payloadLen > 0) {
        memcpy(payload.data(), buffer + headerSize, (size_t) payloadLen);
        for (size_t i = 0; i < (size_t) payloadLen; i++) {
            payload[i] ^= maskKey[i % 4];
        }
    }

    // Handle Packet
    if (fin) {
        _HandleInputPacket(client, opcode, payload.data(), (size_t) payloadLen);
    }

    return headerSize + (size_t) payloadLen;
}

void
NetworkServer::WakeCapture() {
    if (fTarget.IsValid()) {
        fTarget.SendMessage(MSG_WAKE_CAPTURE);
    }
}

void
NetworkServer::SetCaptureWakeState(sem_id captureSem, int32 *idleSleepingFlag,
                                   int32 *inputActiveFlag) {
    fCaptureWakeSem = captureSem;
    fCaptureIdleSleepingFlag = idleSleepingFlag;
    fInputActiveFlag = inputActiveFlag;
}

void
NetworkServer::NotifyInputActivity() {
    if (fInputActiveFlag) {
        atomic_set(fInputActiveFlag, 1);
    }
    if (fCaptureIdleSleepingFlag && fCaptureWakeSem >= 0) {
        if (atomic_get_and_set(fCaptureIdleSleepingFlag, 0) == 1) {
            release_sem_etc(fCaptureWakeSem, 1, B_DO_NOT_RESCHEDULE);
        }
    }
}

void
NetworkServer::SendMessageToTarget(BMessage *msg) {
    if (fTarget.IsValid()) {
        fTarget.SendMessage(msg);
    }
}

void
NetworkServer::SendToClient(ClientState *client, const void *data, size_t len) {
    if (!client || !client->sslAccepted || !data || len == 0) return;
    auto frameData = std::make_shared<std::vector<uint8>>(
        static_cast<const uint8 *>(data),
        static_cast<const uint8 *>(data) + len);
    _EnqueueClientLocked(client, frameData, true);
    _WakeSelect();
}

status_t
NetworkServer::WriteInputPacket(const void *data, size_t size) {
    if (!data || size == 0) return B_BAD_VALUE;

    port_id port = fInputPort;
    if (port < 0) {
        port = find_port("virtual_mouse_input");
        if (port >= 0) fInputPort = port;
    }
    if (port < 0) return B_NAME_NOT_FOUND;

    status_t err = write_port_etc(port, 0, data, size, B_RELATIVE_TIMEOUT, 0);
    if (err == B_BAD_PORT_ID) {
        // VirtualMouse add-on was reloaded (e.g. pkgman upgrade or input_server restart)
        port_id refreshed = find_port("virtual_mouse_input");
        fInputPort = refreshed;
        if (refreshed >= 0) {
            err = write_port_etc(refreshed, 0, data, size, B_RELATIVE_TIMEOUT, 0);
        }
    }
    return err;
}

void
NetworkServer::_HandleInputPacket(ClientState *client, uint8 opcode, const uint8 *data, size_t len) {
    if (opcode == 0x08) {
        // WebSocket Close frame: queue Close reply and mark client for close-after-flush
        if (client && client->ssl && client->sslAccepted) {
            auto closeFrame = std::make_shared<std::vector<uint8>>(
                std::initializer_list<uint8>{0x88, 0x00});
            client->closeAfterFlush = true;
            _EnqueueClientLocked(client, closeFrame, true);
            _FlushClientLocked(client);
            if (!client->sendQueue.empty()) _WakeSelect();
        } else if (client) {
            client->closing = true;
        }
        return;
    }
    if (opcode == 0x09) {
        // WebSocket Ping -> Pong (non-blocking via sendQueue)
        if (client && client->ssl && client->sslAccepted && len <= 125) {
            auto pong = std::make_shared<std::vector<uint8>>(len + 2);
            (*pong)[0] = 0x8A;
            (*pong)[1] = (uint8) len;
            if (len > 0) memcpy(pong->data() + 2, data, len);
            _EnqueueClientLocked(client, pong, true);
            _WakeSelect();
        }
        return;
    }
    if (opcode != 0x02) return; // Only Binary

    // Parse Protobuf
    haiku::remote::InputEvent inputEvent;
    if (!inputEvent.ParseFromArray(data, len)) {
        fprintf(stderr, "NetworkServer: Failed to parse InputEvent proto. Len: %lu\n", len);
        return;
    }

    PacketHandler *handler = PacketHandlerFactory::GetHandler(inputEvent.type());
    if (handler) {
        handler->Handle(this, client, inputEvent);
    } else {
        fprintf(stderr, "NetworkServer: Unknown InputEvent type: %d\n", inputEvent.type());
    }
}

void
NetworkServer::_CheckClipboard() {
    static bigtime_t lastCheck = 0;
    if (system_time() - lastCheck < 1000000) return; // 1s interval
    lastCheck = system_time();

    auto broadcastClipboardEvent = [this](const haiku::remote::InputEvent &event) {
        std::string serialized;
        event.SerializeToString(&serialized);

        uint8 headerBuf[16];
        size_t headerLen = NetworkUtils::MakeWebSocketHeader(serialized.size(), headerBuf, 0x02);

        size_t totalLen = headerLen + serialized.size();
        auto frameData = std::make_shared<std::vector<uint8>>(totalLen);
        memcpy(frameData->data(), headerBuf, headerLen);
        memcpy(frameData->data() + headerLen, serialized.data(), serialized.size());

        bool enqueued = false;
        for (int32 i = 0; i < fClients.CountItems(); i++) {
            ClientState *client = (ClientState *) fClients.ItemAt(i);
            if (client->isWebSocket && client->sslAccepted && !client->closing) {
                _EnqueueClientLocked(client, frameData, true);
                enqueued = true;
            }
        }
        if (enqueued) _WakeSelect();
    };

    if (be_clipboard->Lock()) {
        BMessage *clip = be_clipboard->Data();
        if (clip) {
            // 1. Check PNG image clipboard ("image/png" or archived BBitmap -> PNG)
            const void *pngData = nullptr;
            ssize_t pngLen = 0;
            std::vector<uint8_t> translatedPng;

            if (clip->FindData("image/png", B_MIME_TYPE, &pngData, &pngLen) == B_OK
                && pngData && pngLen > 0) {
                // Direct PNG bytes already on Haiku clipboard
            } else {
                BMessage bmpArchive;
                if (clip->FindMessage("image/x-be-bitmap", &bmpArchive) == B_OK) {
                    const char *className = nullptr;
                    if (bmpArchive.FindString("class", &className) == B_OK
                        && className && strcmp(className, "BBitmap") == 0
                        && !bmpArchive.HasString("add_on")) {
                        BArchivable *arch = instantiate_object(&bmpArchive);
                        BBitmap *bmp = dynamic_cast<BBitmap *>(arch);
                        if (bmp && bmp->InitCheck() == B_OK) {
                            BBitmapStream stream(bmp); // takes ownership of bmp
                            BMallocIO outIo;
                            BTranslatorRoster *roster = BTranslatorRoster::Default();
                            if (roster && roster->Translate(&stream, nullptr, nullptr,
                                                            &outIo, B_PNG_FORMAT) == B_OK
                                && outIo.BufferLength() > 0
                                && outIo.BufferLength() <= ClipboardImageUtils::kMaxClipboardImageBytes) {
                                const auto *buf = static_cast<const uint8_t *>(outIo.Buffer());
                                translatedPng.assign(buf, buf + outIo.BufferLength());
                                pngData = translatedPng.data();
                                pngLen = (ssize_t)translatedPng.size();
                            }
                        } else {
                            delete arch;
                        }
                    }
                }
            }

            if (pngData && pngLen > 0
                && ClipboardImageUtils::IsValidPng(static_cast<const uint8_t *>(pngData), (size_t)pngLen)) {
                uint64 hash = ClipboardImageUtils::ComputeHash(
                    static_cast<const uint8_t *>(pngData), (size_t)pngLen);
                if (hash != fLastClipboardImageHash) {
                    fLastClipboardImageHash = hash;
                    haiku::remote::InputEvent event;
                    event.set_type(haiku::remote::InputEvent::CLIPBOARD);
                    event.mutable_clipboard()->set_image_png(pngData, (size_t)pngLen);
                    event.mutable_clipboard()->set_mime_type("image/png");
                    broadcastClipboardEvent(event);
                }
            }

            // 2. Check plain text clipboard
            const char *text = nullptr;
            ssize_t textLen = 0;
            if (clip->FindData("text/plain", B_MIME_TYPE, (const void **) &text, &textLen) == B_OK
                && text && textLen > 0) {
                BString current(text, textLen);
                if (current != fLastClipboardData) {
                    fLastClipboardData = current;
                    haiku::remote::InputEvent event;
                    event.set_type(haiku::remote::InputEvent::CLIPBOARD);
                    event.mutable_clipboard()->set_text(current.String());
                    event.mutable_clipboard()->set_mime_type("text/plain");
                    broadcastClipboardEvent(event);
                }
            }
        }
        be_clipboard->Unlock();
    }
}