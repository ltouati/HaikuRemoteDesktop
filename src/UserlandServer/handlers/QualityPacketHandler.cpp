/*
 * QualityPacketHandler.cpp
 */
#include "QualityPacketHandler.h"
#include <stdio.h>

void
QualityPacketHandler::Handle(NetworkServer *server, NetworkServer::ClientState *client,
                             const haiku::remote::InputEvent &event) {
    if (!event.has_quality()) return;

    const haiku::remote::QualityEvent &q = event.quality();
    if (!q.preset().empty()) {
        server->SetQualityPreset(q.preset().c_str());
    }
    server->SetManualBitrate(q.manual_bitrate_kbps());

    int32 effectiveBitrate = server->GetBitrate();
    printf("Quality Update: preset='%s', manual=%d kbps -> effective=%d kbps (keyframe=%d)\n",
           q.preset().c_str(), q.manual_bitrate_kbps(), effectiveBitrate,
           q.request_keyframe() ? 1 : 0);

    BMessage msg(MSG_UPDATE_QUALITY);
    msg.AddInt32("bitrate", effectiveBitrate);
    msg.AddBool("request_keyframe", q.request_keyframe());
    server->SendMessageToTarget(&msg);
}
