/*
 * FpsPacketHandler.cpp
 */
#include "FpsPacketHandler.h"
#include "../NetworkServer.h"
#include <stdio.h>

FpsPacketHandler::FpsPacketHandler() = default;

FpsPacketHandler::~FpsPacketHandler() = default;

void
FpsPacketHandler::Handle(NetworkServer *server, NetworkServer::ClientState *client,
                         const haiku::remote::InputEvent &event) {
    (void)client;
    if (event.type() != haiku::remote::InputEvent::FPS || !event.has_fps()) return;

    const haiku::remote::FpsChangeEvent &fpsEvent = event.fps();
    int32 fps = fpsEvent.fps();
    if (fps < 1) fps = 1;
    if (fps > 120) fps = 120;

    printf("FPS Change Request: %ld\n", (long)fps);

    BMessage msg(MSG_CHANGE_FPS);
    msg.AddInt32("fps", fps);

    server->SendMessageToTarget(&msg);
}
