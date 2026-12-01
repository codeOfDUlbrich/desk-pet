# Security reviews of the device protocol spec: summary and decisions

- **Date:** 2026-11-30
- **Spec:** `agentpet/docs/specs/2026-11-30-device-protocol.md`, the 424-line draft
- **Reviews:**
  - A: `security-review-A.md` (Claude Opus, direct)
  - B: `security-review-B.md` (Opus security-reviewer agent, checked against the spec by a second session)
  - C: Copilot session report (pasted in chat, no file)

The three reviews were written independently.

## What the reviews agreed on

| Finding | Severity (A / B / C) | Fix |
|---|---|---|
| SAS has no commitment, so a man-in-the-middle can grind a matching code | Critical / High / High | BLE LE Secure Connections numeric comparison: commit/reveal, both public keys and both nonces in the code |
| No check for low-order points (shared secret 0) | Critical / High / noted | Reject an all-zero X25519 result; abort |
| Only the host confirms; `pair_ok` and the key are unconfirmed | Medium / Medium / noted | Code confirmed on both devices, then key confirmation |
| Host→device data unsigned: a forged `unpaired`; approvals open to consent spoofing | High* / Medium + High* / Medium | Authenticated session (TLS-PSK, or signed records); approvals blocked until then |
| Canonical JSON for MACs differs between Swift and C | Medium ×3 | Goes away with TLS-PSK; otherwise an exact-bytes envelope with RFC 8785 |
| Asset bounds checks left to implementers | Medium / Medium / High (conditional) | Normative checks before every allocation and copy; local limits |
| Device-declared caps have no upper bound (RAM/CPU on the Mac) | High / Medium / Medium | Hard ranges per field; bounded conversion queue |
| Connection slots and the pairing window can be blocked | Medium ×3 | Reserved slots for paired devices; per-IPv6 /64; a second pair_request aborts both; a global budget |
| Pairing dialog can be spoofed (name, bidi characters) | in F8 / Medium / — | Clean the name; show deviceId and IP; warning text |
| Viewers get too much by default | Medium / Medium / notes | Ask when the bridge is first turned on; a reduced data set for viewers |
| Key storage, lifecycle, revoking live sessions | Low–Medium ×3 | Keychain attributes, NVS encryption profile, revoke every session on unpair |

\* rises to Critical once approvals ship.

**What all three found sound:**
- off by default, and the Origin block;
- the narrow settings allowlist;
- the chat line built from an allowlist;
- no viewer→controller escalation;
- the device treats host data as untrusted;
- the primitives themselves (X25519, HKDF, HMAC).

## Decisions (2026-11-30)

1. **Pairing:** the BLE-SC pattern, as specified in review B, F1/F2/F5:
   - commit/reveal with 16-byte nonces;
   - the code covers both keys and both nonces;
   - confirmed on both devices, then key confirmation;
   - invalid points rejected.
2. **Transport after pairing:** a spike first: TLS-PSK with Network.framework, and an ESP32 mbedTLS client.
   - If it works, paired sessions run over TLS-PSK and §6.1 (signed commands) is dropped.
   - If not, the v1 path from review B: signed commands, signed trust messages such as `unpaired`,
     direction-split keys, and TLS before approvals.
3. **Default visibility:** AgentPet asks when the bridge is first turned on: "Paired devices only (recommended)"
   or "Anyone on this network". Viewers get a reduced data set: no project names, no history.
4. **Approvals** (§11.1) stay blocked until the session is authenticated in both directions.

## Next steps

- [x] TLS-PSK spike: works over TLS 1.2 with 0xCCAC, see `tls-psk-spike.md`. Decision: paired sessions over TLS-PSK on a second port; §6.1 dropped
- [x] Rewrite §6 for BLE-SC pairing, plus the findings that don't depend on the transport: caps limits, slots,
      pairing dialog, default visibility, asset bounds rules, key storage, revocation
- [x] Rewrite §3 and §6.1 according to the spike result
- [ ] TLS-PSK handshake on the real ESP32 (only compiled so far)
- [ ] Test: do open TLS connections survive a restart of the paired listener?
- [ ] One follow-up review of the reworked §3 and §6 (a single reviewer)
