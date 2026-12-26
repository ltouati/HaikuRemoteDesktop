/*
 * QualityPacketHandler.h
 */
#ifndef QUALITY_PACKET_HANDLER_H
#define QUALITY_PACKET_HANDLER_H

#include "PacketHandler.h"

class QualityPacketHandler : public PacketHandler {
public:
    virtual void Handle(NetworkServer *server, NetworkServer::ClientState *client,
                        const haiku::remote::InputEvent &event);
};

#endif // QUALITY_PACKET_HANDLER_H
