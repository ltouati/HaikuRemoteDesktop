# Desktop Sharing (Haiku Remote Desktop)

Access and control your Haiku desktop from any modern web browser — no client app required.

![Haiku desktop streamed in a web browser](docs/screenshots/web-desktop.png)

## Features

- **Zero-Install Web Client**: Open your Haiku desktop directly in Chrome, Edge, Safari, or Firefox on any computer on your network.
- **Smooth, Responsive Video**: Fast, low-latency screen streaming with automatic hardware acceleration when supported, plus customizable quality, frame rate, fullscreen, and scale-to-window modes.
- **System Audio Streaming**: Hear sound from your Haiku machine in your browser with built-in volume control and automatic host speaker muting while streaming.
- **Drag-and-Drop File Transfer**: Drop files onto the browser window to upload them to Haiku, or browse and download files from your Home folder right from the sidebar.
- **Clipboard Sync (Text & Images)**: Copy and paste both plain text and images seamlessly between your browser and Haiku.
- **Smart Keyboard & Mouse Control**: Full mouse, scroll wheel, and keyboard support with Mac/PC modifier presets and one-click shortcut actions.
- **Encrypted & Password-Protected**: Connections are encrypted over HTTPS, with optional password or PIN protection configurable in Haiku Preferences.
- **Native Haiku Integration**: Includes a **Desktop Sharing** Preferences panel, a compact Deskbar tray icon for quick status and control, and an option to start automatically on boot.

## Screenshots

| Browser Control Sidebar | Haiku Preferences Panel |
| :---: | :---: |
| ![Browser control sidebar showing video, display, and stream controls](docs/screenshots/web-sidebar.png) | ![Native Haiku Desktop Sharing Preferences window](docs/screenshots/haiku-preferences.png) |

## Quick Start

### 1. Install on Haiku

Download the latest `.hpkg` package from the [Releases](https://github.com/ltouati/HaikuRemoteDesktop/releases) page and install it:

```sh
pkgman install -y HaikuRemoteDesktop-*.hpkg
```

*(Or double-click the downloaded `.hpkg` file in Tracker to install via HaikuDepot.)*

### 2. Start Desktop Sharing

1. Open **Deskbar → Preferences → Desktop Sharing**.
2. Click **Start Service** (and optionally enable **Start automatically on boot** or set a **Password / PIN**).
3. Copy the **Connect URL** shown in the window (for example, `https://192.168.1.50:8443`).

### 3. Connect from Your Browser

1. Paste the Connect URL into any modern browser on the same network.
2. Accept the self-signed certificate prompt on first visit.
3. Enter your password/PIN if enabled — your Haiku desktop is ready to use!

---

<details>
<summary><strong>Developer &amp; Build Guide</strong> (Architecture, Building, Testing &amp; Cross-Compilation)</summary>

### Architecture

- **Screen Server (`src/UserlandServer/`)**: C++17 server handling screen capture (`BScreen` / `BDirectWindow` / KMS zero-readback), video encoding (`H.264`, `VP8`, `VP9`, `AV1`, `HEVC` via Reverse-Venus VA-API or `x264`/`libvpx`), Opus 48 kHz stereo audio capture via the Media Kit, TLS 1.2+ HTTP/WebSocket serving (OpenSSL), Protobuf control messages, `/boot/home` file browser, and the Deskbar tray replicant.
- **Virtual Input Add-on (`src/InputDriver/`)**: Haiku `input_server` device add-on (`VirtualMouse`) that injects absolute pointer coordinates, scroll events, and keyboard events directly into Haiku's input stream.
- **Preferences App (`src/Preferences/`)**: Native Haiku Preferences panel (`HaikuRemoteDesktopPreferences`) for service lifecycle, port, password/PIN (PBKDF2-HMAC-SHA256), boot autostart, and TLS certificate management.
- **Web Client (`src/UserlandServer/index.html`)**: Single-page Tailwind CSS client using WebCodecs (`VideoDecoder` / `AudioDecoder`), Web Audio API, MSE fallback, and Protobuf over WebSocket.

### Build Natively on Haiku (x86_64)

```sh
pkgman install cmake gcc make nodejs20 rsync protobuf_devel x264_devel libvpx_devel openssl3_devel npm
git clone https://github.com/ltouati/HaikuRemoteDesktop.git
cd HaikuRemoteDesktop
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
make -j$(nproc)
make package_haiku
```

### Cross-Compile & Package on Linux (Docker)

```sh
docker build -t haiku-remote-desktop-builder .
docker run --rm -v "$PWD:/work" haiku-remote-desktop-builder bash -c '
  set -euo pipefail
  mkdir -p /work/build && cd /work/build
  cmake .. \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=$CMAKE_TOOLCHAIN_FILE \
    -GNinja \
    -DProtobuf_PROTOC_EXECUTABLE=/usr/local/bin/protoc \
    -DRELEASE_MODE=ON \
    -DRC_COMPILER=OFF
  ninja package_haiku
'
```

The resulting `HaikuRemoteDesktop-<version>-x86_64.hpkg` is written to `build/`.

### Running Tests

Host unit tests (C++17 with AddressSanitizer + UBSan + `-Werror`, plus Node.js client tests):

```sh
.agent/skills/strict-code-reviewer/scripts/pr-preflight.sh --base origin/main --head HEAD --allow-oversize --run-tests
```

### CI & Automated Releases

Pushes to `main` and `v*` tags trigger [`.github/workflows/ci-release.yml`](.github/workflows/ci-release.yml), which runs all C++/JS tests, cross-compiles and packages the `.hpkg` in Docker, generates SHA-256 checksums, and publishes a GitHub Release with changelog notes.

</details>

## License

MIT License
