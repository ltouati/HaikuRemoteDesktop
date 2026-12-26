/*
 * SettingsWindow.cpp
 * Configuration UI
 */
#include "SettingsWindow.h"
#include <GroupLayout.h>
#include <GroupView.h>
#include "SettingsWindow.h"
#include "Settings.h"
#include <Application.h>
#include <LayoutBuilder.h>
#include <StringView.h>
#include <ScrollView.h>
#include <Alert.h>
#include <Path.h>
#include <Entry.h>
#include <Directory.h>
#include <FindDirectory.h>
#include <CheckBox.h>
#include <Clipboard.h>
#include <Roster.h>
#include <Messenger.h>
#include <stdio.h>
#include <cstdlib>
#include <cstring>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>

static const char* kServerSignature = "application/x-vnd.Haiku-ScreenCaster";
static const char* kServerBinaryPath = "/boot/system/apps/HaikuRemoteDesktop/HaikuRemoteDesktop";



SettingsWindow::SettingsWindow(Settings* settings)
    : BWindow(BRect(100, 100, 600, 560), "Desktop Sharing", B_TITLED_WINDOW, B_NOT_ZOOMABLE | B_AUTO_UPDATE_SIZE_LIMITS),
      fSettings(settings),
      fStatusView(NULL),
      fToggleServiceButton(NULL),
      fUrlControl(NULL),
      fCopyUrlButton(NULL),
      fStatusRunner(NULL) {

    // Service Status & Start/Stop Control
    fStatusView = new BStringView("StatusView", "Status: Checking...");
    fToggleServiceButton = new BButton("Start Service", new BMessage(MSG_TOGGLE_SERVICE));

    // Connection URL + Copy Button
    fUrlControl = new BTextControl("Connect URL:", _DetectConnectionUrl().String(), NULL);
    fUrlControl->TextView()->MakeEditable(false);
    fCopyUrlButton = new BButton("Copy URL", new BMessage(MSG_COPY_URL));

    // Port Input
    BString portStr;
    portStr << fSettings->Port();
    fPortInput = new BTextControl("Port:", portStr.String(), NULL);
    
    // Start on Boot Checkbox
    fStartOnBoot = new BCheckBox("StartOnBoot", "Start automatically on boot", NULL);
    
    // Check if symlink exists
    BPath bootPath;
    find_directory(B_USER_BOOT_DIRECTORY, &bootPath);
    bootPath.Append("launch/HaikuRemoteDesktop");
    BEntry bootEntry(bootPath.Path());
    if (bootEntry.Exists()) {
        fStartOnBoot->SetValue(B_CONTROL_ON);
    }

    // Access Authentication
    fRequireAuth = new BCheckBox("RequireAuth", "Require password / PIN to connect", NULL);
    fRequireAuth->SetValue(fSettings->HasPassword() ? B_CONTROL_ON : B_CONTROL_OFF);
    fPasswordInput = new BTextControl("Password / PIN:", "", NULL);
    fPasswordInput->TextView()->HideTyping(true);

    // Certificate View
    fCertView = new BTextView("CertView");
    fCertView->MakeEditable(true);
    fCertView->SetText(fSettings->ReadContent(fSettings->SSLCertPath()).String());
    
    BScrollView* certScroll = new BScrollView("CertScroll", fCertView, 0, false, true);
    certScroll->SetExplicitMinSize(BSize(B_SIZE_UNSET, 100));

    // Key View
    fKeyView = new BTextView("KeyView");
    fKeyView->MakeEditable(true);
    fKeyView->SetText(fSettings->ReadContent(fSettings->SSLKeyPath()).String());
    
    BScrollView* keyScroll = new BScrollView("KeyScroll", fKeyView, 0, false, true);
    keyScroll->SetExplicitMinSize(BSize(B_SIZE_UNSET, 100));

    // Buttons
    fGenerateButton = new BButton("Generate Keys", new BMessage(MSG_GENERATE_CERTS));
    fApplyButton = new BButton("Apply", new BMessage(MSG_APPLY_SETTINGS));

    BLayoutBuilder::Group<>(this, B_VERTICAL, 10)
        .SetInsets(B_USE_WINDOW_INSETS)
        .AddGroup(B_HORIZONTAL)
            .Add(fStatusView)
            .AddGlue()
            .Add(fToggleServiceButton)
        .End()
        .AddGroup(B_HORIZONTAL)
            .Add(fUrlControl, 1.0f)
            .Add(fCopyUrlButton)
        .End()
        .Add(fPortInput)
        .Add(fStartOnBoot)
        .Add(fRequireAuth)
        .Add(fPasswordInput)
        .Add(new BStringView("Label", "SSL Certificate:"))
        .Add(certScroll)
        .Add(new BStringView("Label", "SSL Private Key:"))
        .Add(keyScroll)
        .AddGroup(B_HORIZONTAL)
            .Add(fGenerateButton)
            .AddGlue()
            .Add(fApplyButton)
        .End();

    _UpdateServiceStatus();
    fStatusRunner = new BMessageRunner(BMessenger(this), new BMessage(MSG_REFRESH_STATUS), 2000000);
        
    CenterOnScreen();
}

SettingsWindow::~SettingsWindow() {
    delete fStatusRunner;
}

BString SettingsWindow::_DetectConnectionUrl() const {
    BString ip("localhost");
    struct ifaddrs* ifaddr = NULL;
    if (getifaddrs(&ifaddr) == 0) {
        for (struct ifaddrs* ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET)
                continue;
            if ((ifa->ifa_flags & IFF_LOOPBACK) != 0 || (ifa->ifa_flags & IFF_UP) == 0)
                continue;
            struct sockaddr_in* sin = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr);
            char buf[INET_ADDRSTRLEN];
            if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf)) != NULL
                && strcmp(buf, "0.0.0.0") != 0) {
                ip = buf;
                break;
            }
        }
        freeifaddrs(ifaddr);
    }
    BString url;
    url.SetToFormat("https://%s:%u", ip.String(), fSettings->Port());
    return url;
}

void SettingsWindow::_UpdateServiceStatus() {
    bool running = BMessenger(kServerSignature).IsValid();
    if (fStatusView) {
        fStatusView->SetText(running ? "Status: Running" : "Status: Stopped");
    }
    if (fToggleServiceButton) {
        fToggleServiceButton->SetLabel(running ? "Stop Service" : "Start Service");
    }
    if (fUrlControl) {
        fUrlControl->SetText(_DetectConnectionUrl().String());
    }
}

void SettingsWindow::MessageReceived(BMessage* msg) {
    switch (msg->what) {
        case MSG_REFRESH_STATUS:
            _UpdateServiceStatus();
            break;
        case MSG_COPY_URL: {
            BString url = _DetectConnectionUrl();
            if (be_clipboard->Lock()) {
                be_clipboard->Clear();
                BMessage* clip = be_clipboard->Data();
                if (clip) {
                    clip->AddData("text/plain", B_MIME_TYPE, url.String(), url.Length());
                    be_clipboard->Commit();
                }
                be_clipboard->Unlock();
            }
            break;
        }
        case MSG_TOGGLE_SERVICE: {
            BMessenger srv(kServerSignature);
            if (srv.IsValid()) {
                srv.SendMessage(B_QUIT_REQUESTED);
            } else {
                entry_ref ref;
                if (get_ref_for_path(kServerBinaryPath, &ref) == B_OK) {
                    be_roster->Launch(&ref);
                } else {
                    be_roster->Launch(kServerSignature);
                }
            }
            snooze(300000);
            _UpdateServiceStatus();
            break;
        }
        case MSG_GENERATE_CERTS: {
            BAlert* alert = new BAlert("Confirm", "Are you sure you want to regenerate the certificates? Any manual changes will be lost.", "Cancel", "Regenerate");
            int32 result = alert->Go();
            if (result == 1) {
                if (fSettings->GenerateCertificates() == B_OK) {
                   fCertView->SetText(fSettings->ReadContent(fSettings->SSLCertPath()).String());
                   fKeyView->SetText(fSettings->ReadContent(fSettings->SSLKeyPath()).String());
                } else {
                   (new BAlert("Error", "Failed to generate certificates.", "OK"))->Go();
                }
            }
            break;
        }
        case MSG_APPLY_SETTINGS: {
            char *endPtr = nullptr;
            long portVal = strtol(fPortInput->Text(), &endPtr, 10);
            if (!endPtr || *endPtr != '\0' || portVal < 1 || portVal > 65535) {
                (new BAlert("Invalid Port",
                            "Please enter a valid TCP port between 1 and 65535.",
                            "OK"))->Go();
                break;
            }
            fSettings->SetPort((uint16)portVal);

            if (fRequireAuth->Value() == B_CONTROL_ON) {
                const char* pw = fPasswordInput->Text();
                if (pw && pw[0] != '\0') {
                    fSettings->SetPassword(pw);
                } else if (!fSettings->HasPassword()) {
                    (new BAlert("Password Required",
                                "Please enter a password or PIN, or uncheck 'Require password / PIN to connect'.",
                                "OK"))->Go();
                    break;
                }
            } else {
                fSettings->ClearPassword();
            }
            
            // Handle Start on Boot
            BPath bootPath;
            if (find_directory(B_USER_BOOT_DIRECTORY, &bootPath) == B_OK) {
                 bootPath.Append("launch");
                 create_directory(bootPath.Path(), 0755); // Ensure directory exists
                 bootPath.Append("HaikuRemoteDesktop");
                 
                 BEntry bootEntry(bootPath.Path());
                 
                 if (fStartOnBoot->Value() == B_CONTROL_ON) {
                     if (!bootEntry.Exists()) {
                         // Create Symlink
                         BPath appPath;
                         // Assuming standard install location: /system/apps/HaikuRemoteDesktop/HaikuRemoteDesktop
                         // Or try to find via be_app? But we are the preflet.
                         // Standard package install location is reliable.
                         BDirectory bootDir;
                         BPath launchDir;
                         find_directory(B_USER_BOOT_DIRECTORY, &launchDir);
                         launchDir.Append("launch");
                         bootDir.SetTo(launchDir.Path());
                         
                         bootDir.CreateSymLink("HaikuRemoteDesktop", "/system/apps/HaikuRemoteDesktop/HaikuRemoteDesktop", NULL);
                     }
                 } else {
                     if (bootEntry.Exists()) {
                         bootEntry.Remove();
                     }
                 }
            }
            
            // Write content back to files
            fSettings->WriteContent(fSettings->SSLCertPath(), fCertView->Text());
            fSettings->WriteContent(fSettings->SSLKeyPath(), fKeyView->Text());
            
            if (fSettings->Save() == B_OK) {
                // Notify Server App to Restart Server Logic
                BMessenger messenger("application/x-vnd.Haiku-ScreenCaster");
                if (messenger.IsValid()) {
                    BMessage updateMsg('stch'); // Settings Changed
                    messenger.SendMessage(&updateMsg);
                }
            } else {
                fprintf(stderr, "Failed to save settings\n");
            }
            break;
        }
        default:
            BWindow::MessageReceived(msg);
    }
}

bool SettingsWindow::QuitRequested() {
    be_app->PostMessage(B_QUIT_REQUESTED);
    return true;
}
