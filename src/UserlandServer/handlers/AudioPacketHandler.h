#ifndef AUDIO_PACKET_HANDLER_H
#define AUDIO_PACKET_HANDLER_H

#include "PacketHandler.h"

class AudioPacketHandler : public PacketHandler {
public:
    virtual void Handle(NetworkServer *server, NetworkServer::ClientState *client,
                        const haiku::remote::InputEvent &event) override;
};

#endif // AUDIO_PACKET_HANDLER_H
