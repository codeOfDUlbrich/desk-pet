# Follow-up security review: AgentPet Device Protocol v1 (reworked draft)

- **Spec reviewed:** `agentpet/docs/specs/2026-11-30-device-protocol.md`, 539 lines, with the "Changes" entry
  "pairing reworked to the BLE-SC pattern … Paired sessions over TLS 1.2 with a PSK". Line numbers (`L123`) refer
  to this version.
- **Inputs:** `security-review-A.md`, `security-review-B.md`, `SUMMARY.md` (stands in for review C), and
  `tls-psk-spike.md`. I treated the spike's constraints as fixed: TLS 1.2 only, a key set fixed per listener, the
  server can't learn the PSK identity, and two ports.
- **Method:** a design review of the text, read-only. No code was read, nothing was run and nothing was connected
  to.
- **Threat classes:** T1 web page, T2 LAN peer, T3 active LAN MITM, T4 brief physical access, T5 malicious host,
  T6 malicious device.
- **Review C ids:** review C isn't on disk. `C-AP1`…`C-AP11` are the eleven rows of SUMMARY.md's "What the reviews
  agreed on" table, in order. Any finding unique to C that SUMMARY doesn't list could not be checked.

---

## 1. Verdict

**Not yet. It needs one wording pass first, and every fix below is text only.** The rework does what the three
reviews asked:
- the pairing now has the structure of BLE LE Secure Connections numeric comparison, and it is sound **as
  written** (§3 below);
- TLS-PSK closes the whole host→device integrity class (forged `unpaired`, consent spoofing, MITM blobs) and
  removes the canonical-JSON problem.

Two gaps should still be closed before posting it upstream, because each one invites an implementation that
quietly undoes a main fix:

1. **N1: the pairing has no state machine.** Nothing forbids a second `pair_commit` after the device has revealed
   `N_D`, or a second `pair_nonce` after the host has revealed `N_H`. A natural "store the latest message" handler
   brings back full SAS grinding, the original Critical finding (T3).
2. **N2: stale and contradictory message tables.**
   - §4 and §7 still describe the dropped design: `hello.auth`, `pair_challenge`, `auth_ok`, an optional
     `challenge`.
   - The spec never says that `auth` is refused on the open port, or that the host sends nothing before `auth`
     succeeds on the paired port.

**Top remaining risks, after those two:**
- **N3:** the two-port connection limits are ambiguous. As one reading goes, a T2 peer can fill the paired pool
  with stalled TLS handshakes.
- **N4:** approvals (§11.1) are effectively unblocked now that TLS exists, with no per-device opt-in, no
  key-storage requirement, and a contradiction about file paths in summaries.
- **N5:** the viewer data set is ambiguous, and the §6 role table contradicts it.
- **Untested (not a spec defect):**
  - the TLS-PSK handshake on the real ESP32 (it was only compiled);
  - whether open TLS connections survive a restart of the paired listener (SUMMARY next steps).

  The spec's revocation and reconnect wording depends on both.

---

## 2. Resolution table

Status values: **Resolved**, **Partly** (the main point is addressed but something named in the finding is
missing), **Unresolved**, **Moot** (the design that made it a problem is gone).

### Review A

| Id | Status | Evidence / what is missing |
|---|---|---|
| A-F1 SAS has no commitment | **Resolved** | L190–196: "`C = HMAC-SHA256(key=N_H, … ‖ PK_H ‖ PK_D)`" and "The device sends this only after it has received `C`". Checked in both attacker orderings (§3.1). The residual risk from a missing state machine is N1. |
| A-F2 low-order point | **Resolved** | L198: "An all-zero `S` (low-order point) aborts"; L222: "Keys are 32 bytes … any other length aborts". Constant-time comparison isn't stated (N9). |
| A-F3 approvals over unsigned data | **Partly** | The transport part is fixed: TLS (L80–81, L283–284). Still missing: A's per-device "Allow approvals from devices" opt-in and the rule that no stolen K grants approvals. §11.1 also contradicts itself on paths. See N4. |
| A-F4 canonical JSON / ambiguous MAC input | **Moot** | L283: "messages carry no signatures, counters or MACs of their own". The remaining MACs are over binary T or fixed-layout fields. The encoding of `challenge` inside the `auth` MAC is unstated (§4, ambiguity 3). |
| A-F5 device doesn't confirm; `pair_ok` unauthenticated | **Resolved** | L204–215: confirmation on both devices, `pair_confirm`, `pair_ok.mac`, and "Only then do both store the pairing". L184–185: "Devices without an input can't pair". Which `hostId` gets stored is ambiguous (N6). |
| A-F6 reconnect auth without channel binding; `unpaired` forgeable | **Resolved** | `auth` now runs inside TLS (L236–241). L259–260: "acts on `unpaired` … only when they arrive over its TLS session". 32-byte challenge (L237). Leftover ambiguities: `hello.auth` and `auth_ok` (N2). |
| A-F7 caps without bounds | **Resolved** | L148–163: the range table, "error `bad_request` and the session closes", one conversion at a time globally, ≤ 1 queued per device, cancel on replace. L68: `request_asset` ≤ 2/s. A residual on cache size is N8. |
| A-F8 slots and pairing window | **Partly** | Resolved: L62–67 (4 unpaired / 8 paired / 2 per IPv4 or /64), L176–179 (3 attempts in total, abort both). New problems: the eviction rule (L67) doesn't fit two ports, and handshake slots on the paired port are undefined (N3). |
| A-F9 viewer leakage, art to strangers | **Partly** | L87–98: ask on first enable, reduced set, project names to paired devices only, `welcome.host` = the Bonjour name. Thumbnails still go to viewers by default. The set itself is ambiguous and contradicts the §6 table (N5). |
| A-F10 asset bounds | **Partly** | L415–439 make most checks normative, and cache file names come only from validated hashes (L437). Still missing: endianness of the APK1/APT1/chunk integers (only RLE says little-endian, L391); a limit on host→device JSON size; clip `fps` ≥ 1 or "ignore fps"; a device cache size or eviction bound; malformed golden blobs in the kit (§9). |
| A-F11 role / state-machine gaps | **Unresolved** | No rule on a repeated `hello` or `auth`, or on a `hello` claiming a connected device's `deviceId`. `set_setting` typing is still only "bool or int" (L338). See N1, N2, N3. |
| A-F12 static host key, Keychain, ESP32, lost device | **Partly** | Resolved: ephemeral `PK_H` (L191); `hostId` is random bytes (L44); `kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly`, "never synced" (L267–268). Missing: flash encryption in **Release** mode plus Secure Boot v2 (L273–274 only says "NVS encryption with flash encryption"); "last seen"/IP in the device list; "Remove all devices + rotate `hostId`". |
| A-F13 minor | **Partly** | Resolved: the name is cleaned (L206); the 3-failure close is moot. Unresolved: try every resolved address before backing off (relevant again for `tlsPort`, N10); `error.message` length cap; HTTP 400 and header limits for requests that aren't upgrades. |

### Review B

| Id | Status | Evidence / what is missing |
|---|---|---|
| B-F1 SAS grinding | **Resolved** | As for A-F1. B's exact construction was adopted (L190–196). |
| B-F2 transcript not validated or bound | **Resolved** | L199–203: T covers both keys, both nonces, `hostId` and `deviceId`, and is used as `salt=SHA-256(T)` for both the SAS and K. L210–213: key confirmation. "The device computes `hostId` from `PK_H`" is moot now that `hostId` is random and bound into T, but the device must store the `hostId` from T (N6). |
| B-F3 forged `unpaired` | **Resolved** | TLS integrity (L283–284) and L259–260. B's UX point ("Pairing removed on host. Re-pair?" after a failed auth, with user confirmation) is not specified (ambiguity 6). |
| B-F4 approvals consent spoofing | **Partly** | As for A-F3. Also missing: "approval rights … offered only to devices that declare encrypted key storage". |
| B-F5 device stores K without confirming | **Resolved** | L204–215. The spec chose the stricter option: display-only devices can't pair at all. |
| B-F6 caps resource exhaustion | **Resolved** | L148–163. Values are rejected rather than clamped; that is A's wording and it is fine. |
| B-F7 slot and pairing exhaustion | **Partly** | No rule that a role-`none` connection which isn't pairing is closed after 10 s. Two-port pools are ambiguous (N3). |
| B-F8 dialog race and spoofing | **Resolved** | L178–179 (abort both), L205–208 (cleaned name, deviceId suffix, IP, "Allow only if the same code…", "replaces the existing pairing"). |
| B-F9 activity metadata to viewers; host linkable | **Partly** | Project names, `tokensToday`, `days` and `achievements` are excluded (L94–96). Not addressed: `agents[].kind` (B asked for it to be controller-only); the default instance name "AgentPet" rather than the ComputerName; `hostId` as a cross-network tracker in TXT (B marked this optional). See N5. |
| B-F10 loose asset/chunk format | **Partly** | As for A-F10. Also missing: B's "a device MAY close on a host message > 16 KiB", and clamping `durationMs` and `animationSpeed` on the device. |
| B-F11 canonical JSON | **Moot** | As for A-F4. |
| B-F12 reconnect auth under-bound; hostId spoof DoS | **Partly** | Binding: resolved by TLS. DoS: B's "try the other addresses or instances advertising that hostId before backing off" is not specified, and `tlsPort` adds a new field to spoof (N10). |
| B-F13 FNV implies integrity | **Resolved** (B's second option) | L438–439: "FNV hashes identify the cache entry; they say nothing about where the data came from". For paired devices, TLS removes the MITM. A residual for viewer caches is in N8. |
| B-F14 key storage details | **Partly** | Keychain: resolved. ESP32 Release-mode flash encryption, Secure Boot v2, eFuse HMAC key and JTAG: missing. Last-seen time and IP: missing. Device-initiated unpair while the host is offline: unspecified (no acknowledgement message is defined). |

### SUMMARY.md agreed rows (review C)

| Id | Status | Evidence / what is missing |
|---|---|---|
| C-AP1 SAS without commitment | **Resolved** | L187–203. N1 is a residual. |
| C-AP2 low-order points | **Resolved** | L198, L222. |
| C-AP3 only the host confirms | **Resolved** | L204–215. |
| C-AP4 host→device unsigned; approvals | **Resolved** for transport, **Partly** for approvals | L79–81 and L283–284. §11.1 is in N4. |
| C-AP5 canonical JSON | **Moot** | L283. |
| C-AP6 asset bounds | **Partly** | L415–439. Endianness, JSON size, fps and cache bound are open (see A-F10). |
| C-AP7 caps ranges | **Resolved** | L148–163. |
| C-AP8 slots and pairing window | **Partly** | See A-F8 and N3. |
| C-AP9 dialog spoofing | **Resolved** | L205–208. |
| C-AP10 viewers get too much | **Partly** | See N5. |
| C-AP11 key storage, lifecycle, revocation | **Partly** | Keychain and revocation are resolved (L254–256: "atomically revokes the pairing and every live session"; re-check before every command, L256 and L285). ESP32 hardening profile and device-side unpair acknowledgement are open. |

SUMMARY's decisions 1–4 are reflected in the text. Decision 4 ("approvals stay blocked until the session is
authenticated in both directions") is now **met by TLS**, so as written it no longer blocks anything (N4).

---

## 3. Answers to the specific questions

### 3.1 Pairing (§6 steps 1–7) against BLE LE Secure Connections numeric comparison

**Commitment ordering: correct in both attacker orderings, as written.** Let M sit between device D and host H.
On the D-leg M plays a host; on the H-leg M plays a device.
- **The values M chooses:** `PK_M1` and `N_M1` on the D-leg (committed in `C_M1` before `N_D` arrives), and
  `PK_M2` and `N_M2` on the H-leg (`N_M2` must be sent before H reveals `N_H`).
- **The values M can't control:** `N_D`, revealed only after `C_M1` (L194–195), and `N_H`, hidden behind `C_H`
  until after `N_M2` (L193, L196).
- **H-leg first:** `SAS_H` is fixed once `N_H` is revealed. M must then commit `C_M1` before it sees `N_D`, so
  `SAS_D` is uniform from M's point of view. M wins with probability 10⁻⁶.
- **D-leg first:** `SAS_D` is fixed once `N_D` arrives and M reveals `N_M1`. On the H-leg, M has to send `N_M2`
  while `N_H` is still hidden behind `C_H`, so `SAS_H` is uniform. Again 10⁻⁶.
- **Interleaved:** M's last free choice on each leg comes before that leg's last random value is revealed. No
  interleaving gives M a choice after both random values are known.

This holds only if each side accepts **exactly one** of each message per attempt. That is N1.

**Commitment with HMAC-SHA256 keyed by `N_H` instead of `f4`: nothing is lost.**
- BLE's `f4(U, V, X, Z) = AES-CMAC_X(U ‖ V ‖ Z)` is *also* keyed by the nonce (`X = Nb`). The structure is the
  same.
- **Hiding:** the 128-bit secret key and HMAC as a PRF give it.
- **Binding:** an M that wants to open `C` to a different nonce needs `N' ≠ N_H` with
  `HMAC(N', m) = HMAC(N_H, m)` for a fixed `m`, which is a 2¹²⁸ search. HMAC-SHA256 with an attacker-chosen key is
  plausibly *more* binding than AES-CMAC, which is not key-committing.
- **HMAC key-padding collisions** (`N` and `N ‖ 0x00`) are excluded, because nonces are exactly 16 bytes (L222).
- The commit input (fixed label ‖ 32 ‖ 32 bytes) is unambiguous.
- BLE's `Z` (passkey bits) has no role in numeric comparison.

**Transcript T: complete for security, but three encodings are unpinned.**
- **What it covers:** both public keys, both nonces, `deviceId` and `hostId`, length-prefixed. This matches what
  BLE covers in `g2` plus the `Ea`/`Eb` checks (the addresses there correspond to `deviceId`/`hostId` here).
- **No downgrade analogue is needed:** BLE puts IOcap into `Ea`/`Eb` to stop a downgrade to Just Works. Here there
  is no Just Works mode, because devices without an input can't pair, so nothing is missing on that front.
- **Unpinned encodings** (interoperability, not security; listed in §5):
  - "the protocol version": u8, u16, or ASCII `"1"`?
  - `hostId`: 16 ASCII hex characters or 8 raw bytes?
  - `deviceId`: the one from `pair_request` or the one from `hello`?
- **Not covered: the display names.** `pair_request.name` (shown on the Mac and stored) and `welcome.host`
  (stored on the device, L214) are not in T. A *pure relay* M, which passes the keys through unchanged, completes
  a genuine pairing but can rewrite both names. The impact is cosmetic or confusing (N6).

**Key confirmation: sound.**
- The labels are distinct and neither is a prefix of the other (`agentpet-dev-confirm-v1` and
  `agentpet-host-confirm-v1`), so a MAC can't be reflected.
- Both MACs cover all of T. The device MAC is sent only after confirmation on the device, and the host MAC only
  after Allow **and** a valid device MAC.
- This is BLE's `Ea`/`Eb` in effect.
- **One asymmetry:** the host stores K right after sending `pair_ok` and never learns whether the device verified
  it. A dropped or suppressed `pair_ok` leaves a host entry the device doesn't know about. The impact is a stale
  entry and a pointless listener restart, so Low (N6).

**Aborts and erasure: mostly complete.**
- **On abort:** L216–217 erase the private keys, `S` and the nonces.
- **Missing on success:** erasing the ephemeral private keys, `S`, the nonces and the SAS after a *successful*
  pairing.
- **Missing on abort:** an explicit erase of any K or PSK already derived (K is derived in step 5, before the
  user decides).
- **Missing: how the device signals Deny to the host.** The only defined abort is the host's `error not_paired`;
  there is no device→host abort message, so the host waits for the 60 s timeout.
- **Missing: constant-time comparison** for the commitment check, the SAS (not secret, so fine), and every MAC
  check (N9).
- **Missing: the timeout's start event.** Does the 60 s run from `pair_request`, or per step?

**The pairing runs on the plaintext open port. For key secrecy, no problem:**
- a passive observer gets `PK_D`, `PK_H`, `C`, `N_D`, `N_H` and both confirmation MACs;
- without `S` (X25519 CDH) none of these yield K;
- the ephemeral keys give forward secrecy for K.

**What the plaintext does cost:**
- **Privacy:** `deviceId` (the spec's example is a MAC address), the name and `hostId` are visible. They already
  were before the rework.
- **DoS:** any T2 peer can abort every pairing through the abort-both rule and the 3-attempt budget (L176–179).
  That is inherent to numeric comparison and acceptable, but the spec should say so and show the interfering IP
  (N11).
- **Binding to a connection:** the attempt must be tied to the TCP connection that sent `pair_request`. Otherwise
  a T2 peer with no MITM position can send `pair_nonce` or `pair_confirm` on a different connection into the
  single pending attempt. That is only DoS, because the codes then differ, but it should be forbidden (folded into
  N1).

### 3.2 The TLS-PSK session

**`PSK = HKDF(K, salt="", info="agentpet-tls-psk-v1")` with identity = `deviceId`: sound.**
- K has full entropy, and the HKDF output is domain-separated from the other uses of K.
- **Hygiene note (N9):** K is also used directly as the HMAC key for `auth` and both pairing confirmations. That
  causes no practical collision (different labels, and HKDF-Extract uses K as the *message* of
  `HMAC(0³², K)`). Deriving `K_auth` alongside `K_psk` costs nothing and makes the separation explicit.
- **Identity = `deviceId`:**
  - it is sent in cleartext in the TLS 1.2 ClientKeyExchange, so a passive observer links the device to the host
    across networks (N7);
  - it is an identity the device chose itself;
  - an opaque identity derived from K fixes both points.

**Is the in-TLS `auth` enough to identify the device? Yes. Can a device paired as A act as B? No.**
- **A cannot pass as B:** A completes TLS with identity A and `PSK_A`, which is valid; the host only learns
  "some paired key". A then sends `hello{deviceId:B}` and must answer `HMAC(K_B, "agentpet-auth-v1" ‖ B ‖
  challenge)`, which it can't compute without `K_B`.
- **A cannot relay B's MAC:** B computes `auth` MACs only inside a TLS session with a peer that holds `PSK_B`,
  which is the real host alone (B checks the TLS handshake, then `welcome.hostId`, L242). A can't sit in the
  middle of B's TLS, so it never sees a MAC over a challenge it chose.
- **What `auth` doesn't do:** it isn't bound to the TLS session (no exporter), and the host doesn't check that
  the TLS identity equals `hello.deviceId`. Neither is exploitable given the points above. An exporter binding
  (the spike lists `sec_protocol_metadata_create_secret`) would be defence in depth, not a requirement.
- **What `auth` depends on:**
  - (a) the host using the K stored for `hello.deviceId`, never "any key that verifies";
  - (b) the host sending nothing before `auth` succeeds;
  - (c) `auth` being refused on the open port.

  (b) and (c) are not written down (N2).

**TLS 1.2 `TLS_ECDHE_PSK_WITH_CHACHA20_POLY1305_SHA256` (RFC 7905): adequate.** It is AEAD with ephemeral ECDHE,
so recorded sessions stay safe if K leaks later. Points to tighten:
- **The device config in the spike** (`esp_transport_ssl_set_ciphersuites_list({0xCCAC, 0xA8})`) also offers
  `0x00A8` PSK-AES128-GCM, which has **no forward secrecy**.
  - The spec says "no other suite is allowed in v1" (L230), so the reference firmware must offer `0xCCAC` only.
  - The host must configure only `0xCCAC`, never `0x00A8`/`0x00A9`/`0x00AE`, which the spike shows also work.
  - The conformance kit should test that both sides refuse `0x00A8`.
- **Downgrade:** a MITM can't force a suite downgrade within TLS 1.2. The Finished MACs are keyed by the
  PSK-derived master secret. The risk is only one side offering a weaker suite on its own.
- **Version:** pinned by min = max = 1.2 (spike). The spec should say "TLS 1.2 exactly; refuse TLS ≤ 1.1" in
  normative terms, not just "TLS 1.2".
- **Extensions:** renegotiation off and compression off are stated. `encrypt_then_mac` is irrelevant with an AEAD.
  `extended_master_secret` is optional with PSK.

**Downgrade risks:**
- **A paired device ending up on the open port:**
  - **Covered:** L250–251, "never falls back to the open port for its paired view", and L259–260, trust messages
    only over TLS.
  - **Ambiguous:** whether a paired device may still connect to the open port at all, for example to show viewer
    data while TLS fails. It should not. A paired device that showed open-port data would display attacker-chosen
    content during a T3 attack with no visual distinction.
  - **Host side:** a `hello` on the open port that names a paired `deviceId` must be treated as an unrelated
    unpaired peer, and must never affect that device's TLS session (N3).
- **Suite or version downgrade:** not possible against a MITM (see above), provided both sides are configured
  strictly.
- **A spoofed `tlsPort` through Bonjour:**
  - **Harm: DoS only.** The device runs TLS against whatever it is pointed at and fails without `PSK`. If the
    port points at the open port, it fails on the TLS hello.
  - **Same DoS from a spoofed address:** the A-F13/B-F12 Bonjour DoS also applies here.
  - **Recommendation:** the device tries the last known good address:port, then the default 47630, then every
    advertised instance carrying its `hostId`, before it backs off (N10).

**Listener restarts on pairing changes:**
- **DoS:** a restart can't be triggered from the network.
  - Adding a pairing needs Allow on the Mac.
  - Removing one needs the Mac, or `unpair` from a paired device, which then has no key left.
  - A T6 device can trigger at most one restart.
  - Each restart may disconnect every paired device, depending on whether accepted connections survive the
    listener cancel (untested). A backoff of 1 s → 30 s means up to ~30 s of "not connected" per change. That is
    acceptable, but the spec says "Other devices reconnect with backoff" (L248), which presumes the answer.
- **Races (N12):**
  - (a) Two changes in quick succession (pair, then unpair) must not bind a listener with a stale key set. The key
    set has to be **snapshotted at bind time**, after `cancelled`, and restarts coalesced.
  - (b) A removed key that lingers in a listener still lets that device complete TLS. The in-TLS `auth` check
    against the *current* store then catches it, but only if (b) of the `auth` dependencies holds (nothing is sent
    before `auth`).
  - (c) Cancelling a listener does not close the connections it already accepted (true of NWListener in general;
    untested here), so "its sessions are closed" (L247) has to be an explicit step.

### 3.3 Two-port design

**Can anything that changes trust or state reach the host or device over the open port?**
- **Commands and `unpair`:** no. L280–282: "accepted **only** on a paired TLS session … On the open port they get
  `error not_paired`."
- **Host→device trust messages:** no (L259–260).
- **Pairing:** by design it creates trust over the open port. It is protected by commit/SAS/confirm, but has no
  state machine yet (N1).
- **`auth` on the open port: not forbidden.** A host that accepts it would grant `controller` over `ws://`.
  - §6.1 stops commands, because commands are accepted only on a TLS session.
  - But the controller **data** set (project names, `agents[].project`) could then go out in plaintext.
  - §4 still advertises `hello.auth` and an optional `welcome.challenge` without naming a port (N2).
- **Open-port messages that change state:** `request_asset` (bounded conversions, unbounded cache variety, N8)
  and `pair_request` (aborts a running pairing, by design).

**Is the reduced viewer data set enforced clearly enough? No.**
- The two lists in L90–95 don't partition the fields.
- The §6 role table (L169–170) says viewers receive "state, care, pets, settings, assets" and may browse "any
  pet's stats and assets".

See N5.

---

## 4. New findings (most severe first)

### N1. The pairing has no state machine: a repeated `pair_commit` or `pair_nonce` brings back SAS grinding

- **Severity:** High (T3) if implemented loosely, which is the default shape of a JSON message handler. Medium
  while the spec is correct "by intent". Also T2 for DoS through messages from another connection.
- **Spec:** L194–196: "The device sends this only after it has received `C`." / "Host reveals … The device
  recomputes `C`". Nothing says each message is accepted exactly once, in order, on one connection.
- **Attack, device leg (T3):**
  1. M sends `pair_commit{PK_M1, C_M1}`. The device answers `pair_nonce{N_D}`.
  2. M, now knowing `N_D`, sends a **second** `pair_commit{PK_M1', C_M1'}`. M has searched for a `PK_M1'` whose
     SAS on this leg matches the already fixed `SAS_H` (~10⁶ X25519 operations, seconds).
  3. A device that stores "the latest commit" (`on pair_commit: state.commit = msg`) then accepts
     `pair_reveal{N_M1'}`, finds the recomputed C equal to the new commit, and shows a matching code.
- **Attack, host leg (T3), the mirror image:** after `pair_reveal{N_H}`, M sends a second `pair_nonce{N_M2'}`. It
  picks `N_M2'` so that `SAS_H` matches `SAS_D`. A host that recomputes and re-displays the code on each
  `pair_nonce` shows a matching code.
- **Attack from another connection (T2, DoS):** a peer on a *different* TCP connection sends `pair_nonce` into the
  single pending attempt. The codes then differ, and the attempt is wasted.
- **Recommended wording** (new paragraph after L217):
  > **Pairing state machine.** A pairing attempt is bound to the one connection that sent `pair_request`.
  > Messages from any other connection never affect it. Each side accepts the messages of an attempt exactly once
  > and only in this order: `pair_request` → `pair_commit` → `pair_nonce` → `pair_reveal` → `pair_confirm` →
  > `pair_ok`. Any repeated, missing or out-of-order pairing message, a message from another connection, or
  > `hello`/`auth`/a command during the attempt aborts the attempt as in step 7 and counts against the attempts
  > in the window. Neither side ever recomputes or redisplays a code within an attempt. The device sends at most
  > one `pair_nonce` per attempt, and only after exactly one `pair_commit`. The host sends `pair_reveal` only
  > after exactly one `pair_nonce`.

### N2. Stale message tables; `auth` not refused on the open port; data before `auth` on the paired port

- **Severity:** Medium (T3 for plaintext controller data; T4/T6 for a removed device during a listener race).
  Implementers will follow §4 and §7 as written.
- **Spec:**
  - L103: `"auth":{…}?` in `hello`. L104: `"challenge":"…"?`. L105: after `welcome`, "pets, settings, care, state
    (full set …)".
  - L299: host→device includes `pair_challenge` and `auth_ok`. Neither exists in the reworked §6; it uses
    `pair_commit`, `pair_reveal` and `pair_ok`, and has no `auth_ok`.
  - L336: device→host lists `pair_request, auth` but not `pair_nonce` or `pair_confirm`. Host→device omits
    `pair_commit` and `pair_reveal`.
  - L113: "`role`: `viewer` unless the device proved a pairing". This conflicts with L89, where role is `none` in
    "Paired only" mode.
- **Attack 1 (T3):**
  1. A host implementation keeps the old shape: it accepts `auth` on any connection, because §4 doesn't name a
     port.
  2. A paired device whose TLS fails is wrongly coded to try the open port.
  3. The host grants `controller` there and streams project names over `ws://`.
  4. The device acts on whatever arrives (L250 says "applies no data … to its paired view", but the host side is
     where the leak happens).
- **Attack 2 (T4/T6):**
  1. The user removes device X. The listener restart is in flight, or old connections survive a cancel
     (untested).
  2. X still completes TLS with its old PSK.
  3. Following L105, the host sends `pets`/`care`/`state`, including `agents[].project`, right after `welcome`,
     before `auth` fails.
- **Recommended wording:**
  - **§4:** delete `"auth":{…}?` from `hello`. Write `welcome` as two variants: open port without `challenge`,
    paired port with `challenge` (required, 32 bytes).
  - **§4, after the session block:**
    > On the paired port the host sends nothing after `welcome` until a valid `auth` arrives (exactly one, within
    > 5 s of `welcome`). It then sends `auth_ok {}` and the full set. On the open port the host never sends
    > `challenge`, and answers `auth` with `error not_paired` and closes. `hello` is sent exactly once per
    > connection; `deviceId`, `caps` and the role are fixed for the session.
  - **§7:** replace `pair_challenge` with `pair_commit, pair_reveal`. Keep `auth_ok` only if it is defined as
    above. Add `pair_nonce, pair_confirm` to device→host. Mark `auth` "paired port only" and the `pair_*`
    messages "open port only".
  - **§4 L113:** "`role`: `none` or `viewer` on the open port (§3 'Who can view'); `controller` on the paired port
    after `auth`."

### N3. The connection limits don't say how two ports share pools; the paired pool can be filled before authentication

- **Severity:** Medium (T2, DoS against paired devices).
- **Spec:**
  - L61: "these also count connections that haven't finished the upgrade or sent `hello` yet". L63–65: 4
    unpaired, 8 paired, 2 per IP. L67: "When a paired device authenticates and the pool is full, the host closes
    the oldest unpaired viewer."
  - L69: "a device must finish the upgrade and send `hello` within 5 s".
- **Problem:** a TCP connection to the paired port is not yet paired; it becomes paired only after TLS and then
  `auth`. The spec doesn't say which pool it counts against while it is in the handshake.
  - If it counts against the 8 paired slots, a T2 peer with four IPv4 aliases (2 each) holds all 8 by opening a
    TCP connection and stalling for just under 5 s, again and again. Paired devices are locked out.
  - If it counts against the 4 unpaired slots, the same peer starves viewers and pairing.
  - Separately, role-`none` connections on the open port ("Paired only" mode, not pairing) have no idle timeout
    and hold the 4 unpaired slots indefinitely. That was B-F7's fix, and it was dropped.
  - The eviction sentence (L67) assumed one shared pool and no longer makes sense with two ports.
- **Recommended wording** (replace L62–67):
  > - **Open port:** at most 4 connections in total (handshake, `none`, viewers, pairing). A role-`none`
  >   connection that isn't pairing is closed 10 s after `welcome`.
  > - **Paired port:** at most 4 connections that have not yet passed `auth` (TLS handshake, upgrade, `hello`,
  >   `auth` within 5 s in total), and, separately, at most 8 that have passed `auth`. A connection moves to the
  >   second pool only after a valid `auth`.
  > - At most 2 unauthenticated connections per IPv4 address or IPv6 /64, per port. Authenticated sessions are
  >   not counted towards the per-address limit.
  > - A host never closes or replaces an authenticated session because of another connection's `hello` or TLS
  >   handshake. Two sessions for the same `deviceId`: the newer one replaces the older only after its own `auth`
  >   succeeds.

### N4. Approvals are effectively unblocked by TLS, with no per-device opt-in, no storage requirement, and a contradiction about paths

- **Severity:** High once approvals ship (T4: K read from unencrypted ESP32 flash ⇒ approving tool calls ⇒ code
  execution on the Mac). Medium as a spec defect today.
- **Spec:**
  - L492–493: "**Blocked** until every paired session is authenticated and integrity-protected in both
    directions." With §6.1 that is now true (L283–284).
  - L286: "may build on this once their own authorisation policy has been reviewed".
  - L494–495: "no file paths, not even with sharing on". Two lines later, L496–497: "`summary` … has no file
    contents or paths **unless projects are shared**".
  - §2 L31–32: "No … tool arguments … ever goes on the wire". A summary of a tool call is derived from its
    arguments.
  - L271–275: devices without encrypted storage are allowed and only need to document it.
- **Attack (T4):**
  1. Someone with a minute of USB access reads K from a knob with no flash encryption, or with flash encryption
     in development mode.
  2. They later connect as that device over TLS-PSK and enable `approvals`.
  3. They approve the agent's pending `Bash` requests. The device was legitimately paired, and nothing in the spec
     distinguishes "may change the pet" from "may approve code execution".
- **Recommended wording** (replace L492–495):
  > 1. **Tool-call approvals** (`features: "approvals"`). Not part of v1. Before they ship, all of these hold:
  >    - Approval rights are a separate per-device permission, off by default, granted on the Mac after pairing,
  >      and offered only to devices whose documentation declares encrypted key storage (§6 "Storing keys").
  >    - The approval summary is built from an allowlist (tool name from a fixed set plus a fixed-template
  >      phrase), never derived from tool arguments, and never contains paths or file contents, whatever the
  >      project-sharing setting.
  >    - `approval_decision` echoes `SHA-256` of the exact `approval` message it answers. The host rejects a
  >      mismatch or a `requestId` that is no longer pending.
  >    - Removing approval rights or the pairing takes effect before any pending decision is carried out.

  Delete "unless projects are shared" at L496–497.

### N5. The viewer data set is ambiguous, and the §6 role table contradicts it

- **Severity:** Medium (T2 privacy, in "Anyone on this network" mode).
- **Spec:**
  - L91–95: "mood, chat line and active count; pet names and thumbnails; level and stage; no `agents[].project`,
    no `care.days`, `tokensToday` or `achievements`, and no sprite packs unless the user allows them."
  - L169: viewer "Receives state, care, pets, settings, assets — yes". L170: "Browses any pet's stats and assets
    … yes".
- **Problem:**
  - The include list implies that `agents[]` is not sent at all. The exclude list implies that `agents[]` *is*
    sent, minus `project`.
  - `agents[].kind` and `state` (which AI tools, and when) is the activity metadata B-F9 asked to keep from
    viewers.
  - `care.xp`, `xpNext`, `hunger` and `streak`, and the whole `settings` message, appear in neither list.
  - The role table says "assets: yes" while §3 says packs only if allowed.
  - An implementer who reads only §6 sends everything.
- **Recommended wording** (replace L90–95 and footnote the table):
  > **Anyone:** unpaired devices are viewers. The host builds every message for a viewer from this allowlist and
  > nothing else (one serializer, tested by the conformance kit):
  > - `state`: `petId`, `mood`, `chatLine`, `activeCount`. No `agents[]`.
  > - `pets`: `selectedId`, `total`, `items[{id, name, level, stage, thumbHash}]` (`assetHash` only if packs are
  >   allowed).
  > - `care` (also via `get_care`): `petId`, `level`, `stage`, `hunger`. Nothing else.
  > - `settings`: sent as is (it holds no user data).
  > - `reaction`: as is.
  > - Assets: thumbnails, plus packs only if the user turned on "Send pet art to viewers".

  Add a footnote to L169–170: "viewers receive the reduced set in §3".

### N6. Which `hostId` and which names get stored; the last message is asymmetric

- **Severity:** Low (T3 pure relay; T2 suppression).
- **Spec:**
  - L212: `pair_ok` carries `"hostId":"…"`. L214: "the device stores `hostId` + host name + K; the host stores
    `deviceId` + name + K".
  - The names are not in T (L199–200).
- **Problem:**
  - (a) If `pair_ok.hostId` differs from the `hostId` in T, the spec doesn't say which one wins.
  - (b) A pure-relay MITM, which passes the keys and nonces unchanged so that the pairing is genuine, can rewrite
    `pair_request.name` and `welcome.host`. The Mac then lists the knob as, say, "Living Room TV", and the knob
    stores a fake host name.
  - (c) The host stores before it knows that the device verified `pair_ok`. Dropping `pair_ok` leaves a host
    entry, and a listener restart, for a device that believes pairing failed.
- **Recommended wording:**
  - **Step 5:** add "`hostName` (the `welcome.host` the device displays) and `deviceName` (the cleaned name the Mac
    displays)" to T, after `deviceId`.
  - **Step 7:** "The device stores the `hostId` from T and aborts if `pair_ok.hostId` differs. The host keeps the
    new pairing as *pending* until the device's first successful `auth` on the paired port. A pending pairing
    with no `auth` within 2 minutes is removed, and the Mac shows 'Pairing did not complete'."

### N7. The PSK identity `deviceId` goes in cleartext and is device-chosen

- **Severity:** Low (T2 passive privacy).
- **Spec:**
  - L228: "PSK identity = `deviceId`".
  - L109: `deviceId` is "e.g. the MAC address in hex".
- **Problem:**
  - TLS 1.2 sends `psk_identity` in the clear, so every reconnect announces a stable hardware identifier to the
    network, plus the fact that this device is paired to this host.
  - The identity only selects the key; the server can't read it anyway (spike).
- **Recommended wording** (L228):
  > PSK identity = lowercase hex of `HKDF-SHA256(IKM=K, salt="", info="agentpet-tls-id-v1", L=8)`. It is opaque,
  > differs per pairing, and the device identifies itself inside TLS (step 3).

  Also, in §4, suggest that `deviceId` should be random per factory reset rather than a MAC address.

### N8. Conversion cache variety and fairness; viewer assets in the paired cache

- **Severity:** Low (T2 DoS of asset delivery; T3 viewer cache poisoning that persists into the paired state).
- **Spec:**
  - L161–163: "converts at most one asset at a time across all devices, caches the result by (pet, canvas size,
    format)".
  - L438–439: "FNV hashes … say nothing about where the data came from".
- **Problem:**
  - Thumbnails are allowed to viewers. A T2 peer reconnects with `thumb` = 16, 17, …, 256 and requests every pet
    each time: 241 sizes × N pets of conversions.
  - The single global converter means paired devices wait behind the attacker. The cache size is unbounded.
  - On the device side, art received as a viewer over `ws://` can be forged by a T3 attacker under the real FNV
    hash. Once the device pairs, it is served from cache, because the hash still matches.
- **Recommended wording:**
  - **§5:** "The conversion cache is bounded (LRU, e.g. 64 MiB). Requests from paired sessions run before requests
    from viewers, and the host may answer `asset_unavailable` to a viewer whose canvas size isn't already cached."
  - **§8:** "A device that becomes paired discards assets it cached as a viewer."

### N9. Crypto hygiene: constant-time compares, erasure on success, subkeys

- **Severity:** Low.
- **Spec:**
  - L196: "a mismatch aborts". L198: "All-zero `S`". L239: "A mismatch closes the session".
  - L216–217: erasure only on the abort path.
  - L210, L212, L238: K used directly as the HMAC key.
- **Recommended wording** (end of §6 "Encoding" paragraph):
  > All commitment, MAC and all-zero checks are constant-time. After pairing succeeds or aborts, both sides erase
  > the ephemeral private keys, `S`, both nonces and the SAS. On abort they also erase any K already derived. K
  > is used only as an HKDF input: `K_auth = HKDF(K, info="agentpet-auth-key-v1")` keys the `auth` MAC, and the
  > pairing confirmations use `K_conf = HKDF(K, info="agentpet-pair-confirm-key-v1")`.

  The last sentence is optional hygiene. It also saves a later version bump.

### N10. A paired device's reconnect target can be steered by Bonjour (`tlsPort`, address)

- **Severity:** Low (T2 DoS; no integrity impact, because TLS fails closed).
- **Spec:**
  - L42: TXT `tlsPort=<port>`.
  - L48–49: "uses discovery just to find that host's current address".
- **Recommended wording** (after L50):
  > A paired device tries, in order: the last address and port where TLS and `auth` succeeded; then every
  > resolved address of every instance advertising its stored `hostId`, using that instance's `tlsPort` (default
  > 47630). It backs off only after all of them fail. A paired device never connects to the open port, except to
  > pair again after the user chose to on the device.

### N11. Any LAN peer can stop pairing (inherent; say so)

- **Severity:** Low (T2 DoS).
- **Spec:** L176–179: 3 attempts per window, and a second `pair_request` aborts both.
- **Recommended wording** (add to "Pairing mode"):
  > A device on the network can always prevent pairing by sending `pair_request` during the window. This is
  > inherent to numeric comparison and doesn't let it pair. The Mac shows the interfering request's IP address.

### N12. Listener restart: snapshot the key set, coalesce restarts, close removed sessions explicitly

- **Severity:** Low (a correctness issue that a T4/T6 removed device could ride; the `auth` check is the
  backstop).
- **Spec:** L245–248: "restarts the paired listener with the new key set … **Removed pairing:** its sessions are
  closed. **Other devices** reconnect with backoff."
- **Recommended wording:**
  > Restarts are serialized and coalesced. The key set is read from the Keychain when the new listener binds,
  > after the old one reported `cancelled`, never when the restart was requested. Cancelling a listener does not
  > close connections it already accepted, so the host closes every session of a removed pairing itself, before
  > the restart. Whether other sessions survive the restart is implementation-defined; devices must handle both
  > cases.

  Leave "Other devices reconnect" conditional until the untested point in SUMMARY's next steps is settled.

---

## 5. Remaining ambiguities

1. **Encodings in T and in the MACs:** the format of "the protocol version" in T; `hostId` as 16 ASCII hex
   characters or 8 raw bytes; `challenge` in the `auth` MAC as raw 32 bytes or its Base64 text; `deviceId` as
   ASCII bytes. Pin each one and add test vectors to `golden/`: one complete pairing transcript with T, C, SAS, K,
   both confirmation MACs, the PSK and one `auth` MAC.
2. **Which `deviceId` goes into T:** the one from `pair_request` or the one from `hello`. The host should reject a
   mismatch.
3. **Timeouts:** when the 60 s pairing timeout starts, and whether it runs per step or per attempt; whether the
   2-minute window covers an attempt already in progress (A ambiguity 16).
4. **Deny on the device:** no device→host message is defined, so the host waits for the timeout. Suggest
   `pair_abort {}` (it carries no secret).
5. **Device-initiated `unpair`:** whether the host acknowledges (`unpaired`) before closing; when the device
   deletes K (on sending, or on acknowledgement); and what happens while the host is offline (B-F14).
6. **Removed on the Mac while the device is offline:** the device's next TLS handshake fails with an unknown
   identity, which looks the same as an attack. Specify the UX: after N failures show "Can't reach host — re-pair?",
   delete K only on user confirmation (B-F3), and never start pairing automatically.
7. **Byte order of the integers** in APK1, APT1 and the chunk header (`u32 total`, `u32 offset`, `u16 w/h`,
   `u16 nframes`). Only RLE is specified (L391).
8. **Host→device JSON size limit** and device-side clamps (`durationMs`, `animationSpeed` ≥ 1, clip `fps` ≥ 1 or
   "ignored"), from A-F10 and B-F10.
9. **Device cache bound and eviction rule** (A-F10).
10. **`set_setting` typing:** "bool is JSON `true`/`false` only; int is an integer literal without fraction or
    exponent" (A-F11, B ambiguity 13).
11. **Message rate on the paired port:** whether the 20/s and 4 KiB limits (L68) apply per port; whether going
    over means `rate_limited` or closing (A ambiguity 13).
12. **Turning on "Paired only" while viewers are connected:** are they closed at once (A ambiguity 14)?
13. **HTTP requests that aren't upgrades** on the open port: 400 and close; header limit 8 KiB (A-F13).
14. **§3 L96–97,** "sent unencrypted on the LAN unless the session is encrypted": now that project names go only
    to paired, TLS sessions, this sentence describes a case that can no longer happen. Rephrase it as "Project
    names go only to paired devices, over TLS."
15. **Unverified assumptions behind the text:**
    - (a) ESP-IDF mbedTLS completes `0xCCAC` with Network.framework on real hardware;
    - (b) accepted connections survive a listener restart, or don't;
    - (c) Network.framework's PSK listener refuses a client offering only `0x00A8` when configured with `0xCCAC`
      alone.

    Each one changes wording in §6. Close them before the spec is called normative.
