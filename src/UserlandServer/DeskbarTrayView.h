#ifndef DESKBAR_TRAY_VIEW_H
#define DESKBAR_TRAY_VIEW_H

#include <MessageRunner.h>
#include <String.h>
#include <View.h>

extern const char *kDeskbarTrayItemName;

class _EXPORT DeskbarTrayView : public BView {
public:
    DeskbarTrayView(BRect frame);
    DeskbarTrayView(BMessage *archive);
    virtual ~DeskbarTrayView();

    static BArchivable *Instantiate(BMessage *archive);
    virtual status_t Archive(BMessage *archive, bool deep = true) const override;

    virtual void AttachedToWindow() override;
    virtual void DetachedFromWindow() override;
    virtual void Draw(BRect updateRect) override;
    virtual void MouseDown(BPoint where) override;
    virtual void MessageReceived(BMessage *msg) override;

private:
    void _PollServerStatus();
    void _ShowContextMenu(BPoint screenPoint);
    void _CopyUrlToClipboard();
    void _OpenPreferences();
    void _QuitServer();

    BMessageRunner *fPollRunner;
    int32 fViewerCount;
    bool fServerRunning;
    BString fLanUrl;
};

extern "C" _EXPORT BView *instantiate_deskbar_item(float maxWidth, float maxHeight);

#endif // DESKBAR_TRAY_VIEW_H
