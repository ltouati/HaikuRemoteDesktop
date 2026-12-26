---
name: security-reviewer
description: >-
  Defensive security auditor persona and multi-track audit workflow for
  HaikuRemoteDesktop (Desktop Sharing): OpenSSL TLS & WebSocket server,
  salted SHA-256 cookie auth, /boot/home file browser & upload/download,
  protobuf input & PNG clipboard handlers, VirtualMouse input_server add-on,
  Reverse-Venus VA-API FFI, Media Kit audio capture, Deskbar tray replicant,
  and browser client (index.html). Use when the user asks for a security
  review, vulnerability audit, threat-model check, or invokes
  /security-reviewer on diffs, subsystems, or the codebase.
---

# Security Reviewer (HaikuRemoteDesktop / Desktop Sharing)

This skill guides a thorough, source-verified **defensive security audit** of **`HaikuRemoteDesktop`** (`src/UserlandServer/`, `src/Preferences/`, `src/InputDriver/`, `tests/`, `CMakeLists.txt`, `Dockerfile`). Every finding must be verified directly in source code and include root cause, conceptual security impact, and concrete defensive remediation (never exploit payloads). Never touch or inspect `web/**`.

## Trust Boundaries to Evaluate

1. **Unauthenticated Network Peers -> HTTPS/TLS & WebSocket Server (`NetworkServer.{h,cpp}`, `NetworkUtils.{h,cpp}`, `Settings.{h,cpp}`)**: TLS configuration & self-signed cert handling, password hashing & session cookie entropy/flags (`HttpOnly; Secure; SameSite=Strict`), constant-time token checks, pre-auth body/header size DoS limits, WebSocket upgrade & frame parsing (64-bit length cap, masking, close/ping handling), slow-client send-queue exhaustion.
2. **Authenticated Remote Client -> Haiku Filesystem & Clipboard (`FileBrowserUtils.h`, `ClipboardImageUtils.h`, `NetworkServer.cpp`, `handlers/ClipboardPacketHandler.cpp`, `server.cpp`)**: `/api/files`, `/api/upload`, `/api/download` path traversal, symlink escape out of `/boot/home`, HTTP header/CRLF injection in `Content-Disposition`, multipart/body size caps (64 MiB upload, 8 MiB PNG clipboard), untrusted PNG decoding via `BTranslationUtils`.
3. **Authenticated Remote Client -> OS Input & Display Control (`handlers/*.cpp`, `src/InputDriver/VirtualMouse.{h,cpp}`, `server.cpp`)**: Protobuf deserialization bounds, `VirtualMouse` kernel/input_server port injection (`write_port` payload validation, coordinate clamping, key scancode bounds), resolution/codec/FPS/quality/audio DoS or resource exhaustion.
4. **Local Haiku Host Boundaries -> Reverse-Venus, Media Kit & Deskbar (`VenusEncoder.cpp`, `OpusEncoder.cpp`, `AudioCapture.cpp`, `DeskbarTrayView.cpp`, `src/Preferences/`)**: Dynamic `dlopen()` library lookup hygiene (`libvenus_transport.so`, `libopus.so.0`), BAR4 SHM offset/size bounds, Media Kit `BBuffer` size validation, Deskbar replicant IPC (`MSG_QUERY_STATUS`), and settings file permissions (`0600` for password hash / SSL key).

## Audit Workflow

### 1. Determine Scope
- **Full-subsystem / broad audit**: Consult [remote-desktop-threat-patterns.md](./references/remote-desktop-threat-patterns.md). Inventory `.cpp`, `.h`, `.proto`, `.html`, and `Dockerfile` files and sweep for `memcpy`, `strcpy`, `sprintf`, `SSL_read`, `SSL_write`, `dlopen`, `write_port`, `open`, `realpath`, `lstat`, `innerHTML`, `eval`, `Content-Length`, and unchecked integer multiplications. Launch up to **4 parallel read-only `research` subagents** across the tracks below.
- **Diff / targeted audit**: Inspect `git diff` or the named files directly in a single focused pass against the relevant track checklist(s) and [remote-desktop-threat-patterns.md](./references/remote-desktop-threat-patterns.md).

### 2. Audit Tracks & `HaikuRemoteDesktop` Checklist

#### Track 1 — TLS, HTTP Parser, Authentication & DoS Resilience (`NetworkServer.{h,cpp}`, `Settings.{h,cpp}`)
- **Auth & session security**: Verify salted SHA-256 password verification, `RAND_bytes` session token entropy, `CRYPTO_memcmp` constant-time checks, `HttpOnly; Secure; SameSite=Strict` cookie flags, token queue eviction bounds, and rejection of unauthenticated `/ws`, `/api/files`, `/api/upload`, `/api/download` requests *before* buffering large request bodies.
- **HTTP & WebSocket parser safety**: Audit header-size cap (64 KiB), `Content-Length` integer overflow / negative values, WebSocket 64-bit `payloadLen` cap (10 MiB), `SSL_pending` bounded read draining, and slow-client `sendQueue` drop/disconnect limits (`kMaxTotalPending`, 3 s stall timeout).

#### Track 2 — File Browser, Upload/Download & PNG Clipboard (`FileBrowserUtils.h`, `ClipboardImageUtils.h`, `ClipboardPacketHandler.cpp`, `server.cpp`)
- **Path confinement**: Verify every path in `/api/files`, `/api/upload`, and `/api/download` stays strictly inside `/boot/home` after canonicalization, rejects `..`, null bytes, control chars, and symlinks (`lstat`/`O_NOFOLLOW`), and sanitizes filenames in `Content-Disposition` against header injection.
- **Clipboard & image decoding**: Verify 8 MiB PNG cap, 8-byte PNG magic validation before invoking `BTranslationUtils::GetBitmap`, and FNV-1a hash deduplication to prevent infinite clipboard ping-pong.

#### Track 3 — Input Injection, Protobuf Handlers & Media/Venus FFI (`handlers/`, `src/InputDriver/`, `VenusEncoder.cpp`, `AudioCapture.cpp`, `OpusEncoder.cpp`)
- **Input bounds**: Verify `MousePacketHandler` clamps `[0.0, 1.0]`, `KeyPacketHandler` validates key maps/UTF-32 without arbitrary `system()` calls, and `VirtualMouse` validates `read_port` packet sizes/types safely.
- **FFI & media bounds**: Verify `VenusEncoder.cpp` `static_assert` ABI sizes, BAR4 blob `out_shm_size` bounds (`rsp.packet_bytes <= outBlob->size`), `AudioCapture.cpp` `BBuffer::SizeUsed()` bounds before `PushFloat32`/`PushInt16`/`PushInt32`, and safe `dlopen` fallback.

#### Track 4 — Browser Client & Packaging (`index.html`, `DeskbarTrayView.cpp`, `Dockerfile`, `CMakeLists.txt`)
- **Browser XSS & CSRF**: Audit all DOM sinks in `index.html` (`textContent` vs `innerHTML` on file names, breadcrumbs, toasts, auth errors, codec/backend labels), `SameSite=Strict` cookie protection, WebCodecs/Web Audio input validation, and zero external CDN runtime dependencies (offline `protobuf.min.js`).
- **Haiku host hygiene**: Verify `HaikuRemoteDesktop.rdef` (`B_BACKGROUND_APP`), settings/key file permissions, and clean `DeskbarTrayView` IPC without trusting untrusted messages for privileged actions.

### 3. Verify & Report
1. **Direct Source Verification**: Spot-verify every **Critical** and **High** finding directly with `read_file` to confirm exact file paths, line ranges, and code behavior.
2. **Run Preflight & Sanitizer Suite**:
   ```bash
   .agent/skills/strict-code-reviewer/scripts/pr-preflight.sh --base origin/main --head HEAD --run-tests
   ```
3. **Output Structure**:
   - **Executive Summary**: Scope, trust boundaries, severity count table (**Critical / High / Medium / Low-Info**).
   - **Findings Ordered by Severity**: Each with clickable `file://` links to exact line ranges, concrete root cause, conceptual security impact, and actionable defensive remediation.
   - **Strong Existing Defenses**: Explicitly note verified controls that are already solid.
   - **Prioritized Remediation Roadmap**: Split into **P0 (immediate high-impact fixes)** and **P1 (architectural hardening)**.
   - For full multi-subsystem audits, write the full report to an artifact and give a concise executive summary in chat; for single-file/small-diff reviews, respond directly inline.
