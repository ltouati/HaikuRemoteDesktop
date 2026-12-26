#include "DeskbarTrayView.h"
#include "NetworkServer.h"

#include <Clipboard.h>
#include <Deskbar.h>
#include <Entry.h>
#include <MenuItem.h>
#include <Messenger.h>
#include <PopUpMenu.h>
#include <Roster.h>
#include <stdio.h>
#include <string.h>

const char *kDeskbarTrayItemName = "DesktopSharingTray";

namespace {

const char *kServerSignature = "application/x-vnd.Haiku-ScreenCaster";
const char *kPreferencesPath = "/boot/system/preferences/HaikuRemoteDesktopPreferences";

enum {
    MSG_TRAY_POLL = 'trpl',
    MSG_TRAY_COPY_URL = 'trcp',
    MSG_TRAY_OPEN_PREFS = 'trpr',
    MSG_TRAY_QUIT = 'trqt'
};

} // namespace

DeskbarTrayView::DeskbarTrayView(BRect frame)
    : BView(frame, kDeskbarTrayItemName, B_FOLLOW_ALL, B_WILL_DRAW),
      fPollRunner(nullptr),
      fViewerCount(0),
      fServerRunning(true),
      fLanUrl("https://localhost:8443") {
}

DeskbarTrayView::DeskbarTrayView(BMessage *archive)
    : BView(archive),
      fPollRunner(nullptr),
      fViewerCount(0),
      fServerRunning(true),
      fLanUrl("https://localhost:8443") {
}

DeskbarTrayView::~DeskbarTrayView() {
    delete fPollRunner;
    fPollRunner = nullptr;
}

BArchivable *
DeskbarTrayView::Instantiate(BMessage *archive) {
    if (!validate_instantiation(archive, "DeskbarTrayView"))
        return nullptr;
    return new DeskbarTrayView(archive);
}

status_t
DeskbarTrayView::Archive(BMessage *archive, bool deep) const {
    status_t err = BView::Archive(archive, deep);
    if (err != B_OK) return err;
    err = archive->AddString("add_on", kServerSignature);
    if (err != B_OK) return err;
    err = archive->AddString("class", "DeskbarTrayView");
    return err;
}

void
DeskbarTrayView::AttachedToWindow() {
    BView::AttachedToWindow();
    if (Parent()) {
        SetViewColor(Parent()->ViewColor());
        SetLowColor(Parent()->ViewColor());
    } else {
        SetViewColor(B_TRANSPARENT_COLOR);
    }

    _PollServerStatus();

    BMessage pollMsg(MSG_TRAY_POLL);
    delete fPollRunner;
    fPollRunner = new BMessageRunner(BMessenger(this), &pollMsg, 2000000); // every 2s
}

void
DeskbarTrayView::DetachedFromWindow() {
    delete fPollRunner;
    fPollRunner = nullptr;
    BView::DetachedFromWindow();
}

void
DeskbarTrayView::Draw(BRect updateRect) {
    (void)updateRect;
    BRect b = Bounds();
    if (Parent()) {
        SetHighColor(Parent()->ViewColor());
        FillRect(b);
    }

    // Draw crisp compact monitor icon scaled to tray bounds
    float w = b.Width();
    float h = b.Height();

    BRect screenOuter(b.left + 1.0f, b.top + 2.0f, b.right - 2.0f, b.bottom - 5.0f);
    BRect screenInner = screenOuter.InsetByCopy(1.5f, 1.5f);

    // Monitor bezel
    SetHighColor(55, 65, 81, 255);
    FillRoundRect(screenOuter, 2.0f, 2.0f);

    // Screen fill (indigo tint when active, dark slate when idle)
    if (fViewerCount > 0) {
        SetHighColor(79, 70, 229, 255);
    } else {
        SetHighColor(30, 41, 59, 255);
    }
    FillRect(screenInner);

    // Monitor stand
    float cx = b.left + w * 0.5f;
    SetHighColor(75, 85, 99, 255);
    FillRect(BRect(cx - 1.5f, screenOuter.bottom + 0.5f, cx + 1.5f, b.bottom - 2.5f));
    FillRect(BRect(cx - 4.0f, b.bottom - 2.5f, cx + 4.0f, b.bottom - 1.0f));

    // Status dot (bottom-right): green when viewer connected, gray when idle
    float dotR = (h >= 16.0f) ? 3.0f : 2.5f;
    BPoint dotCenter(b.right - dotR - 0.5f, b.bottom - dotR - 0.5f);
    SetHighColor(24, 24, 27, 255);
    FillEllipse(dotCenter, dotR + 0.8f, dotR + 0.8f);

    if (fViewerCount > 0) {
        SetHighColor(34, 197, 94, 255); // emerald-500
    } else {
        SetHighColor(156, 163, 175, 255); // gray-400
    }
    FillEllipse(dotCenter, dotR, dotR);
}

void
DeskbarTrayView::MouseDown(BPoint where) {
    _PollServerStatus();
    _ShowContextMenu(ConvertToScreen(where));
}

void
DeskbarTrayView::MessageReceived(BMessage *msg) {
    switch (msg->what) {
        case MSG_TRAY_POLL:
            _PollServerStatus();
            break;
        case B_REPLY: {
            int32 viewers = 0;
            msg->FindInt32("clients", &viewers);
            BString url;
            if (msg->FindString("url", &url) == B_OK && url.Length() > 0) {
                fLanUrl = url;
            }
            bool changed = (viewers != fViewerCount || !fServerRunning);
            fViewerCount = viewers;
            fServerRunning = true;
            if (changed) {
                BString tip;
                if (fViewerCount > 0) {
                    tip.SetToFormat("Desktop Sharing — %ld viewer%s connected\n%s",
                                    (long)fViewerCount, fViewerCount == 1 ? "" : "s",
                                    fLanUrl.String());
                } else {
                    tip.SetToFormat("Desktop Sharing — Idle\n%s", fLanUrl.String());
                }
                SetToolTip(tip.String());
                Invalidate();
            }
            break;
        }
        case MSG_TRAY_COPY_URL:
            _CopyUrlToClipboard();
            break;
        case MSG_TRAY_OPEN_PREFS:
            _OpenPreferences();
            break;
        case MSG_TRAY_QUIT:
            _QuitServer();
            break;
        default:
            BView::MessageReceived(msg);
            break;
    }
}

void
DeskbarTrayView::_PollServerStatus() {
    BMessenger messenger(kServerSignature);
    if (!messenger.IsValid()) {
        fServerRunning = false;
        fViewerCount = 0;
        // Auto-remove stale tray item if server has exited
        BDeskbar deskbar;
        if (deskbar.IsRunning()) {
            deskbar.RemoveItem(kDeskbarTrayItemName);
        }
        return;
    }

    // Asynchronous query so Deskbar's UI thread never blocks waiting on ScreenApp
    BMessage query(MSG_QUERY_STATUS);
    messenger.SendMessage(&query, BMessenger(this));
}

void
DeskbarTrayView::_ShowContextMenu(BPoint screenPoint) {
    BPopUpMenu *menu = new BPopUpMenu("DesktopSharingMenu", false, false);
    menu->SetFont(be_plain_font);

    BString statusText;
    if (fViewerCount > 0) {
        statusText.SetToFormat("Desktop Sharing — Active (%ld viewer%s)",
                               (long)fViewerCount, fViewerCount == 1 ? "" : "s");
    } else {
        statusText = "Desktop Sharing — Idle";
    }
    BMenuItem *header = new BMenuItem(statusText.String(), nullptr);
    header->SetEnabled(false);
    menu->AddItem(header);
    menu->AddSeparatorItem();

    BString copyLabel;
    copyLabel.SetToFormat("Copy URL (%s)", fLanUrl.String());
    menu->AddItem(new BMenuItem(copyLabel.String(), new BMessage(MSG_TRAY_COPY_URL)));
    menu->AddItem(new BMenuItem("Desktop Sharing Preferences...",
                                new BMessage(MSG_TRAY_OPEN_PREFS)));
    menu->AddSeparatorItem();
    menu->AddItem(new BMenuItem("Quit Desktop Sharing", new BMessage(MSG_TRAY_QUIT)));

    menu->SetTargetForItems(this);
    menu->SetAsyncAutoDestruct(true);
    menu->Go(screenPoint, true, true, true);
}

void
DeskbarTrayView::_CopyUrlToClipboard() {
    if (be_clipboard && be_clipboard->Lock()) {
        be_clipboard->Clear();
        BMessage *clip = be_clipboard->Data();
        if (clip) {
            clip->AddData("text/plain", B_MIME_TYPE, fLanUrl.String(), fLanUrl.Length());
            be_clipboard->Commit();
        }
        be_clipboard->Unlock();
    }
}

void
DeskbarTrayView::_OpenPreferences() {
    entry_ref ref;
    if (get_ref_for_path(kPreferencesPath, &ref) == B_OK) {
        be_roster->Launch(&ref);
    }
}

void
DeskbarTrayView::_QuitServer() {
    BMessenger messenger(kServerSignature);
    if (messenger.IsValid()) {
        messenger.SendMessage(B_QUIT_REQUESTED);
    }
    BDeskbar deskbar;
    if (deskbar.IsRunning()) {
        deskbar.RemoveItem(kDeskbarTrayItemName);
    }
}

extern "C" _EXPORT BView *
instantiate_deskbar_item(float maxWidth, float maxHeight) {
    float size = (maxWidth < maxHeight) ? maxWidth : maxHeight;
    if (size < 12.0f) size = 16.0f;
    return new DeskbarTrayView(BRect(0, 0, size - 1.0f, size - 1.0f));
}
