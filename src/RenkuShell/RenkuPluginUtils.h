/*
 * RenkuPluginUtils.h
 * Pure, host-testable JSON builders and notification customizer for RenkuShell SDK.
 */
#ifndef RENKU_PLUGIN_UTILS_H
#define RENKU_PLUGIN_UTILS_H

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace RenkuPluginUtils {

inline std::string
JsonEscape(const std::string &in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (unsigned char c : in) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
                break;
        }
    }
    return out;
}

inline std::string
FormatCodecUpper(const std::string &codec) {
    if (codec.empty()) return "H264";
    std::string out = codec;
    for (char &c : out) {
        c = (char)std::toupper((unsigned char)c);
    }
    return out;
}

inline std::string
BuildControlCenterToggleJson(bool running, int32_t clients, uint16_t port,
                             const std::string &codec) {
    std::string subtitle;
    std::string accent = "#2563eb";
    if (!running) {
        subtitle = "Off";
    } else if (clients > 0) {
        subtitle = std::to_string(clients) + (clients == 1 ? " client" : " clients")
                 + " \xC2\xB7 " + FormatCodecUpper(codec);
        accent = "#16a34a";
    } else {
        subtitle = "Ready \xC2\xB7 :" + std::to_string(port ? port : 8443);
    }

    return std::string("{\"id\":\"desktop-sharing-toggle\",\"kind\":\"toggle\",")
         + "\"title\":\"Remote Desktop\","
         + "\"subtitle\":\"" + JsonEscape(subtitle) + "\","
         + "\"icon\":\"video\","
         + "\"active\":" + (running ? "true" : "false") + ","
         + "\"accent\":\"" + accent + "\","
         + "\"order\":20}";
}

inline std::string
BuildCopyUrlActionJson(bool running, const std::string &url) {
    std::string subtitle = (running && !url.empty()) ? url : "Service stopped";
    return std::string("{\"id\":\"desktop-sharing-url\",\"kind\":\"action\",")
         + "\"title\":\"Copy Sharing URL\","
         + "\"subtitle\":\"" + JsonEscape(subtitle) + "\","
         + "\"icon\":\"ethernet\","
         + "\"active\":" + (running ? "true" : "false") + ","
         + "\"accent\":\"#2563eb\","
         + "\"order\":21}";
}

inline std::string
BuildTodayCardJson(bool running, int32_t clients, const std::string &url,
                   const std::string &codec) {
    std::string valueLabel;
    std::string subtitle;
    std::string accent = "#2563eb";
    if (!running) {
        valueLabel = "Off";
        subtitle = "Click to open Remote Desktop settings";
    } else if (clients > 0) {
        valueLabel = std::to_string(clients) + " live";
        subtitle = FormatCodecUpper(codec) + " \xC2\xB7 " + (url.empty() ? "Active session" : url);
        accent = "#16a34a";
    } else {
        valueLabel = "Ready";
        subtitle = url.empty() ? "Listening for browser connections" : url;
    }

    return std::string("{\"id\":\"desktop-sharing-today\",\"kind\":\"action\",\"surface\":\"today\",")
         + "\"title\":\"Remote Desktop\","
         + "\"subtitle\":\"" + JsonEscape(subtitle) + "\","
         + "\"icon\":\"video\","
         + "\"value_label\":\"" + JsonEscape(valueLabel) + "\","
         + "\"accent\":\"" + accent + "\","
         + "\"order\":20}";
}

inline std::string
ToLowerAscii(const std::string &in) {
    std::string out = in;
    for (char &c : out) {
        c = (char)std::tolower((unsigned char)c);
    }
    return out;
}

inline bool
ExtractJsonIntField(const std::string &obj, const std::string &key, int64_t &outVal) {
    std::string needle = "\"" + key + "\"";
    size_t pos = obj.find(needle);
    if (pos == std::string::npos) return false;
    pos = obj.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    pos++;
    while (pos < obj.size() && std::isspace((unsigned char)obj[pos])) pos++;
    if (pos >= obj.size()) return false;
    char *endPtr = nullptr;
    long long v = std::strtoll(obj.c_str() + pos, &endPtr, 10);
    if (!endPtr || endPtr == obj.c_str() + pos) return false;
    outVal = (int64_t)v;
    return true;
}

inline bool
ExtractJsonStringField(const std::string &obj, const std::string &key, std::string &outVal) {
    outVal.clear();
    std::string needle = "\"" + key + "\"";
    size_t pos = obj.find(needle);
    if (pos == std::string::npos) return false;
    pos = obj.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    pos++;
    while (pos < obj.size() && std::isspace((unsigned char)obj[pos])) pos++;
    if (pos >= obj.size() || obj[pos] != '"') return false;
    pos++;
    while (pos < obj.size()) {
        char c = obj[pos++];
        if (c == '\\' && pos < obj.size()) {
            char next = obj[pos++];
            switch (next) {
                case 'n': outVal.push_back('\n'); break;
                case 'r': outVal.push_back('\r'); break;
                case 't': outVal.push_back('\t'); break;
                default:  outVal.push_back(next); break;
            }
        } else if (c == '"') {
            return true;
        } else {
            outVal.push_back(c);
        }
    }
    return false;
}

// Splits a top-level JSON array of flat notification objects into individual {...} slices.
inline std::vector<std::string>
SplitJsonObjectArray(const std::string &json) {
    std::vector<std::string> objs;
    bool inStr = false;
    bool esc = false;
    int depth = 0;
    size_t objStart = std::string::npos;

    for (size_t i = 0; i < json.size(); i++) {
        char c = json[i];
        if (inStr) {
            if (esc) {
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                inStr = false;
            }
            continue;
        }
        if (c == '"') {
            inStr = true;
        } else if (c == '{') {
            if (depth == 0) objStart = i;
            depth++;
        } else if (c == '}') {
            if (depth > 0) depth--;
            if (depth == 0 && objStart != std::string::npos) {
                objs.push_back(json.substr(objStart, i - objStart + 1));
                objStart = std::string::npos;
            }
        }
    }
    return objs;
}

inline std::string
CustomizeNotificationsJson(const std::string &stdinJson) {
    auto objs = SplitJsonObjectArray(stdinJson);
    std::string out = "[";
    bool first = true;

    for (const auto &obj : objs) {
        int64_t id = 0;
        if (!ExtractJsonIntField(obj, "id", id)) continue;

        std::string group, title, content;
        ExtractJsonStringField(obj, "group", group);
        ExtractJsonStringField(obj, "title", title);
        ExtractJsonStringField(obj, "content", content);

        std::string gLow = ToLowerAscii(group);
        std::string tLow = ToLowerAscii(title);
        std::string cLow = ToLowerAscii(content);

        bool isOurs = (gLow == "remote desktop"
                    || gLow == "desktop sharing"
                    || tLow.find("remote desktop") != std::string::npos
                    || tLow.find("desktop sharing") != std::string::npos);
        if (!isOurs) continue;

        std::string item;
        if (tLow.find("locked") != std::string::npos || tLow.find("failed") != std::string::npos) {
            item = "{\"id\":" + std::to_string(id)
                 + ",\"accent\":\"#dc2626\",\"badge\":\"SECURITY\",\"icon\":\"lock\",\"pinned\":true,"
                 + "\"actions\":[{\"id\":\"open-prefs\",\"label\":\"Security Settings\"}]}";
        } else if (tLow.find("session started") != std::string::npos
                || cLow.find("browser connected") != std::string::npos) {
            item = "{\"id\":" + std::to_string(id)
                 + ",\"accent\":\"#2563eb\",\"badge\":\"LIVE\",\"icon\":\"video\",\"pinned\":true,"
                 + "\"actions\":[{\"id\":\"stop-sharing\",\"label\":\"Stop Sharing\"},"
                 + "{\"id\":\"open-prefs\",\"label\":\"Preferences\"}]}";
        } else if (cLow.find("file received") != std::string::npos) {
            item = "{\"id\":" + std::to_string(id)
                 + ",\"accent\":\"#16a34a\",\"badge\":\"FILE\",\"icon\":\"check\","
                 + "\"actions\":[{\"id\":\"open-folder\",\"label\":\"Show in Tracker\"}]}";
        } else {
            item = "{\"id\":" + std::to_string(id)
                 + ",\"accent\":\"#2563eb\",\"badge\":\"SHARING\",\"icon\":\"video\"}";
        }

        if (!first) out.push_back(',');
        first = false;
        out += item;
    }

    out.push_back(']');
    return out;
}

} // namespace RenkuPluginUtils

#endif // RENKU_PLUGIN_UTILS_H
