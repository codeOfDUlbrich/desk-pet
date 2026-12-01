# Draft: GitHub issue for ntd4996/agentpet

> Not posted yet. Post only after the follow-up security review, and after the spec is committed to a public fork.

---

**Title:** Proposal: device bridge — mirror the pet to desk displays (open protocol + reference device)

Hi @ntd4996 👋

I'd like to contribute a feature and check first whether it fits the roadmap, as the README suggests for ports.

**What:** an opt-in **device bridge** that mirrors the pet to external displays on the local network: a desk
gadget, an e-ink badge, a phone app. AgentPet stays the single source of truth. Devices are thin displays that
follow a small, versioned, documented protocol.

**Status:** I have it working end to end on my desk, in a fork. Nothing is upstream yet.
- AgentPet (Swift, macOS): a WebSocket server with Network.framework and Bonjour discovery. It converts the
  selected pet's sprites for the device and sends state, stats and the pet list.
- Reference device: an ESP32-S3 round rotary display (Waveshare ESP32-S3-Knob-Touch-LCD-1.8). It shows the live
  pet with its real sprite animations, stats and the pet list, and runs at about 74 FPS.

**Protocol spec:** <link to docs/specs/2026-11-30-device-protocol.md in the fork>. Summary:
- **Off by default.** Turning it on asks "Paired devices only (recommended) / Anyone on this network".
- **Two roles:**
  - *Viewers* get a reduced, display-only data set.
  - *Paired controllers* can change the selected pet, a few display settings, and pet the pet.
- **Pairing:** numeric comparison following the Bluetooth LE Secure Connections pattern, confirmed on both screens.
  Paired sessions run over **TLS 1.2 with a pre-shared key**, so they are encrypted and mutually authenticated.
- **Privacy:**
  - no hook message text, tool arguments, session ids or paths ever leave the Mac;
  - the device chat line is built only from AgentPet's own line pools;
  - project and remote-host names only with an explicit setting, and only to paired devices.
- **Pet art:** converted locally, sent only to the user's own devices, never bundled anywhere. The rules are in the
  spec (§8.1).
- **Reviews:** the security design went through three independent reviews plus a follow-up, and was reworked based
  on them.

**Relation to #93 / #18:** #93 brings agent events *into* AgentPet from remote machines. This sends the pet *out*
to displays. Different direction and different trust model, so separate endpoints, but they could share:
- a listener helper: bounded reads, timeouts, a visible failure state, restart only after the old listener has
  cancelled;
- one "Connections" section in Settings ("Remote servers" / "Desk devices") instead of two cards.

**Questions for you:**
1. Is a device bridge in scope for AgentPet (opt-in, no effect unless enabled)?
2. Should the protocol spec and a conformance kit (fake host, fake device, JSON schemas, golden blobs) live in this
   repo or in a separate one?
3. Pairing UI: a sheet in Settings or a notification?
4. Would you prefer three smaller PRs?
   1. protocol + read-only server
   2. sprites
   3. pairing, TLS and commands
5. Windows/Linux (Tauri): out of scope for now (macOS only), OK?

Happy to adjust anything before opening PRs. Thanks for AgentPet!
