/*
 * MousePacketHandler.cpp
 */
#include "MousePacketHandler.h"
#include "../InputValidation.h"
#include <OS.h>
#include <string.h>

void
MousePacketHandler::Handle(NetworkServer *server, NetworkServer::ClientState *client,
                           const haiku::remote::InputEvent &event) {
    (void)client;
    if (!event.has_mouse())
        return;

    const haiku::remote::MouseEvent &mouse = event.mouse();

    input_packet driverEvent;
    memset(&driverEvent, 0, sizeof(driverEvent));

    driverEvent.type = PACKET_MOUSE;
    driverEvent.data.mouse.x = InputValidation::ClampUnitCoord(mouse.x(), 0.5f);
    driverEvent.data.mouse.y = InputValidation::ClampUnitCoord(mouse.y(), 0.5f);
    driverEvent.data.mouse.buttons = mouse.buttons();
    driverEvent.data.mouse.wheel_x = InputValidation::ClampWheelDelta(mouse.wheel_x());
    driverEvent.data.mouse.wheel_y = InputValidation::ClampWheelDelta(mouse.wheel_y());

    server->SetCursor(driverEvent.data.mouse.x, driverEvent.data.mouse.y);
    server->WriteInputPacket(&driverEvent, sizeof(driverEvent));
    server->NotifyInputActivity();
}
