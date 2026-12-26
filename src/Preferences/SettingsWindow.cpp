/*
 * SettingsWindow.cpp
 * Native Haiku Desktop Sharing Preferences UI
 */
#include "SettingsWindow.h"
#include "Settings.h"

#include <Alert.h>
#include <Application.h>
#include <Box.h>
#include <Clipboard.h>
#include <ControlLook.h>
#include <Directory.h>
#include <Entry.h>
#include <FindDirectory.h>
#include <Font.h>
#include <LayoutBuilder.h>
#include <Messenger.h>
#include <Path.h>
#include <Roster.h>
#include <ScrollView.h>
#include <SeparatorView.h>
#include <TabView.h>

#include <algorithm>
#include <arpa/inet.h>
#include <cstdlib>
#include <cstring>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>

static const char* kServerSignature = "application/x-vnd.Haiku-ScreenCaster";
static const char* kServerBinaryPath = "/boot/system/apps/HaikuRemoteDesktop/HaikuRemoteDesktop";


SettingsWindow::SettingsWindow(Settings* settings)
	: BWindow(BRect(100, 100, 580, 440), "Desktop Sharing", B_TITLED_WINDOW,
		B_NOT_ZOOMABLE | B_AUTO_UPDATE_SIZE_LIMITS),
	  fSettings(settings),
	  fStatusValueView(NULL),
	  fToggleServiceButton(NULL),
	  fUrlControl(NULL),
	  fCopyUrlButton(NULL),
	  fPortInput(NULL),
	  fStartOnBoot(NULL),
	  fRequireAuth(NULL),
	  fPasswordInput(NULL),
	  fPasswordHintView(NULL),
	  fCertView(NULL),
	  fKeyView(NULL),
	  fApplyButton(NULL),
	  fGenerateButton(NULL),
	  fFeedbackView(NULL),
	  fStatusRunner(NULL),
	  fFeedbackRunner(NULL)
{
	// --- Service Box ---
	BBox* serviceBox = new BBox("ServiceBox");
	serviceBox->SetLabel("Service");

	// Shared label column width so Service and Access & Startup align pixel-for-pixel
	float labelColWidth = std::max(
		be_plain_font->StringWidth("Password / PIN:"),
		be_plain_font->StringWidth("Connect URL:")) + 6.0f;

	auto makeRowLabel = [&](const char* name, const char* text) -> BStringView* {
		BStringView* lbl = new BStringView(name, text);
		lbl->SetAlignment(B_ALIGN_LEFT);
		lbl->SetExplicitMinSize(BSize(labelColWidth, B_SIZE_UNSET));
		lbl->SetExplicitMaxSize(BSize(labelColWidth, B_SIZE_UNSET));
		lbl->SetExplicitAlignment(BAlignment(B_ALIGN_LEFT, B_ALIGN_VERTICAL_CENTER));
		return lbl;
	};

	BStringView* statusLabel = makeRowLabel("StatusLabel", "Status:");
	fStatusValueView = new BStringView("StatusValue", "Checking...");
	fStatusValueView->SetFont(be_bold_font);
	fStatusValueView->SetExplicitAlignment(BAlignment(B_ALIGN_LEFT, B_ALIGN_VERTICAL_CENTER));

	fToggleServiceButton = new BButton("ToggleService", "Start Service",
		new BMessage(MSG_TOGGLE_SERVICE));
	fCopyUrlButton = new BButton("CopyUrl", "Copy URL", new BMessage(MSG_COPY_URL));

	// Keep both buttons identical in width across Start/Stop label changes
	float stopBtnWidth = fToggleServiceButton->PreferredSize().width;
	fToggleServiceButton->SetLabel("Stop Service");
	float btnWidth = std::max(stopBtnWidth, fToggleServiceButton->PreferredSize().width);
	btnWidth = std::max(btnWidth, fCopyUrlButton->PreferredSize().width);
	fToggleServiceButton->SetExplicitMinSize(BSize(btnWidth, B_SIZE_UNSET));
	fToggleServiceButton->SetExplicitMaxSize(BSize(btnWidth, B_SIZE_UNSET));
	fCopyUrlButton->SetExplicitMinSize(BSize(btnWidth, B_SIZE_UNSET));
	fCopyUrlButton->SetExplicitMaxSize(BSize(btnWidth, B_SIZE_UNSET));

	BStringView* urlLabel = makeRowLabel("UrlLabel", "Connect URL:");
	fUrlControl = new BTextControl("UrlControl", NULL,
		_DetectConnectionUrl().String(), NULL);
	fUrlControl->TextView()->MakeEditable(false);
	fUrlControl->SetExplicitMinSize(BSize(240.0f, B_SIZE_UNSET));
	fUrlControl->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, fUrlControl->PreferredSize().height));
	fUrlControl->SetExplicitAlignment(BAlignment(B_ALIGN_USE_FULL_WIDTH, B_ALIGN_VERTICAL_CENTER));

	BView* serviceContent = new BView("ServiceContent", 0);
	serviceContent->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	BLayoutBuilder::Group<>(serviceContent, B_VERTICAL, B_USE_DEFAULT_SPACING)
		.SetInsets(B_USE_DEFAULT_SPACING)
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.Add(statusLabel)
			.Add(fStatusValueView)
			.AddGlue()
			.Add(fToggleServiceButton)
		.End()
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.Add(urlLabel)
			.Add(fUrlControl, 1.0f)
			.Add(fCopyUrlButton)
		.End();
	serviceBox->AddChild(serviceContent);

	// --- Options & Security Box ---
	BBox* optionsBox = new BBox("OptionsBox");
	optionsBox->SetLabel("Access & Startup");

	BStringView* portLabel = makeRowLabel("PortLabel", "Port:");
	BString portStr;
	portStr << fSettings->Port();
	fPortInput = new BTextControl("PortInput", NULL, portStr.String(), NULL);
	fPortInput->TextView()->SetMaxBytes(5);
	fPortInput->SetExplicitMinSize(BSize(75.0f, B_SIZE_UNSET));
	fPortInput->SetExplicitMaxSize(BSize(85.0f, fPortInput->PreferredSize().height));
	fPortInput->SetExplicitAlignment(BAlignment(B_ALIGN_LEFT, B_ALIGN_VERTICAL_CENTER));

	BStringView* portHint = new BStringView("PortHint", "(default: 8443)");
	BFont smallFont(be_plain_font);
	smallFont.SetSize(smallFont.Size() * 0.9f);
	portHint->SetFont(&smallFont);
	portHint->SetExplicitAlignment(BAlignment(B_ALIGN_LEFT, B_ALIGN_VERTICAL_CENTER));

	fStartOnBoot = new BCheckBox("StartOnBoot",
		"Start automatically when Haiku boots", NULL);
	BPath bootPath;
	if (find_directory(B_USER_BOOT_DIRECTORY, &bootPath) == B_OK) {
		bootPath.Append("launch/HaikuRemoteDesktop");
		BEntry bootEntry(bootPath.Path());
		if (bootEntry.Exists()) {
			fStartOnBoot->SetValue(B_CONTROL_ON);
		}
	}

	fRequireAuth = new BCheckBox("RequireAuth",
		"Require a password or PIN to connect", new BMessage(MSG_TOGGLE_AUTH));
	fRequireAuth->SetValue(fSettings->HasPassword() ? B_CONTROL_ON : B_CONTROL_OFF);

	BStringView* passLabel = makeRowLabel("PasswordLabel", "Password / PIN:");
	fPasswordInput = new BTextControl("PasswordInput", NULL, "", NULL);
	fPasswordInput->TextView()->HideTyping(true);
	fPasswordInput->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, fPasswordInput->PreferredSize().height));
	fPasswordInput->SetExplicitAlignment(BAlignment(B_ALIGN_USE_FULL_WIDTH, B_ALIGN_VERTICAL_CENTER));

	fPasswordHintView = new BStringView("PasswordHint", "");
	fPasswordHintView->SetFont(&smallFont);

	BView* optionsContent = new BView("OptionsContent", 0);
	optionsContent->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	BLayoutBuilder::Group<>(optionsContent, B_VERTICAL, B_USE_DEFAULT_SPACING)
		.SetInsets(B_USE_DEFAULT_SPACING)
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.Add(portLabel)
			.Add(fPortInput)
			.Add(portHint)
			.AddGlue()
		.End()
		.AddGroup(B_HORIZONTAL, 0)
			.Add(fStartOnBoot)
			.AddGlue()
		.End()
		.AddGroup(B_HORIZONTAL, 0)
			.Add(fRequireAuth)
			.AddGlue()
		.End()
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.Add(passLabel)
			.Add(fPasswordInput, 1.0f)
		.End()
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.AddStrut(labelColWidth)
			.Add(fPasswordHintView)
			.AddGlue()
		.End();
	optionsBox->AddChild(optionsContent);

	// General Tab
	BView* generalTab = new BView("General", 0);
	generalTab->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	BLayoutBuilder::Group<>(generalTab, B_VERTICAL, B_USE_DEFAULT_SPACING)
		.SetInsets(B_USE_WINDOW_INSETS)
		.Add(serviceBox)
		.Add(optionsBox)
		.AddGlue();

	// --- Certificates Tab (Advanced) ---
	BStringView* certInfo = new BStringView("CertInfo",
		"HTTPS encryption keys (self-signed or custom PEM).");
	certInfo->SetFont(&smallFont);

	fCertView = new BTextView("CertView");
	fCertView->MakeEditable(true);
	fCertView->SetFontAndColor(be_fixed_font);
	fCertView->SetText(fSettings->ReadContent(fSettings->SSLCertPath()).String());
	BScrollView* certScroll = new BScrollView("CertScroll", fCertView, 0, false, true);
	certScroll->SetExplicitMinSize(BSize(420.0f, 100.0f));

	fKeyView = new BTextView("KeyView");
	fKeyView->MakeEditable(true);
	fKeyView->SetFontAndColor(be_fixed_font);
	fKeyView->SetText(fSettings->ReadContent(fSettings->SSLKeyPath()).String());
	BScrollView* keyScroll = new BScrollView("KeyScroll", fKeyView, 0, false, true);
	keyScroll->SetExplicitMinSize(BSize(420.0f, 100.0f));

	fGenerateButton = new BButton("GenerateKeys", "Regenerate Self-Signed Keys",
		new BMessage(MSG_GENERATE_CERTS));

	BView* certsTab = new BView("Certificates", 0);
	certsTab->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	BLayoutBuilder::Group<>(certsTab, B_VERTICAL, B_USE_SMALL_SPACING)
		.SetInsets(B_USE_WINDOW_INSETS)
		.Add(certInfo)
		.AddStrut(4.0f)
		.Add(new BStringView("CertLabel", "SSL Certificate (PEM):"))
		.Add(certScroll, 1.0f)
		.AddStrut(4.0f)
		.Add(new BStringView("KeyLabel", "SSL Private Key (PEM):"))
		.Add(keyScroll, 1.0f)
		.AddStrut(4.0f)
		.AddGroup(B_HORIZONTAL)
			.AddGlue()
			.Add(fGenerateButton)
		.End();

	// Tab View
	BTabView* tabView = new BTabView("TabView", B_WIDTH_FROM_LABEL);
	tabView->AddTab(generalTab);
	tabView->AddTab(certsTab);

	// Bottom Action Row
	fFeedbackView = new BStringView("FeedbackView", "");
	fFeedbackView->SetFont(&smallFont);

	fApplyButton = new BButton("Apply", "Apply", new BMessage(MSG_APPLY_SETTINGS));
	SetDefaultButton(fApplyButton);

	BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_DEFAULT_SPACING)
		.SetInsets(B_USE_WINDOW_INSETS)
		.Add(tabView, 1.0f)
		.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
			.Add(fFeedbackView)
			.AddGlue()
			.Add(fApplyButton)
		.End();

	_UpdateAuthControls();
	_UpdateServiceStatus();
	fStatusRunner = new BMessageRunner(BMessenger(this),
		new BMessage(MSG_REFRESH_STATUS), 2000000);

	CenterOnScreen();
}


SettingsWindow::~SettingsWindow() {
	delete fStatusRunner;
	delete fFeedbackRunner;
}


void SettingsWindow::_UpdateAuthControls() {
	bool requireAuth = (fRequireAuth && fRequireAuth->Value() == B_CONTROL_ON);
	if (fPasswordInput) {
		fPasswordInput->SetEnabled(requireAuth);
	}
	if (fPasswordHintView) {
		if (!requireAuth) {
			fPasswordHintView->SetText("Anyone on your local network can connect.");
		} else if (fSettings->HasPassword()) {
			fPasswordHintView->SetText("Password is set. Leave blank to keep current password.");
		} else {
			fPasswordHintView->SetText("Enter a password or PIN and click Apply.");
		}
	}
}


void SettingsWindow::_ShowFeedback(const char* text) {
	if (fFeedbackView) {
		fFeedbackView->SetText(text ? text : "");
	}
	delete fFeedbackRunner;
	fFeedbackRunner = NULL;
	if (text && text[0] != '\0') {
		fFeedbackRunner = new BMessageRunner(BMessenger(this),
			new BMessage(MSG_CLEAR_FEEDBACK), 3500000, 1);
	}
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
	if (fStatusValueView) {
		fStatusValueView->SetText(running ? "Running" : "Stopped");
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

		case MSG_CLEAR_FEEDBACK:
			if (fFeedbackView)
				fFeedbackView->SetText("");
			delete fFeedbackRunner;
			fFeedbackRunner = NULL;
			break;

		case MSG_TOGGLE_AUTH:
			_UpdateAuthControls();
			if (fRequireAuth->Value() == B_CONTROL_ON && !fSettings->HasPassword()) {
				fPasswordInput->MakeFocus(true);
			}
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
			_ShowFeedback("Connection URL copied to clipboard.");
			break;
		}

		case MSG_TOGGLE_SERVICE: {
			BMessenger srv(kServerSignature);
			if (srv.IsValid()) {
				srv.SendMessage(B_QUIT_REQUESTED);
				_ShowFeedback("Stopping Desktop Sharing...");
			} else {
				entry_ref ref;
				if (get_ref_for_path(kServerBinaryPath, &ref) == B_OK) {
					be_roster->Launch(&ref);
				} else {
					be_roster->Launch(kServerSignature);
				}
				_ShowFeedback("Starting Desktop Sharing...");
			}
			snooze(300000);
			_UpdateServiceStatus();
			break;
		}

		case MSG_GENERATE_CERTS: {
			BAlert* alert = new BAlert("Confirm",
				"Regenerate the self-signed HTTPS certificate and private key? Any manual edits will be replaced.",
				"Cancel", "Regenerate");
			if (alert->Go() == 1) {
				if (fSettings->GenerateCertificates() == B_OK) {
					fCertView->SetText(fSettings->ReadContent(fSettings->SSLCertPath()).String());
					fKeyView->SetText(fSettings->ReadContent(fSettings->SSLKeyPath()).String());
					_ShowFeedback("New self-signed keys generated. Click Apply to reload.");
				} else {
					(new BAlert("Error", "Failed to generate certificates.", "OK"))->Go();
				}
			}
			break;
		}

		case MSG_APPLY_SETTINGS: {
			char* endPtr = nullptr;
			long portVal = strtol(fPortInput->Text(), &endPtr, 10);
			if (!endPtr || *endPtr != '\0' || portVal < 1 || portVal > 65535) {
				(new BAlert("Invalid Port",
					"Please enter a valid TCP port between 1 and 65535.",
					"OK"))->Go();
				break;
			}

			bool wantAuth = (fRequireAuth->Value() == B_CONTROL_ON);
			const char* pw = fPasswordInput->Text();
			if (wantAuth && (!pw || pw[0] == '\0') && !fSettings->HasPassword()) {
				(new BAlert("Password Required",
					"Please enter a password or PIN, or uncheck 'Require a password or PIN to connect'.",
					"OK"))->Go();
				break;
			}

			fSettings->SetPort((uint16)portVal);
			if (wantAuth) {
				if (pw && pw[0] != '\0') {
					fSettings->SetPassword(pw);
				}
			} else {
				fSettings->ClearPassword();
			}

			// Handle Start on Boot symlink
			BPath bootPath;
			if (find_directory(B_USER_BOOT_DIRECTORY, &bootPath) == B_OK) {
				bootPath.Append("launch");
				create_directory(bootPath.Path(), 0755);
				bootPath.Append("HaikuRemoteDesktop");

				BEntry bootEntry(bootPath.Path());
				if (fStartOnBoot->Value() == B_CONTROL_ON) {
					if (!bootEntry.Exists()) {
						BPath launchDir;
						find_directory(B_USER_BOOT_DIRECTORY, &launchDir);
						launchDir.Append("launch");
						BDirectory bootDir(launchDir.Path());
						bootDir.CreateSymLink("HaikuRemoteDesktop",
							"/system/apps/HaikuRemoteDesktop/HaikuRemoteDesktop", NULL);
					}
				} else if (bootEntry.Exists()) {
					bootEntry.Remove();
				}
			}

			// Write certificate and key content
			fSettings->WriteContent(fSettings->SSLCertPath(), fCertView->Text());
			fSettings->WriteContent(fSettings->SSLKeyPath(), fKeyView->Text());

			if (fSettings->Save() == B_OK) {
				fPasswordInput->SetText("");
				_UpdateAuthControls();
				_UpdateServiceStatus();

				BMessenger messenger(kServerSignature);
				if (messenger.IsValid()) {
					BMessage updateMsg('stch');
					messenger.SendMessage(&updateMsg);
				}
				_ShowFeedback("Settings applied.");
			} else {
				(new BAlert("Error", "Failed to save settings.", "OK"))->Go();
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
