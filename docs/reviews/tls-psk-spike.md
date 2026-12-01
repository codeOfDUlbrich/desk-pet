# Spike: TLS-PSK with Network.framework and ESP32 (2026-12-01)

**Verdict: it works, over TLS 1.2 only.** A Network.framework `NWListener` with TLS-PSK and WebSocket on top
works with OpenSSL 3.6.2 (Python 3.13 `ssl`) and with a Swift `NWConnection` client: handshake, WS upgrade, hello
and echo all succeeded. A wrong key fails with bad MAC (`-9846`) and an unknown identity with `-9864`. TLS 1.3 with
an external PSK does not work in Network.framework.

## Host (Network.framework)
- **Keys:** `sec_protocol_options_add_pre_shared_key(so, key, identity)`, called once per device.
- **Version:** min and max both pinned to TLS 1.2.
- **Suites** (raw values, missing from the Swift enum):
  `sec_protocol_options_append_tls_ciphersuite(so, tls_ciphersuite_t(rawValue: 0xCCAC)!)`.
  - **Works:** `0xCCAC` ECDHE-PSK-CHACHA20-POLY1305 (forward secrecy, recommended), `0x00A8`/`0x00A9` PSK-AES-GCM,
    `0xC035`, `0x00AE`.
  - **Fails:** `0xCCAB`, `0xC037`.
- **TLS 1.3:** a 1.3-only listener fails every handshake (`-9858`). A 1.2–1.3 listener rejects 1.3 clients (`-9836`).
- **Several devices on one listener:** yes. The key is chosen by the client's identity: dev-A with dev-B's key gets
  bad MAC.
- **Which identity connected?** The server can't tell. `sec_protocol_metadata_access_pre_shared_keys` returns all
  configured keys, so the device must be identified in the app layer, inside TLS. One option is an HMAC over a
  nonce; another is the TLS exporter (`sec_protocol_metadata_create_secret` gives the same value on both sides, but on
  the ESP it needs access to the mbedTLS context).
- **The key set is fixed when the listener starts.** A key added after `start()` is rejected as unknown, so pairing
  or unpairing means recreating the TLS listener. Not tested: whether open connections survive that.
- **Plain ws on the same port:** no, because the stack is fixed per listener. That means two ports, or a sniffing
  proxy (not worth it).
- No PSK API is deprecated in the headers.

## Device (ESP-IDF 5.5.4, esp_websocket_client 1.8.0)
A throwaway copy of desk-pet with a PSK client builds with exit 0. It was not flashed and no handshake was tested
on the device.
- **sdkconfig:** `ESP_TLS_PSK_VERIFICATION`, `MBEDTLS_PSK_MODES`, `MBEDTLS_KEY_EXCHANGE_PSK`,
  `MBEDTLS_KEY_EXCHANGE_ECDHE_PSK`, `MBEDTLS_CHACHA20_C`, `MBEDTLS_POLY1305_C`, `MBEDTLS_CHACHAPOLY_C`. Leave
  `MBEDTLS_SSL_PROTO_TLS1_3` off.
- **Client:** `esp_websocket_client_config_t` has no PSK field, so use `ext_transport`:
  1. `esp_transport_ssl_init()`
  2. `esp_transport_ssl_set_psk_key_hint()` — `.hint` is the PSK identity, i.e. the deviceId.
  3. `esp_transport_ssl_set_ciphersuites_list({0xCCAC, 0xA8})`
  4. `esp_transport_ws_init(ssl)`
  5. `esp_transport_ws_set_config()` — the client ignores path and headers when `ext_transport` is set.

## Other pitfalls
- The Swift WS client needs a `.url` endpoint; plain host:port with WS on top was aborted.
- Scripted `openssl s_client` hung here, so the Python 3.13 `ssl` client was used instead.

## Material
In the session scratchpad (temporary), under `tlspsk/`:
- `swift/` — the SwiftPM `pskws` server and client
- `pyclient.py` — the Python PSK WebSocket client
- `desk-pet-copy/` and `esp-net-psk.diff` — the firmware copy and its `net.c` change
- `*.log` — build and server logs
