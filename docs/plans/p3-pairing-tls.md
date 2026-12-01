# Plan: pairing + TLS-PSK (PR 3 path), host and knob

- **Spec:** https://github.com/codeOfDUlbrich/agentpet-device-protocol — `SPEC.md` §3, §4, §6, §6.1, §7
- **Status:** draft for review, 2026-12-01
- **Goal:** a knob paired through the Settings sheet talks to AgentPet only over TLS-PSK, with commands applied.
  Nothing unauthenticated remains except pairing and the debug-only dev mode.

## Facts this plan builds on
- **AgentPet:**
  - no CryptoKit or Keychain code yet (CryptoKit is available from macOS 13);
  - no `#if DEBUG` gating yet;
  - the server is `DeviceBridgeServer` (NWListener + WebSocket, port 47629) and the controller is
    `DeviceBridgeController`.
- **Knob:**
  - mbedTLS from ESP-IDF 5.5.4, with PSK and ChaCha20-Poly1305 currently off in sdkconfig;
  - `deviceId` is the MAC address in hex, and the spec now asks for a random one;
  - no physical knob press, so the touch screen is the confirm input.
- **Spike (2026-12-01):**
  - **Proven:** Network.framework TLS 1.2 PSK with 0xCCAC, per-identity keys on one listener; the firmware TLS
    client compiles.
  - **Unproven:** a TLS handshake on the real ESP32, and whether open sessions survive a listener restart.
- **Host-side C tests:** no mbedTLS on the Mac, but OpenSSL 3.6 and libsodium are there.

## Order: risks first, then vertical slices

Each slice ends with something runnable and a test.

### S0. Shared pairing vectors (protocol repo)
A small **Python reference implementation** of every crypto step in SPEC §6, in
`conformance/reference/pairing.py`:
- the commitment C, the transcript T, SAS and K;
- `K_conf` / `K_auth`, the confirm MACs, the PSK, the PSK identity, and the `auth` MAC.

It generates `conformance/golden/pairing-v1.json`: about 6 valid vectors, plus invalid ones (all-zero S, wrong
commitment, altered T fields).
- **Test:** Python unit tests.
- **Why first:** Swift and C are later checked byte for byte against these vectors. That removes the biggest
  interoperability risk before any app code exists.

### S1. Hardware de-risk: TLS-PSK on the real knob
- **Setup:** firmware branch with a debug-only test path. It uses a fixed test PSK, connects with
  `ext_transport` (`esp_transport_ssl` + PSK hint, suites `{0xCCAC}`) to the Swift spike server, and runs
  hello/echo.
- **Measure:**
  - handshake time;
  - heap and PSRAM;
  - FPS during the handshake;
  - behaviour at the weak RSSI (-88 dBm).
- **Also test with the Swift spike:** do open sessions survive restarting the listener with a changed key set?
  The answer decides how §6 "Listener and keys" is implemented.
- **Test:** console log plus server log; the numbers are recorded in `docs/reviews/tls-psk-spike.md`.
- **Exit:** a TLS session on the knob is stable for 10 minutes and survives a reconnect. If it doesn't, stop and
  revisit the transport before S2.

### S2. Pairing core, pure, on both sides
- **Host** (`AgentPetCore/DevicePairing.swift`):
  - the state machine (spec §6, "Pairing state machine") as a pure type driven by events;
  - crypto with CryptoKit (`Curve25519.KeyAgreement`, `HKDF<SHA256>`, `HMAC<SHA256>`);
  - all-zero shared-secret check, constant-time compare, erasure.
  - **Tests:** the golden vectors; every order violation, repeated message and wrong-connection case from the
    review (N1).
- **Knob** (`pet/main/pairing.c` + `crypto_port.h`):
  - the same state machine in C;
  - crypto behind a small port interface: mbedTLS on the device, OpenSSL in host tests.
  - **Tests:** host tests under ASan/UBSan against the same vectors.
  - **On the device:** a debug-build self-test at boot runs the mbedTLS port against two vectors, so the real
    crypto path is checked too.
- **Exit:** both sides pass every vector, including the invalid ones.

### S3. Host: pairing over the open port, Settings sheet, Keychain
- **Gating:** the bridge is wrapped in `#if DEBUG` (maintainer decision). Release builds contain no listener code
  path.
- **Settings sheet:**
  - "Desk devices" shows the paired devices: name, last seen, IP, Remove.
  - "Pair new device…" opens a sheet that turns on the pairing window and shows the code and Allow/Deny.
  - The window is never activated programmatically (no focus stealing).
  - Closing the sheet aborts the attempt.
- **Keychain:** `hostId`, and per device the K and `deviceId`. Attribute `…AfterFirstUnlockThisDeviceOnly`, no
  sync.
- **Server:**
  - the open port handles only `hello`/`welcome`/`pair_*`/`error`;
  - limits per spec §3;
  - a second `pair_request` aborts both attempts;
  - 3 attempts per window.
- **Test:** a Python fake device (in the protocol repo's `conformance/`, using the S0 reference) pairs against the
  dev build: OK, Deny, timeout, code mismatch, concurrent attempts, closing the sheet. Plus Swift integration
  tests on loopback.

### S4. Knob: pairing UI and key storage
- **Settings page:** "Pair with Mac".
  - It connects to the open port of the host it found, shows the 6-digit code large, and confirms with a
    **Confirm** button (tap), or cancels with a Cancel button or a knob turn.
  - On success it stores `hostId`, the host name and K in NVS. Development builds use plain NVS and the README
    says so.
  - NVS encryption plus flash encryption are documented as a release profile, not switched on yet: they fuse
    eFuses on your knob irreversibly, so that needs a separate decision.
- **`deviceId`:** random, created once and stored in NVS. It replaces the MAC.
- **Test:** knob against the dev build: pair, code matches on both screens, a re-pair replaces the old pairing,
  Deny, timeout.

### S5. Host: paired TLS listener, `auth`, commands
- **Second listener** on `tlsPort` (47630): TLS 1.2 PSK with 0xCCAC, the opaque PSK identities computed from the
  stored keys.
  - It restarts on pairing changes, serialised and coalesced, as S1 found out.
  - `tlsPort` goes into the TXT record.
- **`auth`:** `welcome` with a challenge, `auth` checked against the K stored for that `deviceId`. Only then
  `controller`, and the full set is sent.
- **Commands:** `select_pet`, `set_setting` (4-key allowlist, strict types) and `pet_tap` are applied on the main
  actor, after checking again that the pairing still exists.
- **Unpairing:** atomic revoke, close the sessions, `unpaired` over TLS.
- **Dev mode** (debug only, off by default, labelled "insecure"): the open port also serves the display data, the
  same as today.
- **Test:** the Python fake device over TLS (Python 3.13 `ssl` PSK, as in the spike) covers `auth` ok and bad,
  a device paired as A claiming to be B, commands, unpair during a session, and the listener restart. Plus a test
  that **nothing listens while the bridge is off**.

### S6. Knob: paired session
- **Connection:** reconnect per spec §3:
  - the stored `hostId` decides which host is the right one;
  - try the last address first, then every advertised one;
  - never fall back to the open port.
- **Session:** TLS client (S1 path) → `hello` → `auth` → data. Commands go out over TLS: pet selection, settings,
  petting.
- **"Forget Mac":** unpair with an acknowledgement, plus "forget anyway" after 5 s.
- **Clear cache** and factory reset delete K, `hostId` and the asset cache.
- **Speed:** the "FPS" label becomes "Speed" (`animationSpeed`, while still reading `animationFPS`).
- **Test:**
  - 1 hour of normal use with real agents;
  - switching the pet on the knob changes it on the Mac and vice versa;
  - removing the knob on the Mac drops it at once;
  - a WiFi drop and Mac sleep/wake reconnect.

### S7. Verification and review
- **Security review of the implementation:** one independent session against SPEC §3/§6 and the code, both
  repos.
- **Conformance:** the fake device and fake host from S3/S5 go into `conformance/`, and their check lists become
  the §9 conformance tests.
- **README updates:** both repos, including the honest note on key storage in development builds.

## What it does not include
- **PR splitting and upstream PRs:** waiting for #93 (maintainer decision).
- **Approvals** (spec §11.1), split mode, the e-ink formats.
- **Switching on ESP32 flash encryption / Secure Boot:** irreversible eFuse burning, so a separate decision.

## Rough size
| Slices | Size |
|---|---|
| S0, S1 | small, about one agent run each |
| S2 | medium (two languages) |
| S3, S5 | the largest (Swift: server, UI, Keychain) |
| S4, S6 | medium (firmware UI + network) |

S0 and S1 can run in parallel. S2's host and knob halves can run in parallel once S0 is done.
