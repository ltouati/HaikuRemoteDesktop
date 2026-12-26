/*
 * PingPacketHandler.cpp
 */
#include "PingPacketHandler.h"
#include <cstdlib>
#include <vector>

void
PingPacketHandler::Handle(NetworkServer *server, NetworkServer::ClientState *client,
                          const haiku::remote::InputEvent &event) {
    if (!event.has_ping()) return;

    const haiku::remote::PingEvent &pingMsg = event.ping();
    int32 rtt = pingMsg.last_rtt();

    if (rtt >= 0 && rtt <= 60000) {
        int32 oldBitrate = server->GetBitrate();
        int32 newBitrate = server->AdaptBitrateForRtt(rtt);

        if (abs(newBitrate - oldBitrate) > 50) {
            BMessage msg(MSG_UPDATE_BITRATE);
            msg.AddInt32("bitrate", newBitrate);
            server->SendMessageToTarget(&msg);
        }
    }

    // Echo only the minimal PING event (prevents bandwidth/memory amplification)
    haiku::remote::InputEvent pong;
    pong.set_type(haiku::remote::InputEvent::PING);
    pong.mutable_ping()->CopyFrom(pingMsg);

    std::string serialized;
    if (!pong.SerializeToString(&serialized) || serialized.size() > 1024)
        return;

    std::vector<uint8> frame;
    frame.reserve(4 + serialized.size());
    frame.push_back(0x82); // Binary frame
    if (serialized.size() < 126) {
        frame.push_back((uint8)serialized.size());
    } else {
        frame.push_back(126);
        frame.push_back((uint8)((serialized.size() >> 8) & 0xFF));
        frame.push_back((uint8)(serialized.size() & 0xFF));
    }
    frame.insert(frame.end(), serialized.begin(), serialized.end());

    server->SendToClient(client, frame.data(), frame.size());
}
