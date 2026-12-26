/*
 * InputDriverManager.cpp
 */
#include "InputDriverManager.h"
#include <Application.h>
#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <FindDirectory.h>
#include <Messenger.h>
#include <Path.h>
#include <Roster.h>
#include <stdio.h>

#define DRIVER_NAME "VirtualMouse"
#define DRIVER_FILENAME "virtual_input_server_addon.so"

InputDriverManager::InputDriverManager() = default;

InputDriverManager::~InputDriverManager() = default;

status_t
InputDriverManager::InstallDriver() {
    if (!be_app) return B_NO_INIT;

    app_info info;
    if (be_app->GetAppInfo(&info) != B_OK) return B_ERROR;
    BPath srcPath(&info.ref);
    srcPath.GetParent(&srcPath);
    srcPath.Append(DRIVER_FILENAME);

    BEntry srcEntry(srcPath.Path());
    if (!srcEntry.Exists()) {
        fprintf(stderr, "Driver file not found at: %s\n", srcPath.Path());
        return B_ENTRY_NOT_FOUND;
    }

    BPath destDir;
    if (find_directory(B_USER_NONPACKAGED_ADDONS_DIRECTORY, &destDir) != B_OK)
        return B_ERROR;

    destDir.Append("input_server/devices");
    create_directory(destDir.Path(), 0755);

    BPath destPath(destDir);
    destPath.Append(DRIVER_NAME);

    BPath tmpPath(destDir);
    tmpPath.Append(DRIVER_NAME ".tmp");

    printf("Installing driver to: %s\n", destPath.Path());

    BFile srcFile(&srcEntry, B_READ_ONLY);
    if (srcFile.InitCheck() != B_OK) return srcFile.InitCheck();

    BFile tmpFile(tmpPath.Path(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
    if (tmpFile.InitCheck() != B_OK) return tmpFile.InitCheck();

    uint8 buf[65536];
    ssize_t nRead;
    while ((nRead = srcFile.Read(buf, sizeof(buf))) > 0) {
        ssize_t written = 0;
        while (written < nRead) {
            ssize_t w = tmpFile.Write(buf + written, (size_t)(nRead - written));
            if (w <= 0) {
                BEntry(tmpPath.Path()).Remove();
                return B_IO_ERROR;
            }
            written += w;
        }
    }
    if (nRead < 0) {
        BEntry(tmpPath.Path()).Remove();
        return (status_t)nRead;
    }

    BEntry tmpEntry(tmpPath.Path());
    if (tmpEntry.Rename(destPath.Path(), true) != B_OK) {
        tmpEntry.Remove();
        return B_IO_ERROR;
    }

    return _RestartInputServer();
}

status_t
InputDriverManager::UninstallDriver() {
    BPath destPath;
    if (find_directory(B_USER_NONPACKAGED_ADDONS_DIRECTORY, &destPath) != B_OK)
        return B_ERROR;

    destPath.Append("input_server/devices");
    destPath.Append(DRIVER_NAME);

    BEntry destEntry(destPath.Path());
    if (destEntry.Exists()) {
        printf("Removing driver: %s\n", destPath.Path());
        destEntry.Remove();
    } else {
        return B_OK;
    }

    return _RestartInputServer();
}

status_t
InputDriverManager::_RestartInputServer() {
    printf("Restarting Input Server...\n");
    BMessenger inputServer("application/x-vnd.Be-input_server");
    if (inputServer.IsValid()) {
        inputServer.SendMessage(B_QUIT_REQUESTED);
    }

    snooze(1000000);

    if (!be_roster->IsRunning("application/x-vnd.Be-input_server")) {
        printf("Input Server not running, launching...\n");
        be_roster->Launch("application/x-vnd.Be-input_server");
    }

    return B_OK;
}
