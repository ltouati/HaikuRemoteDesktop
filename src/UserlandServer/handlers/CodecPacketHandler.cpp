/*
 * CodecPacketHandler.cpp
 */
#include "CodecPacketHandler.h"
#include "../InputValidation.h"

void
CodecPacketHandler::Handle(NetworkServer *server, NetworkServer::ClientState *client,
                           const haiku::remote::InputEvent &event) {
    (void)client;
    if (!event.has_codec()) return;

    const haiku::remote::CodecChangeEvent &args = event.codec();
    if (!InputValidation::IsAllowedCodec(args.codec().c_str()))
        return;

    BMessage msg(MSG_CHANGE_CODEC);
    msg.AddString("codec", args.codec().c_str());

    server->SendMessageToTarget(&msg);
}
