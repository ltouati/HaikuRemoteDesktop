# High-Yield Security & Vulnerability Patterns for `HaikuRemoteDesktop`

Empirical vulnerability patterns mapped directly to **HaikuRemoteDesktop (Desktop Sharing)** attack surfaces, trust boundaries, and unit-test regression suites.

---

## 1. Dominant Root-Cause Classes Relevant to `HaikuRemoteDesktop`

1. **Pre-Auth & Post-Auth HTTP/WebSocket DoS & Memory Exhaustion (`NetworkServer.cpp`)**
   - Buffering unbounded `Content-Length` POST bodies before checking authentication cookies (`/api/upload`).
   - Uncapped 64-bit WebSocket `payloadLen` causing multi-gigabyte `std::vector` allocations or integer wraparound in `headerSize + payloadLen`.
   - Slow or stalled WebSocket clients growing `sendQueue` without bound or blocking the capture thread on synchronous `SSL_write`.
   - Unbounded `SSL_pending` read loops starving `select()` and other connected clients.
2. **Path Traversal, Symlink Escape & Header Injection (`FileBrowserUtils.h`, `NetworkServer.cpp`)**
   - Serving or writing files outside `/boot/home` via `../`, URL-encoded `%2e%2e`, null bytes, or symlinks inside `/boot/home` pointing to `/boot/system` or `/boot/home/config/settings`.
   - Unsanitized filenames interpolated into `Content-Disposition: attachment; filename="..."` enabling HTTP response splitting (`\r\n`) or quote breakout.
   - Re-rendering server-supplied filenames or directory paths via `innerHTML` in `index.html` (stored/reflected DOM XSS from malicious filenames on `/boot/home`).
3. **Authentication & Session Token Weaknesses (`NetworkServer.cpp`, `Settings.cpp`)**
   - Non-constant-time token/hash comparisons (`strcmp` instead of `CRYPTO_memcmp`), weak PRNG (`rand()` instead of `RAND_bytes`), or missing `HttpOnly; Secure; SameSite=Strict` cookie attributes.
   - World-readable settings or TLS private key files on disk.
4. **Concurrency, Teardown UAF & Encoder State Corruption (`VideoEncoder.cpp`, `AudioCapture.cpp`, `server.cpp`)**
   - Calling `vpx_codec_enc_config_set()` or `x264_encoder_reconfig()` from `ScreenApp`'s main thread concurrently with `Encode()` on `Screen Capture`.
   - Tearing down `NetworkServer`, `ScreenCapture`, or `AudioCaptureNode` while worker threads are still broadcasting or calling `BufferReceived()`.
   - Leaving host speakers muted if `AudioCaptureNode` exits via error/signal without running `_SetHostOutputMuted(false)`.
5. **Untrusted Media / Clipboard / FFI Payloads (`ClipboardPacketHandler.cpp`, `VenusEncoder.cpp`, `AudioCapture.cpp`)**
   - Passing oversized or non-PNG blobs into `BTranslationUtils::GetBitmap()` without magic + 8 MiB size checks.
   - Trusting `rsp.packet_bytes` from `VenusEncoder` without checking `rsp.packet_bytes <= outBlob->size`.
   - Arithmetic overflow in `width * height * 4` or `stride * height` when allocating or copying framebuffers/BAR4 blobs.
6. **Input Server & Browser Client Boundary (`VirtualMouse.cpp`, `KeyPacketHandler.cpp`, `index.html`)**
   - Unclamped mouse coordinates or unvalidated key strings passed into `input_server`.
   - Missing `sendEvent()` type routing causing silent `InputEvent type: 0` drops.

---

## 2. Verification Entry Points

- **Automated preflight + all C++ (ASan+UBSan) & JS unit tests:**
  ```bash
  .agent/skills/strict-code-reviewer/scripts/pr-preflight.sh \
    --base origin/main --head HEAD --run-tests
  ```
- **Targeted unit tests:**
  - `tests/iteration1_unit_test.cpp` (`QualityProfile`, `FileBrowserUtils` traversal/header-injection)
  - `tests/cpu_opt_unit_test.cpp` (`FrameChangeDetector`, `AdaptiveFramePacer`)
  - `tests/iteration2_unit_test.cpp` (`AudioRingAccumulator`, silence gate, audio wire magic)
  - `tests/iteration3_clipboard_test.cpp` (`ClipboardImageUtils` PNG magic, 8 MiB cap, FNV-1a hash)
  - `tests/test_client_*.js` (modifiers, canvas layout, WebCodecs VP9/recovery, Opus audio, PNG clipboard)
