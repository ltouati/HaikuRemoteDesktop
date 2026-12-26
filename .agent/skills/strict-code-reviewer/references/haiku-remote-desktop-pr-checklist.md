# `HaikuRemoteDesktop` Pre-PR Validation Checklist & Defect Catalog

Focused checklist for **HaikuRemoteDesktop (Desktop Sharing)** covering TLS/WebSocket networking, authentication & file transfer, Reverse-Venus VA-API hardware encoding, x264/libvpx/Opus media pipelines, Media Kit audio capture, Deskbar tray replicant, Input Server add-on, and the browser WebCodecs client.

---

## 1. PR Size, Hygiene & Security-Sensitive Path Discipline

- **Diff size guideline:** Prefer keeping PRs `< 1,000` lines (`git diff --shortstat origin/main...HEAD`); split large features into pure logic + unit tests and Haiku/UI wiring.
- **Security-sensitive paths:** Changes touching `NetworkServer.cpp`, `NetworkServer.h`, `FileBrowserUtils.h`, `ClipboardImageUtils.h`, `handlers/ClipboardPacketHandler.cpp`, `src/InputDriver/VirtualMouse.cpp`, `VenusEncoder.cpp`, `Settings.cpp`, `index.html`, or `Dockerfile` require extra security scrutiny.
- **Hard workspace rule:** Never read, modify, or include anything under `web/**`.
- **Packaging & resources:** Keep `src/UserlandServer/HaikuRemoteDesktop.rdef` (`B_SINGLE_LAUNCH | B_BACKGROUND_APP`, `short_info = "Desktop Sharing"`), `ENABLE_EXPORTS ON` for `instantiate_deskbar_item`, and `Preferences/Desktop Sharing` Deskbar symlink intact.

---

## 2. Networking, Auth & File-Transfer Traps

- **Non-blocking TLS I/O:** Never call blocking `SSL_write` from the capture thread; enqueue onto per-client `sendQueue` and flush on `_NetworkLoop` via `select()` + `fWakePipe[2]`.
- **Auth & cookies:** Enforce salted SHA-256 session tokens with `HttpOnly; Secure; SameSite=Strict` and constant-time comparison (`CRYPTO_memcmp`); reject unauthenticated `/api/*` and `/ws` requests BEFORE buffering large POST bodies (pre-auth upload DoS).
- **File browser confinement (`FileBrowserUtils.h`):** Confine all `/api/files`, `/api/upload`, and `/api/download` paths strictly inside `/boot/home`; reject `..`, null bytes, control chars, and symlinks (`lstat` / `O_NOFOLLOW`) escaping `/boot/home`; sanitize `Content-Disposition` filenames against CRLF/quote header injection.
- **WebSocket & clipboard bounds:** Enforce the 10 MiB WebSocket frame cap in `_ParseWebSocketFrame`, 8 MiB PNG cap + 8-byte PNG magic check in `ClipboardImageUtils::IsValidPng`, and FNV-1a hash deduplication to prevent clipboard echo loops.

---

## 3. Video, Audio, Concurrency & Haiku API Traps

- **Encoder thread safety (`VideoEncoder.{h,cpp}`):** `SetBitrate()` and `SetFps()` are called from `ScreenApp`'s main thread while `Encode()` runs on `Screen Capture`. Always stage updates via atomics and apply in `_ApplyPendingReconfig()` on the capture thread.
- **Reverse-Venus VA-API (`VenusEncoder.cpp`):**
  - Keep `static_assert` wire struct sizes aligned with `renku-venus` protocol v1.
  - On `vaapi-kms`, logical `BScreen` resolution may differ from physical KMS scanout (`2880×1800` eDP-1): record initial `fActualWidth/Height` on the first KMS frame instead of triggering an infinite `MSG_KMS_RESIZE` restart loop.
  - Keep the Haswell `i965` `<= 1920×1080` (16-px aligned) downscale cap to prevent `gen75_mfc` `vcs0` hangs.
- **Media Kit audio capture (`AudioCapture.{h,cpp}`):**
  - Call `Run()` before `ControlPort()` in `NodeRegistered()`, and use `GetFreeInputsFor(Node(), ...)` before `Connect()`.
  - Tap `BMediaRoster::GetAudioMixer()` first (system playback) and accept `B_AUDIO_FLOAT`, `B_AUDIO_SHORT`, and `B_AUDIO_INT` without mutating non-wildcard format fields.
  - Mute host output downstream (`GetAudioOutput()` `B_MUTE` / `B_GAIN`, or `AudioMixer` `B_MASTER_GAIN` fallback — NEVER `AudioMixer` master `B_MUTE` which silences secondary outputs!) and guarantee `_SetHostOutputMuted(false)` on disable, `MSG_NO_CLIENTS`, `StopCapture()`, and destructor.
  - Never mute `fAudioCapture` inside `_StopCapture()` (which is called on video resolution/codec restarts).
- **Host CPU efficiency (`FrameOptimizer.h`, `server.cpp`):**
  - Keep `FrameChangeDetector` skipping RGB→YUV420 + encode on unchanged non-KMS frames and `AdaptiveFramePacer` backing off idle polling to 4 FPS with instant atomic input wakeup (`NotifyInputActivity()`).
  - Do not reintroduce unconditional periodic forced keyframes over reliable WebSocket/TCP.
- **Deskbar replicant (`DeskbarTrayView.{h,cpp}`):**
  - Export `instantiate_deskbar_item` (`ENABLE_EXPORTS ON`), poll `MSG_QUERY_STATUS` with bounded timeout, and auto-remove if the server exits.

---

## 4. Browser Client (`src/UserlandServer/index.html`) Traps

- **Protobuf routing:** Every new `InputEvent` field in `messages.proto` MUST have a matching branch in `sendEvent()` (`cleanPayload.type = ...`) and `PacketHandlerFactory::GetHandler()`.
- **WebCodecs resilience:** Use Level 5.1 (`vp09.00.51.08`) for VP9 (>1080p desktops), dynamic SPS parsing for H.264, strictly monotonic timestamps, and automatic `recoverVideoDecoder()` + keyframe request on decoder errors.
- **Canvas layout & mouse accuracy:** Compute exact aspect-preserving CSS `width`/`height` via `computeFittedCanvasSize()` so `canvas.getBoundingClientRect()` matches the rendered desktop 1:1 (never use `object-contain` or `100vw × 100vh` stretch).
- **Audio & `localStorage`:** Persist all sidebar controls including `haiku_audio_enabled` and `haiku_audio_volume`, and keep capture-phase gesture listeners active until `AudioContext.state === 'running'`.

---

## 5. Pre-PR Verification Commands

1. **Automated PR preflight + full test suite:**
   ```bash
   .agent/skills/strict-code-reviewer/scripts/pr-preflight.sh \
     --base origin/main --head HEAD --run-tests
   ```
2. **C++ unit tests (ASan + UBSan, `-Wall -Wextra -Werror`):**
   ```bash
   g++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror -Isrc/UserlandServer tests/iteration1_unit_test.cpp -o /tmp/t1 && /tmp/t1
   g++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror tests/cpu_opt_unit_test.cpp -o /tmp/t2 && /tmp/t2
   g++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror tests/iteration2_unit_test.cpp -o /tmp/t3 && /tmp/t3
   g++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror tests/iteration3_clipboard_test.cpp -o /tmp/t4 && /tmp/t4
   ```
3. **Client JS unit tests & syntax check:**
   ```bash
   node tests/test_client_modifiers.js
   node tests/test_client_layout.js
   node tests/test_client_webcodecs.js
   node tests/test_client_audio.js
   node tests/test_client_clipboard.js
   ```
4. **Cross-compile + `.hpkg` packaging + live Haiku verification:**
   - Build in `haiku-remote-desktop-builder`, attach `HaikuRemoteDesktop.rdef` via host `rc`/`xres`, package `.hpkg`, and verify live on target (`vaapi-kms` keyframe `avg_luma > 0`, Opus audio packets, Deskbar replicant loaded, zero OOMs).
