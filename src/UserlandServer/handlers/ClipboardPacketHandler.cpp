/*
 * ClipboardPacketHandler.cpp
 */
#include "ClipboardPacketHandler.h"
#include "ClipboardImageUtils.h"
#include <Message.h>
#include <stdio.h>

void
ClipboardPacketHandler::Handle(NetworkServer *server, NetworkServer::ClientState *client,
                               const haiku::remote::InputEvent &event) {
    (void)client;
    if (!event.has_clipboard())
        return;

    const haiku::remote::ClipboardEvent &clip = event.clipboard();

    if (!clip.image_png().empty()) {
        const auto *bytes = reinterpret_cast<const uint8_t *>(clip.image_png().data());
        const size_t len = clip.image_png().size();
        if (!ClipboardImageUtils::IsValidPng(bytes, len)) {
            fprintf(stderr, "ClipboardPacketHandler: rejected invalid PNG (%zu bytes)\n", len);
            return;
        }
        uint64_t hash = ClipboardImageUtils::ComputeHash(bytes, len);
        server->SetLastClipboardImageHash(hash);

        BMessage msg(MSG_CLIPBOARD_EVENT);
        msg.AddData("image_png", B_MIME_TYPE, bytes, len);
        server->SendMessageToTarget(&msg);
        return;
    }

    if (!clip.text().empty()) {
        server->SetLastClipboardText(clip.text().c_str());
        BMessage msg(MSG_CLIPBOARD_EVENT);
        msg.AddString("text", clip.text().c_str());
        server->SendMessageToTarget(&msg);
    }
}
