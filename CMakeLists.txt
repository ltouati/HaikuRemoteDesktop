cmake_minimum_required(VERSION 3.10)
project(HaikuRemoteDesktop)

# Global Output Directory (keeps things clean)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/dist)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/dist)

# Centralized Version
set(APP_VERSION "1.0.4-1")

# Configure PackageInfo
configure_file(PackageInfo.in PackageInfo @ONLY)

include_directories("/boot/system/develop/headers/private/kernel")

# Add Sub-projects
add_subdirectory(src/InputDriver)
add_subdirectory(src/UserlandServer)
add_subdirectory(src/RenkuShell)

message(STATUS "Build configured. output will be in: ${CMAKE_BINARY_DIR}/dist")

# Haiku Package Creation
find_program(PYTHON3_EXECUTABLE python3)
set(PACKAGE_NAME "HaikuRemoteDesktop-${APP_VERSION}-x86_64.hpkg")
set(STAGING_DIR "${CMAKE_BINARY_DIR}/package_staging")
set(EMBED_RDEF_SCRIPT "${CMAKE_SOURCE_DIR}/scripts/embed-rdef.py")
set(SERVER_RDEF "${CMAKE_SOURCE_DIR}/src/UserlandServer/HaikuRemoteDesktop.rdef")
set(PREFS_RDEF "${CMAKE_SOURCE_DIR}/src/Preferences/RemoteDesktopPreferences.rdef")

if (PYTHON3_EXECUTABLE)
    set(STAGE_EMBED_RESOURCES_CMD
        COMMAND ${PYTHON3_EXECUTABLE} ${EMBED_RDEF_SCRIPT} "${STAGING_DIR}/apps/HaikuRemoteDesktop/HaikuRemoteDesktop" "${SERVER_RDEF}"
        COMMAND ${PYTHON3_EXECUTABLE} ${EMBED_RDEF_SCRIPT} --verify "${STAGING_DIR}/apps/HaikuRemoteDesktop/HaikuRemoteDesktop" "application/x-vnd.Haiku-ScreenCaster" "${SERVER_RDEF}"
        COMMAND ${PYTHON3_EXECUTABLE} ${EMBED_RDEF_SCRIPT} "${STAGING_DIR}/preferences/Remote Desktop" "${PREFS_RDEF}"
        COMMAND ${PYTHON3_EXECUTABLE} ${EMBED_RDEF_SCRIPT} --verify "${STAGING_DIR}/preferences/Remote Desktop" "application/x-vnd.Haiku-RemoteDesktopPreflet" "${PREFS_RDEF}"
    )
else ()
    set(STAGE_EMBED_RESOURCES_CMD "")
endif ()

add_custom_target(package_haiku
    COMMENT "Building Haiku Package..."
    
    # 1. Clean Staging
    COMMAND ${CMAKE_COMMAND} -E remove_directory ${STAGING_DIR}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STAGING_DIR}
    
    # 2. Create Directory Structure
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STAGING_DIR}/apps/HaikuRemoteDesktop
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STAGING_DIR}/add-ons/input_server/devices
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STAGING_DIR}/add-ons/RenkuShell/ControlCenter
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STAGING_DIR}/add-ons/RenkuShell/Today
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STAGING_DIR}/add-ons/RenkuShell/Notifications
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STAGING_DIR}/settings/RenkuShell/notifications.d
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STAGING_DIR}/preferences
    COMMAND ${CMAKE_COMMAND} -E make_directory ${STAGING_DIR}/data/deskbar/menu/Preferences
    
    # 3. Copy Binaries
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:screen_server> ${STAGING_DIR}/apps/HaikuRemoteDesktop/HaikuRemoteDesktop
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:virtual_input_server_addon> ${STAGING_DIR}/add-ons/input_server/devices/virtual_input_server_addon
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:HaikuRemoteDesktopPreferences> "${STAGING_DIR}/preferences/Remote Desktop"
    ${STAGE_EMBED_RESOURCES_CMD}
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:renku_ds_toggle> ${STAGING_DIR}/add-ons/RenkuShell/ControlCenter/desktop-sharing
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:renku_ds_url> ${STAGING_DIR}/add-ons/RenkuShell/ControlCenter/desktop-sharing-url
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:renku_ds_today> ${STAGING_DIR}/add-ons/RenkuShell/Today/desktop-sharing
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:renku_ds_notifier> ${STAGING_DIR}/add-ons/RenkuShell/Notifications/desktop-sharing-notifier
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/src/RenkuShell/desktop-sharing.json ${STAGING_DIR}/settings/RenkuShell/notifications.d/desktop-sharing.json
    COMMAND chmod 0755
        ${STAGING_DIR}/add-ons/RenkuShell/ControlCenter/desktop-sharing
        ${STAGING_DIR}/add-ons/RenkuShell/ControlCenter/desktop-sharing-url
        ${STAGING_DIR}/add-ons/RenkuShell/Today/desktop-sharing
        ${STAGING_DIR}/add-ons/RenkuShell/Notifications/desktop-sharing-notifier
    COMMAND chmod 0644 ${STAGING_DIR}/settings/RenkuShell/notifications.d/desktop-sharing.json
    
    # 4. Copy Web Assets
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/src/UserlandServer/index.html ${STAGING_DIR}/apps/HaikuRemoteDesktop/index.html
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_BINARY_DIR}/src/UserlandServer/messages.js ${STAGING_DIR}/apps/HaikuRemoteDesktop/messages.js
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_BINARY_DIR}/src/UserlandServer/style.css ${STAGING_DIR}/apps/HaikuRemoteDesktop/style.css
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/src/UserlandServer/node_modules/protobufjs/dist/protobuf.min.js ${STAGING_DIR}/apps/HaikuRemoteDesktop/protobuf.min.js

    # 5. Copy License
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/LICENSE ${STAGING_DIR}/MIT

    # 6. Create Deskbar Preferences Symlink ("Remote Desktop")
    COMMAND ${CMAKE_COMMAND} -E create_symlink "../../../../preferences/Remote Desktop" "${STAGING_DIR}/data/deskbar/menu/Preferences/Remote Desktop"
    
    # 7. Create Package (Remove -b flag!)
    COMMAND package create -v -i ${CMAKE_BINARY_DIR}/PackageInfo -C ${STAGING_DIR} ${CMAKE_BINARY_DIR}/${PACKAGE_NAME}
    
    DEPENDS screen_server virtual_input_server_addon HaikuRemoteDesktopPreferences renku_ds_toggle renku_ds_url renku_ds_today renku_ds_notifier
)