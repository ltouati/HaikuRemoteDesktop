cmake_minimum_required(VERSION 3.10)
project(ScreenServer)

# Haiku build settings (AVX2 is dispatched at runtime via target("avx2") in VideoEncoder.cpp)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fstack-protector-strong -Wformat -Wformat-security")

if (RELEASE_MODE)
    add_definitions(-DRELEASE_MODE)
endif ()

# Include directories
include_directories(
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_BINARY_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_BINARY_DIR}
        ../InputDriver
)

# Find Protobuf
find_package(Protobuf REQUIRED)

# Find OpenSSL
find_package(OpenSSL REQUIRED)

# Find LibVPX
find_library(VPX_LIBRARY vpx REQUIRED)

# Find X264
find_library(X264_LIBRARY x264 REQUIRED)

# Generate Sources
protobuf_generate_cpp(PROTO_SRCS PROTO_HDRS messages.proto)
find_program(NPM_EXECUTABLE npm REQUIRED)

add_custom_command(
    OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/node_modules/.install-stamp"
    COMMAND ${NPM_EXECUTABLE} install
    COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_CURRENT_SOURCE_DIR}/node_modules/.install-stamp"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/package.json"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Installing npm dependencies..."
)

add_custom_target(npm_dependencies ALL 
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/node_modules/.install-stamp"
)
# Generate messages.js
# Generate messages.js
add_custom_command(
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/messages.js
        COMMAND node ${CMAKE_CURRENT_SOURCE_DIR}/node_modules/protobufjs-cli/bin/pbjs -t static-module -w closure -o ${CMAKE_CURRENT_BINARY_DIR}/messages.js ${CMAKE_CURRENT_SOURCE_DIR}/messages.proto
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/messages.proto "${CMAKE_CURRENT_SOURCE_DIR}/node_modules/.install-stamp"
        COMMENT "Generating messages.js from messages.proto into build dir"
)
add_custom_command(
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/style.css
        COMMAND node ${CMAKE_CURRENT_SOURCE_DIR}/node_modules/tailwindcss/lib/cli.js -i ${CMAKE_CURRENT_SOURCE_DIR}/input.css -o ${CMAKE_CURRENT_BINARY_DIR}/style.css
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/input.css ${CMAKE_CURRENT_SOURCE_DIR}/tailwind.config.js ${CMAKE_CURRENT_SOURCE_DIR}/index.html "${CMAKE_CURRENT_SOURCE_DIR}/node_modules/.install-stamp"
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Generating style.css from input.css"
)

add_custom_command(
    OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/index.html ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/messages.js ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/style.css ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/protobuf.min.js
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/src/UserlandServer/index.html ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_BINARY_DIR}/src/UserlandServer/messages.js ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_BINARY_DIR}/src/UserlandServer/style.css ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/node_modules/protobufjs/dist/protobuf.min.js ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/style.css ${CMAKE_SOURCE_DIR}/src/UserlandServer/index.html ${CMAKE_BINARY_DIR}/src/UserlandServer/messages.js "${CMAKE_CURRENT_SOURCE_DIR}/node_modules/.install-stamp"
)

# Build the C++ Screen Server

# Haiku Resources (attaches B_BACKGROUND_APP, "Remote Desktop" info, and BeOS vector icon)
if (NOT CMAKE_CROSSCOMPILING)
    find_program(RC_COMPILER rc)
    find_program(XRES_TOOL xres)
    find_program(RESATTR_TOOL resattr)
endif ()
find_program(PYTHON3_EXECUTABLE python3)

set(SERVER_RDEF "${CMAKE_CURRENT_SOURCE_DIR}/HaikuRemoteDesktop.rdef")
set(PREFS_RDEF "${CMAKE_CURRENT_SOURCE_DIR}/../Preferences/RemoteDesktopPreferences.rdef")
set(EMBED_RDEF_SCRIPT "${CMAKE_SOURCE_DIR}/scripts/embed-rdef.py")

if (RC_COMPILER AND XRES_TOOL)
    add_custom_command(
            OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/HaikuRemoteDesktop.rsrc
            COMMAND ${RC_COMPILER} -o ${CMAKE_CURRENT_BINARY_DIR}/HaikuRemoteDesktop.rsrc ${SERVER_RDEF}
            DEPENDS ${SERVER_RDEF}
            COMMENT "Compiling HaikuRemoteDesktop.rdef"
    )
    add_custom_target(screen_server_rsrc DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/HaikuRemoteDesktop.rsrc)

    add_custom_command(
            OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/RemoteDesktopPreferences.rsrc
            COMMAND ${RC_COMPILER} -o ${CMAKE_CURRENT_BINARY_DIR}/RemoteDesktopPreferences.rsrc ${PREFS_RDEF}
            DEPENDS ${PREFS_RDEF}
            COMMENT "Compiling RemoteDesktopPreferences.rdef"
    )
    add_custom_target(prefs_rsrc DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/RemoteDesktopPreferences.rsrc)
endif ()

add_executable(screen_server
        ${SCREEN_SERVER_SOURCES}
        server.cpp
        ScreenCapture.cpp
        VenusEncoder.cpp
        VideoEncoder.cpp
        NetworkServer.cpp
        NetworkUtils.cpp
        Settings.cpp
        InputDriverManager.cpp
        handlers/MousePacketHandler.cpp
        handlers/KeyPacketHandler.cpp
        handlers/PingPacketHandler.cpp
        handlers/ResolutionPacketHandler.cpp
        handlers/CodecPacketHandler.cpp
        handlers/FpsPacketHandler.cpp
        handlers/QualityPacketHandler.cpp
        handlers/AudioPacketHandler.cpp
        handlers/ClipboardPacketHandler.cpp
        handlers/PacketHandlerFactory.cpp
        OpusEncoder.cpp
        AudioCapture.cpp
        DeskbarTrayView.cpp
        messages.pb.cc
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/messages.js
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/style.css
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/index.html
        ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/protobuf.min.js
)

# Generate style.css

include_directories(handlers)

target_link_libraries(screen_server
        be
        media
        translation
        network
        game
        ${VPX_LIBRARY}
        ${X264_LIBRARY}
        ${Protobuf_LIBRARIES}
        OpenSSL::SSL
        OpenSSL::Crypto
)
set_target_properties(screen_server PROPERTIES ENABLE_EXPORTS ON)
target_link_options(screen_server PRIVATE -Wl,-z,relro,-z,now,-z,noexecstack)

if (RC_COMPILER AND XRES_TOOL)
    add_dependencies(screen_server screen_server_rsrc)
    add_custom_command(TARGET screen_server POST_BUILD
            COMMAND ${XRES_TOOL} -o $<TARGET_FILE:screen_server> ${CMAKE_CURRENT_BINARY_DIR}/HaikuRemoteDesktop.rsrc
            COMMENT "Attaching Haiku resources (B_BACKGROUND_APP / Remote Desktop) to screen_server"
    )
    if (RESATTR_TOOL)
        add_custom_command(TARGET screen_server POST_BUILD
                COMMAND ${RESATTR_TOOL} -O -o $<TARGET_FILE:screen_server> ${CMAKE_CURRENT_BINARY_DIR}/HaikuRemoteDesktop.rsrc
                COMMENT "Writing BFS attributes to screen_server"
        )
    endif ()
elseif (PYTHON3_EXECUTABLE)
    add_custom_command(TARGET screen_server POST_BUILD
            COMMAND ${PYTHON3_EXECUTABLE} ${EMBED_RDEF_SCRIPT} $<TARGET_FILE:screen_server> ${SERVER_RDEF}
            COMMAND ${PYTHON3_EXECUTABLE} ${EMBED_RDEF_SCRIPT} --verify $<TARGET_FILE:screen_server> "application/x-vnd.Haiku-ScreenCaster" ${SERVER_RDEF}
            COMMENT "Embedding Haiku resources (B_BACKGROUND_APP / Remote Desktop) into screen_server"
    )
endif ()


# Preferences Application
add_executable(HaikuRemoteDesktopPreferences
    ../Preferences/RemoteDesktopPreflet.cpp
    ../Preferences/SettingsWindow.cpp
    Settings.cpp
)

# Include directories for Preferences to find Settings.h
target_include_directories(HaikuRemoteDesktopPreferences PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(HaikuRemoteDesktopPreferences
    PRIVATE
    be
    network
    OpenSSL::Crypto
)
target_link_options(HaikuRemoteDesktopPreferences PRIVATE -Wl,-z,relro,-z,now,-z,noexecstack)

if (RC_COMPILER AND XRES_TOOL)
    add_dependencies(HaikuRemoteDesktopPreferences prefs_rsrc)
    add_custom_command(TARGET HaikuRemoteDesktopPreferences POST_BUILD
            COMMAND ${XRES_TOOL} -o $<TARGET_FILE:HaikuRemoteDesktopPreferences> ${CMAKE_CURRENT_BINARY_DIR}/RemoteDesktopPreferences.rsrc
            COMMENT "Attaching Haiku resources (Remote Desktop icon) to HaikuRemoteDesktopPreferences"
    )
    if (RESATTR_TOOL)
        add_custom_command(TARGET HaikuRemoteDesktopPreferences POST_BUILD
                COMMAND ${RESATTR_TOOL} -O -o $<TARGET_FILE:HaikuRemoteDesktopPreferences> ${CMAKE_CURRENT_BINARY_DIR}/RemoteDesktopPreferences.rsrc
                COMMENT "Writing BFS attributes to HaikuRemoteDesktopPreferences"
        )
    endif ()
elseif (PYTHON3_EXECUTABLE)
    add_custom_command(TARGET HaikuRemoteDesktopPreferences POST_BUILD
            COMMAND ${PYTHON3_EXECUTABLE} ${EMBED_RDEF_SCRIPT} $<TARGET_FILE:HaikuRemoteDesktopPreferences> ${PREFS_RDEF}
            COMMAND ${PYTHON3_EXECUTABLE} ${EMBED_RDEF_SCRIPT} --verify $<TARGET_FILE:HaikuRemoteDesktopPreferences> "application/x-vnd.Haiku-RemoteDesktopPreflet" ${PREFS_RDEF}
            COMMENT "Embedding Haiku resources (Remote Desktop icon) into HaikuRemoteDesktopPreferences"
    )
endif ()


