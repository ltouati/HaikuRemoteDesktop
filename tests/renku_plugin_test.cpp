/*
 * renku_plugin_test.cpp
 * Host TDD unit tests for RenkuShell Control Center, Today, and Notification plugins.
 */
#include <cassert>
#include <cstdio>
#include <string>

#include "RenkuPluginUtils.h"

static void testJsonEscape() {
    assert(RenkuPluginUtils::JsonEscape("hello \"world\"\n\\path")
        == "hello \\\"world\\\"\\n\\\\path");
    assert(RenkuPluginUtils::JsonEscape(std::string("a") + '\x01' + "b")
        == "a\\u0001b");
    printf("[PASS] testJsonEscape\n");
}

static void testControlCenterToggleJson() {
    std::string off = RenkuPluginUtils::BuildControlCenterToggleJson(false, 0, 8443, "h264");
    assert(off.find("\"title\":\"Remote Desktop\"") != std::string::npos);
    assert(off.find("\"kind\":\"toggle\"") != std::string::npos);
    assert(off.find("\"active\":false") != std::string::npos);
    assert(off.find("\"subtitle\":\"Off\"") != std::string::npos);
    assert(off.find("\"icon\":\"video\"") != std::string::npos);

    std::string ready = RenkuPluginUtils::BuildControlCenterToggleJson(true, 0, 8443, "h264");
    assert(ready.find("\"active\":true") != std::string::npos);
    assert(ready.find("Ready") != std::string::npos);
    assert(ready.find(":8443") != std::string::npos);
    assert(ready.find("#2563eb") != std::string::npos);

    std::string live = RenkuPluginUtils::BuildControlCenterToggleJson(true, 2, 8443, "vp9");
    assert(live.find("\"active\":true") != std::string::npos);
    assert(live.find("2 clients") != std::string::npos);
    assert(live.find("VP9") != std::string::npos);
    assert(live.find("#16a34a") != std::string::npos);

    printf("[PASS] testControlCenterToggleJson\n");
}

static void testCopyUrlAndTodayCards() {
    std::string urlAct = RenkuPluginUtils::BuildCopyUrlActionJson(true, "https://192.168.86.33:8443");
    assert(urlAct.find("\"kind\":\"action\"") != std::string::npos);
    assert(urlAct.find("https://192.168.86.33:8443") != std::string::npos);

    std::string urlOff = RenkuPluginUtils::BuildCopyUrlActionJson(false, "");
    assert(urlOff.find("\"subtitle\":\"Service stopped\"") != std::string::npos);

    std::string todayLive = RenkuPluginUtils::BuildTodayCardJson(true, 1, "https://192.168.86.33:8443", "h264");
    assert(todayLive.find("\"title\":\"Remote Desktop\"") != std::string::npos);
    assert(todayLive.find("\"surface\":\"today\"") != std::string::npos);
    assert(todayLive.find("\"value_label\":\"1 live\"") != std::string::npos);
    assert(todayLive.find("H264") != std::string::npos);

    printf("[PASS] testCopyUrlAndTodayCards\n");
}

static void testNotificationCustomizer() {
    std::string input =
        "["
        "{\"id\":101,\"group\":\"Remote Desktop\",\"title\":\"Remote session started\",\"content\":\"Browser connected from 192.168.86.10 (1 active).\"},"
        "{\"id\":102,\"group\":\"Remote Desktop\",\"title\":\"Login temporarily locked\",\"content\":\"Too many invalid password attempts from 10.0.0.5.\"},"
        "{\"id\":103,\"group\":\"Remote Desktop\",\"title\":\"Remote Desktop\",\"content\":\"File received:\\n/boot/home/Desktop/notes.txt\"},"
        "{\"id\":104,\"group\":\"Mail\",\"title\":\"Hello\",\"content\":\"Unrelated notification\"}"
        "]";

    std::string out = RenkuPluginUtils::CustomizeNotificationsJson(input);
    assert(out.find("\"id\":101") != std::string::npos);
    assert(out.find("\"badge\":\"LIVE\"") != std::string::npos);
    assert(out.find("\"id\":\"stop-sharing\"") != std::string::npos);

    assert(out.find("\"id\":102") != std::string::npos);
    assert(out.find("\"badge\":\"SECURITY\"") != std::string::npos);
    assert(out.find("\"#dc2626\"") != std::string::npos);

    assert(out.find("\"id\":103") != std::string::npos);
    assert(out.find("\"badge\":\"FILE\"") != std::string::npos);
    assert(out.find("\"id\":\"open-folder\"") != std::string::npos);

    // Unrelated Mail notification must not be modified
    assert(out.find("\"id\":104") == std::string::npos);

    printf("[PASS] testNotificationCustomizer\n");
}

int main() {
    testJsonEscape();
    testControlCenterToggleJson();
    testCopyUrlAndTodayCards();
    testNotificationCustomizer();
    return 0;
}
