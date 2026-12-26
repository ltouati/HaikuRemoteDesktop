/*
 * ResolutionPacketHandler.cpp
 */
#include "ResolutionPacketHandler.h"
#include "../InputValidation.h"

void
ResolutionPacketHandler::Handle(NetworkServer *server, NetworkServer::ClientState *client,
                                const haiku::remote::InputEvent &event) {
    (void)client;
    if (!event.has_resolution()) return;

    const haiku::remote::ResolutionEvent &resArgs = event.resolution();
    if (!InputValidation::IsValidResolution(resArgs.width(), resArgs.height()))
        return;

    BMessage msg(MSG_CHANGE_RESOLUTION);
    msg.AddInt32("width", resArgs.width());
    msg.AddInt32("height", resArgs.height());

    server->SendMessageToTarget(&msg);
}
