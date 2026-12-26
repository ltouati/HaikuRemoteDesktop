/*
 * FileBrowserUtils.h
 * Confined path resolution and filename sanitization for /boot/home file browser.
 */
#ifndef FILE_BROWSER_UTILS_H
#define FILE_BROWSER_UTILS_H

#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <string>
#include <vector>

namespace FileBrowserUtils {

inline bool
IsSubpathOf(const std::string &rootReal, const std::string &candidateReal) {
    if (rootReal.empty() || candidateReal.empty()) return false;
    if (candidateReal == rootReal) return true;
    if (candidateReal.size() > rootReal.size()
        && candidateReal.compare(0, rootReal.size(), rootReal) == 0
        && candidateReal[rootReal.size()] == '/') {
        return true;
    }
    return false;
}

inline std::string
SanitizeName(const std::string &raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c < 0x20 || c == '/' || c == '\\' || c == 0x7F)
            continue;
        out.push_back((char)c);
    }
    while (!out.empty() && out.front() == '.') out.erase(out.begin());
    while (!out.empty() && (out.front() == ' ' || out.front() == '\t')) out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
    if (out.size() > 200) out.resize(200);
    return out;
}

inline std::string
ParentRelDir(const std::string &relDir) {
    if (relDir.empty()) return "";
    size_t slash = relDir.rfind('/');
    if (slash == std::string::npos) return "";
    return relDir.substr(0, slash);
}

inline bool
IsBlockedHomeSubpath(const std::string &normRelDir) {
    if (normRelDir.empty()) return false;
    return normRelDir == "config"
        || normRelDir.compare(0, 7, "config/") == 0;
}

inline bool
IsAllowedStaticAsset(const std::string &path) {
    return path == "/"
        || path == "/index.html"
        || path == "/style.css"
        || path == "/messages.js"
        || path == "/protobuf.min.js";
}

// Resolves a relative directory path under rootDir, rejecting '..' traversal
// and symlinks that escape rootDir.
inline bool
ResolveDir(const std::string &rootDir, const std::string &rawRelDir,
           std::string &outNormRel, std::string &outFullPath) {
    outNormRel.clear();
    outFullPath.clear();

    char rootBuf[PATH_MAX];
    if (!realpath(rootDir.c_str(), rootBuf)) return false;
    std::string rootReal(rootBuf);

    // Split and validate relative components
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < rawRelDir.size()) {
        while (i < rawRelDir.size() && rawRelDir[i] == '/') i++;
        if (i >= rawRelDir.size()) break;
        size_t start = i;
        while (i < rawRelDir.size() && rawRelDir[i] != '/') i++;
        std::string seg = rawRelDir.substr(start, i - start);
        if (seg == "." || seg == "..") return false;
        for (unsigned char c : seg) {
            if (c < 0x20 || c == '\\' || c == 0x7F) return false;
        }
        parts.push_back(seg);
    }

    if (!parts.empty() && parts[0] == "config")
        return false;

    std::string rel;
    std::string combined = rootReal;
    for (const auto &seg : parts) {
        if (!rel.empty()) rel.push_back('/');
        rel += seg;
        combined.push_back('/');
        combined += seg;

        // Reject symlink directory components
        struct stat lst;
        if (lstat(combined.c_str(), &lst) != 0) return false;
        if (S_ISLNK(lst.st_mode) || !S_ISDIR(lst.st_mode)) return false;
    }

    char resolvedBuf[PATH_MAX];
    if (!realpath(combined.c_str(), resolvedBuf)) return false;
    std::string resolved(resolvedBuf);
    if (!IsSubpathOf(rootReal, resolved)) return false;

    outNormRel = rel;
    outFullPath = resolved;
    return true;
}

// Resolves a single regular file inside a confined directory.
// If mustExist is true (download), the file must exist and be a regular non-symlink file.
// If mustExist is false (upload), if a file already exists at the target it must not be a symlink or directory.
inline bool
ResolveFileInDir(const std::string &rootDir, const std::string &rawRelDir,
                 const std::string &rawFilename, bool mustExist,
                 std::string &outFullPath) {
    outFullPath.clear();
    std::string normRel, dirFull;
    if (!ResolveDir(rootDir, rawRelDir, normRel, dirFull)) return false;

    std::string safeName = SanitizeName(rawFilename);
    if (safeName.empty()) return false;

    std::string candidate = dirFull + "/" + safeName;
    struct stat lst;
    int lrc = lstat(candidate.c_str(), &lst);
    if (mustExist) {
        if (lrc != 0) return false;
        if (S_ISLNK(lst.st_mode) || !S_ISREG(lst.st_mode)) return false;
    } else if (lrc == 0) {
        if (S_ISLNK(lst.st_mode) || !S_ISREG(lst.st_mode)) return false;
    }

    outFullPath = candidate;
    return true;
}

} // namespace FileBrowserUtils

#endif // FILE_BROWSER_UTILS_H
