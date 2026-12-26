/*
 * SettingsWindow.h
 * Configuration UI
 */
#ifndef SETTINGS_WINDOW_H
#define SETTINGS_WINDOW_H

#include <Window.h>
#include <TextControl.h>
#include <TextView.h>
#include <CheckBox.h>
#include <Button.h>
#include <StringView.h>
#include <MessageRunner.h>

class Settings;

class SettingsWindow : public BWindow {
public:
    SettingsWindow(Settings* settings);
    virtual ~SettingsWindow();

    virtual void MessageReceived(BMessage* msg);
    virtual bool QuitRequested();

private:
    void _UpdateServiceStatus();
    BString _DetectConnectionUrl() const;

    Settings* fSettings;
    BStringView* fStatusView;
    BButton* fToggleServiceButton;
    BTextControl* fUrlControl;
    BButton* fCopyUrlButton;
    BMessageRunner* fStatusRunner;
    BTextControl* fPortInput;
    BCheckBox* fStartOnBoot;
    BCheckBox* fRequireAuth;
    BTextControl* fPasswordInput;
    BTextView* fCertView;
    BTextView* fKeyView;
    BButton* fApplyButton;
    BButton* fGenerateButton;
};

#define MSG_APPLY_SETTINGS 'apsG'
#define MSG_GENERATE_CERTS 'gnCr'
#define MSG_TOGGLE_SERVICE 'tgSv'
#define MSG_COPY_URL       'cpUr'
#define MSG_REFRESH_STATUS 'rfSt'

#endif // SETTINGS_WINDOW_H
