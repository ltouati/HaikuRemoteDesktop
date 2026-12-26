/*
 * RenkuPluginMain.cpp
 * Lightweight native Haiku plugin helper for RenkuShell:
 *   PLUGIN_MODE == 1 : Control Center "Desktop Sharing" toggle tile
 *   PLUGIN_MODE == 2 : Control Center "Copy Sharing URL" action tile
 *   PLUGIN_MODE == 3 : Notification Center Today status card
 *   PLUGIN_MODE == 4 : Notification Center dynamic customizer
 */
#include "RenkuPluginUtils.h"

#include <Clipboard.h>
#include <Entry.h>
#include <FindDirectory.h>
#include <Message.h>
#include <Messenger.h>
#include <OS.h>
#include <Path.h>
#include <Roster.h>
#include <String.h>

#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>

#ifndef PLUGIN_MODE
#define PLUGIN_MODE 1
#endif

static const char *kServerSignature = "application/x-vnd.Haiku-ScreenCaster";
static const char *kServerBinaryPath = "/boot/system/apps/HaikuRemoteDesktop/HaikuRemoteDesktop";
static const char *kPrefsBinaryPath = "/boot/system/preferences/HaikuRemoteDesktopPreferences";
static const uint32 kMsgQueryStatus = 'QSTS';

struct ServerStatus {
    bool running = false;
    int32 clients = 0;
    uint16 port = 8443;
    std::string url;
    std::string codec = "h264";
};

static ServerStatus
QueryServerStatus() {
    ServerStatus st;
    BMessenger srv(kServerSignature);
    if (!srv.IsValid()) {
        return st;
    }
    st.running = true;
    BMessage req(kMsgQueryStatus);
    BMessage reply;
    if (srv.SendMessage(&req, &reply, 200000, 200000) == B_OK) {
        int32 clients = 0;
        if (reply.FindInt32("clients", &clients) == B_OK)
            st.clients = clients;
        int32 port = 8443;
        if (reply.FindInt32("port", &port) == B_OK && port > 0 && port <= 65535)
            st.port = (uint16)port;
        const char *url = nullptr;
        if (reply.FindString("url", &url) == B_OK && url)
            st.url = url;
        const char *codec = nullptr;
        if (reply.FindString("codec", &codec) == B_OK && codec)
            st.codec = codec;
    }
    return st;
}

static void
LaunchPathOrSignature(const char *path, const char *sig) {
    BRoster roster;
    entry_ref ref;
    if (path && get_ref_for_path(path, &ref) == B_OK) {
        if (roster.Launch(&ref) == B_OK) return;
    }
    if (sig) {
        roster.Launch(sig);
    }
}

static void
CopyTextToClipboard(const std::string &text) {
    if (text.empty()) return;
    BClipboard clip("system");
    if (clip.Lock()) {
        clip.Clear();
        BMessage *data = clip.Data();
        if (data) {
            data->AddData("text/plain", B_MIME_TYPE, text.data(), (ssize_t)text.size());
            clip.Commit();
        }
        clip.Unlock();
    }
}

static void
OpenDesktopInTracker() {
    BPath desktopPath;
    if (find_directory(B_DESKTOP_DIRECTORY, &desktopPath) != B_OK) {
        desktopPath.SetTo("/boot/home/Desktop");
    }
    entry_ref ref;
    if (get_ref_for_path(desktopPath.Path(), &ref) == B_OK) {
        BMessage openMsg(B_REFS_RECEIVED);
        openMsg.AddRef("refs", &ref);
        BRoster roster;
        roster.Launch("application/x-vnd.Be-TRAK", &openMsg);
    }
}

int
main(int argc, char **argv) {
    const bool isAction = (argc >= 3 && std::strcmp(argv[1], "--action") == 0);
    const char *actionName = isAction ? argv[2] : "";

#if PLUGIN_MODE == 1
    // Control Center: Desktop Sharing Toggle
    if (isAction && std::strcmp(actionName, "toggle") == 0) {
        BMessenger srv(kServerSignature);
        if (srv.IsValid()) {
            srv.SendMessage(B_QUIT_REQUESTED);
            snooze(250000);
        } else {
            LaunchPathOrSignature(kServerBinaryPath, kServerSignature);
            snooze(350000);
        }
    }
    ServerStatus st = QueryServerStatus();
    std::string json = RenkuPluginUtils::BuildControlCenterToggleJson(
        st.running, st.clients, st.port, st.codec);
    std::printf("%s\n", json.c_str());
    return 0;

#elif PLUGIN_MODE == 2
    // Control Center: Copy Sharing URL Action
    ServerStatus st = QueryServerStatus();
    if (isAction && std::strcmp(actionName, "trigger") == 0) {
        if (st.running && !st.url.empty()) {
            CopyTextToClipboard(st.url);
        } else {
            LaunchPathOrSignature(kPrefsBinaryPath, nullptr);
        }
    }
    std::string json = RenkuPluginUtils::BuildCopyUrlActionJson(st.running, st.url);
    std::printf("%s\n", json.c_str());
    return 0;

#elif PLUGIN_MODE == 3
    // Notification Center: Today Status Card
    if (isAction && std::strcmp(actionName, "trigger") == 0) {
        LaunchPathOrSignature(kPrefsBinaryPath, nullptr);
    }
    ServerStatus st = QueryServerStatus();
    std::string json = RenkuPluginUtils::BuildTodayCardJson(
        st.running, st.clients, st.url, st.codec);
    std::printf("%s\n", json.c_str());
    return 0;

#elif PLUGIN_MODE == 4
    // Notification Center: Dynamic Notification Customizer
    if (isAction) {
        if (std::strcmp(actionName, "stop-sharing") == 0) {
            BMessenger srv(kServerSignature);
            if (srv.IsValid()) {
                srv.SendMessage(B_QUIT_REQUESTED);
            }
            std::printf("{\"dismiss\":true}\n");
            return 0;
        }
        if (std::strcmp(actionName, "open-prefs") == 0) {
            LaunchPathOrSignature(kPrefsBinaryPath, nullptr);
            std::printf("{\"dismiss\":false}\n");
            return 0;
        }
        if (std::strcmp(actionName, "open-folder") == 0) {
            OpenDesktopInTracker();
            std::printf("{\"dismiss\":false}\n");
            return 0;
        }
        std::printf("{\"dismiss\":false}\n");
        return 0;
    }

    if (argc >= 2 && std::strcmp(argv[1], "--customize") == 0) {
        std::string input;
        input.reserve(4096);
        char buf[4096];
        size_t total = 0;
        static constexpr size_t kMaxStdinBytes = 64U * 1024U;
        while (total < kMaxStdinBytes) {
            size_t n = std::fread(buf, 1, std::min(sizeof(buf), kMaxStdinBytes - total), stdin);
            if (n == 0) break;
            input.append(buf, n);
            total += n;
        }
        std::string out = RenkuPluginUtils::CustomizeNotificationsJson(input);
        std::printf("%s\n", out.c_str());
        return 0;
    }

    std::printf("[]\n");
    return 0;
#endif
}
