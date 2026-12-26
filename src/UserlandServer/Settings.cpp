/*
 * Settings.cpp
 * Persistent Settings Manager
 */
#include "Settings.h"
#include <File.h>
#include <FindDirectory.h>
#include <Path.h>
#include <Directory.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <openssl/sha.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>

#define SETTINGS_DIR_NAME "HaikuRemoteDesktop"
#define SETTINGS_FILENAME "settings"

#include <stdlib.h>

Settings::Settings()
    : fPort(8443) {
    
    // Set default paths to be inside the settings directory
    BPath path;
    if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) == B_OK) {
        path.Append(SETTINGS_DIR_NAME);
        
        BPath certPath = path;
        certPath.Append("server.crt");
        fSSLCertPath = certPath.Path();
        
        BPath keyPath = path;
        keyPath.Append("server.key");
        fSSLKeyPath = keyPath.Path();
    } else {
        fSSLCertPath = "server.crt";
        fSSLKeyPath = "server.key";
    }
}
// ... (Desctructor/Load/Save remain same, appending new methods at end)

status_t Settings::GenerateCertificates() {
    // Ensure directory exists with restricted permissions (0700)
    BPath certPath(fSSLCertPath);
    BPath parent;
    if (certPath.GetParent(&parent) == B_OK) {
        create_directory(parent.Path(), 0700);
        chmod(parent.Path(), 0700);
    }

    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "Failed to fork for openssl certificate generation\n");
        return B_ERROR;
    }
    if (pid == 0) {
        umask(0077);
        const char *argv[] = {
            "openssl", "req", "-x509", "-newkey", "rsa:4096",
            "-keyout", fSSLKeyPath.String(),
            "-out", fSSLCertPath.String(),
            "-days", "365", "-nodes",
            "-subj", "/C=US/ST=State/L=City/O=HaikuRemote/CN=localhost",
            nullptr
        };
        execvp("openssl", const_cast<char *const *>(argv));
        _exit(127);
    }

    int status = 0;
    if (waitpid(pid, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "Failed to generate SSL certificates (status=%d)\n", status);
        return B_ERROR;
    }
    chmod(fSSLKeyPath.String(), 0600);
    return B_OK;
}

BString Settings::ReadContent(const char* filePath) {
    if (!filePath || filePath[0] == '\0') return "";
    BFile file(filePath, B_READ_ONLY);
    if (file.InitCheck() != B_OK) return "";

    off_t size = 0;
    if (file.GetSize(&size) != B_OK || size <= 0 || size > 1024 * 1024)
        return "";

    BString content;
    char* buffer = content.LockBuffer((int32)size);
    if (!buffer) return "";
    ssize_t n = file.Read(buffer, (size_t)size);
    if (n < 0) {
        content.UnlockBuffer(0);
        return "";
    }
    content.UnlockBuffer((int32)n);
    return content;
}

status_t Settings::WriteContent(const char* filePath, const char* content) {
    if (!filePath || !content) return B_BAD_VALUE;
    BFile file(filePath, B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
    if (file.InitCheck() != B_OK) return B_ERROR;

    size_t len = strlen(content);
    size_t written = 0;
    while (written < len) {
        ssize_t n = file.Write(content + written, len - written);
        if (n <= 0) return B_ERROR;
        written += (size_t)n;
    }
    chmod(filePath, 0600);
    return B_OK;
}

static BString
BytesToHex(const unsigned char* bytes, size_t len) {
    BString out;
    char hex[3];
    for (size_t i = 0; i < len; i++) {
        snprintf(hex, sizeof(hex), "%02x", bytes[i]);
        out << hex;
    }
    return out;
}

static bool
HexToBytes(const char* hex, size_t hexLen, unsigned char* out, size_t outLen) {
    if (!hex || hexLen != outLen * 2) return false;
    for (size_t i = 0; i < outLen; i++) {
        unsigned int val = 0;
        if (sscanf(hex + i * 2, "%2x", &val) != 1) return false;
        out[i] = (unsigned char)val;
    }
    return true;
}

BString Settings::HashPassword(const char* plaintext) {
    if (!plaintext || plaintext[0] == '\0') return "";

    unsigned char salt[16];
    if (RAND_bytes(salt, sizeof(salt)) != 1)
        return "";

    constexpr int kIterations = 100000;
    unsigned char dk[SHA256_DIGEST_LENGTH];
    if (PKCS5_PBKDF2_HMAC(plaintext, (int)strlen(plaintext),
                          salt, sizeof(salt), kIterations,
                          EVP_sha256(), sizeof(dk), dk) != 1) {
        return "";
    }

    BString result;
    result << "pbkdf2$" << kIterations << "$"
           << BytesToHex(salt, sizeof(salt)) << "$"
           << BytesToHex(dk, sizeof(dk));
    return result;
}

void Settings::SetPassword(const char* plaintext) {
    if (!plaintext || plaintext[0] == '\0') {
        fPasswordHash = "";
    } else {
        fPasswordHash = HashPassword(plaintext);
    }
}

bool Settings::VerifyPassword(const char* plaintext) const {
    return VerifyPasswordHash(fPasswordHash, plaintext);
}

bool Settings::VerifyPasswordHash(const BString& storedHash, const char* plaintext) {
    if (storedHash.Length() == 0) return true;
    if (!plaintext) return false;

    if (storedHash.StartsWith("pbkdf2$")) {
        int32 p1 = storedHash.FindFirst('$');
        int32 p2 = storedHash.FindFirst('$', p1 + 1);
        int32 p3 = storedHash.FindFirst('$', p2 + 1);
        if (p1 < 0 || p2 < 0 || p3 < 0) return false;

        BString iterStr, saltHex, dkHex;
        storedHash.CopyInto(iterStr, p1 + 1, p2 - p1 - 1);
        storedHash.CopyInto(saltHex, p2 + 1, p3 - p2 - 1);
        storedHash.CopyInto(dkHex, p3 + 1, storedHash.Length() - p3 - 1);

        int iters = atoi(iterStr.String());
        if (iters < 10000 || iters > 2000000) return false;

        unsigned char salt[16];
        unsigned char expected[SHA256_DIGEST_LENGTH];
        if (!HexToBytes(saltHex.String(), (size_t)saltHex.Length(), salt, sizeof(salt)))
            return false;
        if (!HexToBytes(dkHex.String(), (size_t)dkHex.Length(), expected, sizeof(expected)))
            return false;

        unsigned char derived[SHA256_DIGEST_LENGTH];
        if (PKCS5_PBKDF2_HMAC(plaintext, (int)strlen(plaintext),
                              salt, sizeof(salt), iters,
                              EVP_sha256(), sizeof(derived), derived) != 1) {
            return false;
        }
        return CRYPTO_memcmp(derived, expected, sizeof(expected)) == 0;
    }

    // Legacy v1 static-salt SHA-256 fallback
    BString salted("haiku-rd-v1:");
    salted << plaintext;
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char*>(salted.String()),
           (size_t)salted.Length(), digest);
    BString candidate = BytesToHex(digest, sizeof(digest));
    if (candidate.Length() != storedHash.Length()) return false;
    return CRYPTO_memcmp(candidate.String(), storedHash.String(),
                         (size_t)storedHash.Length()) == 0;
}

Settings::~Settings() {
}

status_t Settings::Load() {
    BPath path;
    if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) != B_OK) {
        return B_ERROR;
    }
    path.Append(SETTINGS_DIR_NAME);
    
    // Create directory if it doesn't exist
    create_directory(path.Path(), 0755);
    
    path.Append(SETTINGS_FILENAME);

    BFile file(path.Path(), B_READ_ONLY);
    if (file.InitCheck() != B_OK) {
        // No settings file yet, use defaults
        return B_OK;
    }

    BMessage msg;
    if (msg.Unflatten(&file) != B_OK) {
        return B_ERROR;
    }

    if (msg.FindUInt16("port", &fPort) != B_OK) fPort = 8443;
    
    const char* str;
    if (msg.FindString("cert_path", &str) == B_OK) fSSLCertPath = str;
    // Keep default if not found (which is already set in constructor)

    if (msg.FindString("key_path", &str) == B_OK) fSSLKeyPath = str;
    // Keep default if not found

    if (msg.FindString("password_hash", &str) == B_OK) fPasswordHash = str;
    else fPasswordHash = "";
    
    return B_OK;
}

status_t Settings::Save() {
    BPath path;
    if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) != B_OK) {
        return B_ERROR;
    }
    path.Append(SETTINGS_DIR_NAME);
    
    // Ensure directory exists with restricted permissions (0700)
    create_directory(path.Path(), 0700);
    chmod(path.Path(), 0700);

    path.Append(SETTINGS_FILENAME);

    BFile file(path.Path(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
    if (file.InitCheck() != B_OK) {
        return B_ERROR;
    }

    BMessage msg;
    msg.AddUInt16("port", fPort);
    msg.AddString("cert_path", fSSLCertPath);
    msg.AddString("key_path", fSSLKeyPath);
    msg.AddString("password_hash", fPasswordHash);

    status_t err = msg.Flatten(&file);
    chmod(path.Path(), 0600);
    return err;
}
