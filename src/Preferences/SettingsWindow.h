/*
 * SettingsWindow.h
 * Native Haiku Desktop Sharing Preferences UI
 */
#ifndef SETTINGS_WINDOW_H
#define SETTINGS_WINDOW_H

#include <Button.h>
#include <CheckBox.h>
#include <MessageRunner.h>
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>
#include <Window.h>

class Settings;

class SettingsWindow : public BWindow {
public:
	explicit SettingsWindow(Settings* settings);
	virtual ~SettingsWindow();

	virtual void MessageReceived(BMessage* msg);
	virtual bool QuitRequested();

private:
	void _UpdateServiceStatus();
	void _UpdateAuthControls();
	void _ShowFeedback(const char* text);
	BString _DetectConnectionUrl() const;

	Settings* fSettings;
	BStringView* fStatusValueView;
	BButton* fToggleServiceButton;
	BTextControl* fUrlControl;
	BButton* fCopyUrlButton;
	BTextControl* fPortInput;
	BCheckBox* fStartOnBoot;
	BCheckBox* fRequireAuth;
	BTextControl* fPasswordInput;
	BStringView* fPasswordHintView;
	BTextView* fCertView;
	BTextView* fKeyView;
	BButton* fApplyButton;
	BButton* fGenerateButton;
	BStringView* fFeedbackView;
	BMessageRunner* fStatusRunner;
	BMessageRunner* fFeedbackRunner;
};

#define MSG_APPLY_SETTINGS  'apsG'
#define MSG_GENERATE_CERTS  'gnCr'
#define MSG_TOGGLE_SERVICE  'tgSv'
#define MSG_TOGGLE_AUTH     'tgAu'
#define MSG_COPY_URL        'cpUr'
#define MSG_REFRESH_STATUS  'rfSt'
#define MSG_CLEAR_FEEDBACK  'clFb'

#endif // SETTINGS_WINDOW_H
