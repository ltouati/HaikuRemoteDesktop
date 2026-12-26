/*
 * Settings.h
 * Persistent Settings Manager
 */
#ifndef SETTINGS_H
#define SETTINGS_H

#include <SupportDefs.h>
#include <String.h>
#include <Message.h>

class Settings {
public:
    Settings();
    ~Settings();

    status_t Load();
    status_t Save();

    uint16 Port() const { return fPort; }
    void SetPort(uint16 port) { fPort = port; }

    const char* SSLCertPath() const { return fSSLCertPath.String(); }
    void SetSSLCertPath(const char* path) { fSSLCertPath = path; }

    const char* SSLKeyPath() const { return fSSLKeyPath.String(); }
    void SetSSLKeyPath(const char* path) { fSSLKeyPath = path; }

    // Access Password / PIN (stored as PBKDF2-HMAC-SHA256)
    bool HasPassword() const { return fPasswordHash.Length() > 0; }
    const char* PasswordHash() const { return fPasswordHash.String(); }
    void SetPassword(const char* plaintext);
    void ClearPassword() { fPasswordHash = ""; }
    bool VerifyPassword(const char* plaintext) const;
    static BString HashPassword(const char* plaintext);
    static bool VerifyPasswordHash(const BString& storedHash, const char* plaintext);
    
    // New Methods for UI
    status_t GenerateCertificates();
    BString ReadContent(const char* path);
    status_t WriteContent(const char* path, const char* content);

private:
    uint16 fPort;
    BString fSSLCertPath;
    BString fSSLKeyPath;
    BString fPasswordHash;
};

#endif // SETTINGS_H
