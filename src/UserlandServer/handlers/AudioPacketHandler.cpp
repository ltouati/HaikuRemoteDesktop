#include "AudioPacketHandler.h"
#include <Message.h>
#include <stdio.h>

void
AudioPacketHandler::Handle(NetworkServer *server, NetworkServer::ClientState *client,
                           const haiku::remote::InputEvent &event) {
    (void)client;
    if (!event.has_audio())
        return;

    bool enabled = event.audio().enabled();
    printf("Audio Toggle Request: %s\n", enabled ? "enabled" : "muted");

    BMessage msg(MSG_TOGGLE_AUDIO);
    msg.AddBool("enabled", enabled);
    server->SendMessageToTarget(&msg);
}
