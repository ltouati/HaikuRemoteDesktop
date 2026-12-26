/*
 * ScreenCapture.cpp
 */
#include "ScreenCapture.h"
#include <InterfaceDefs.h>
#include <WindowScreen.h>
#include <OS.h>
#include <stdio.h>
#include <string.h>

ScreenCapture::ScreenCapture()
    : BDirectWindow(BRect(0, 0, 0, 0), "ScreenCapture", B_NO_BORDER_WINDOW_LOOK, B_NORMAL_WINDOW_FEEL,
                    B_NOT_MOVABLE | B_NOT_RESIZABLE | B_AVOID_FOCUS | B_AVOID_FRONT | B_NOT_ANCHORED_ON_ACTIVATE),
      fLock("ScreenCaptureLock"), fBitmap(nullptr), fDirectBits(nullptr), fDirectRowBytes(0), fUseDirect(false),
      fScreenBits(nullptr), fRowBytes(0), fWidth(0), fHeight(0), fCaptureView(nullptr) {
    fCaptureView = new BView(BRect(0, 0, 0, 0), "CursorTrackingView", B_FOLLOW_NONE, 0);
    fCaptureView->SetViewColor(B_TRANSPARENT_COLOR);
    AddChild(fCaptureView);
}

ScreenCapture::~ScreenCapture() {
    delete fBitmap;
    fBitmap = nullptr;
}

status_t
ScreenCapture::Init() {
    BScreen screen(B_MAIN_SCREEN_ID);
    if (!screen.IsValid()) return B_ERROR;

    BRect frame = screen.Frame();
    fWidth = (int32) frame.IntegerWidth() + 1;
    fHeight = (int32) frame.IntegerHeight() + 1;

    fLock.Lock();
    delete fBitmap;
    fBitmap = new BBitmap(BRect(0, 0, fWidth - 1, fHeight - 1), B_RGB32);
    if (!fBitmap || fBitmap->InitCheck() != B_OK) {
        delete fBitmap;
        fBitmap = nullptr;
        fScreenBits = nullptr;
        fRowBytes = 0;
        fLock.Unlock();
        return B_NO_MEMORY;
    }

    // Default to ReadBitmap until DirectConnected proves we have the real
    // hardware framebuffer (non-composited mode).
    fUseDirect = false;
    fScreenBits = (uint8 *) fBitmap->Bits();
    fRowBytes = (uint32) fBitmap->BytesPerRow();
    fFormat = fBitmap->ColorSpace();
    fLock.Unlock();

    if (Lock()) {
        MoveTo(0, 0);
        ResizeTo(0, 0);
        if (IsHidden())
            Show();
        SendBehind(nullptr);
        Unlock();
    }

    return B_OK;
}

void
ScreenCapture::Stop() {
    if (Lock()) {
        if (!IsHidden())
            Hide();
        Unlock();
    }

    fLock.Lock();
    fUseDirect = false;
    fDirectBits = nullptr;
    fDirectRowBytes = 0;
    fScreenBits = nullptr;
    fRowBytes = 0;
    delete fBitmap;
    fBitmap = nullptr;
    fLock.Unlock();
}

void
ScreenCapture::DirectConnected(direct_buffer_info *info) {
    fLock.Lock();

    switch (info->buffer_state & B_DIRECT_MODE_MASK) {
        case B_DIRECT_START:
        case B_DIRECT_MODIFY: {
            bool isCompositedWindowBuffer = false;
            if (info->bits != nullptr) {
                area_id bitsArea = area_for(info->bits);
                area_info areaInfo;
                if (bitsArea >= 0 && get_area_info(bitsArea, &areaInfo) == B_OK
                    && strcmp(areaInfo.name, "window buffer") == 0) {
                    isCompositedWindowBuffer = true;
                }
            }

            if (!isCompositedWindowBuffer && info->bits != nullptr) {
                fDirectBits = (uint8 *) info->bits;
                fDirectRowBytes = info->bytes_per_row;
                fBounds = info->window_bounds;
                fFormat = info->pixel_format;
                if (!fUseDirect) {
                    printf("ScreenCapture: using zero-copy BDirectWindow framebuffer\n");
                    fflush(stdout);
                }
                fUseDirect = true;
                fScreenBits = fDirectBits;
                fRowBytes = fDirectRowBytes;
            } else {
                if (fUseDirect || fDirectBits == nullptr) {
                    printf("ScreenCapture: compositor detected, using BScreen::ReadBitmap\n");
                    fflush(stdout);
                }
                fUseDirect = false;
                fDirectBits = nullptr;
                fDirectRowBytes = 0;
                if (fBitmap) {
                    fScreenBits = (uint8 *) fBitmap->Bits();
                    fRowBytes = (uint32) fBitmap->BytesPerRow();
                }
            }
            break;
        }

        case B_DIRECT_STOP:
            fUseDirect = false;
            fDirectBits = nullptr;
            fDirectRowBytes = 0;
            if (fBitmap) {
                fScreenBits = (uint8 *) fBitmap->Bits();
                fRowBytes = (uint32) fBitmap->BytesPerRow();
            } else {
                fScreenBits = nullptr;
            }
            break;
    }

    fLock.Unlock();
}

status_t
ScreenCapture::Capture(bool waitRetrace) {
    if (waitRetrace) {
        BScreen screen(B_MAIN_SCREEN_ID);
        screen.WaitForRetrace(33000);
    }

    fLock.Lock();
    bool useDirect = fUseDirect && fDirectBits != nullptr;
    if (useDirect) {
        fScreenBits = fDirectBits;
        fRowBytes = fDirectRowBytes;
        fLock.Unlock();
        return B_OK;
    }

    BBitmap *bitmap = fBitmap;
    fLock.Unlock();

    if (!bitmap) return B_NO_INIT;

    BScreen screen(B_MAIN_SCREEN_ID);
    if (!screen.IsValid()) return B_ERROR;

    status_t status = screen.ReadBitmap(bitmap, true);
    if (status == B_OK) {
        fLock.Lock();
        if (!fUseDirect) {
            fScreenBits = (uint8 *) bitmap->Bits();
            fRowBytes = (uint32) bitmap->BytesPerRow();
        }
        fLock.Unlock();
    }
    return status;
}
