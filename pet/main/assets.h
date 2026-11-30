// Pet sprites from the host (docs/PLAN.md, P2): requests, chunked transfers into the LittleFS cache
// (/storage/a), and loading the selected pet's pack and the thumbnails into PSRAM for the UI.
//
// Threads: binary frames arrive on the WebSocket task and requests go out from the network task; both
// do their flash I/O there. A loader task on core 0 reads finished files into PSRAM and hands them to
// the UI with an atomic pointer swap. The UI task only calls assets_ui_*: no flash access, no waiting.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "asset_fmt.h"

void assets_init(void);  // after storage_mount and pet_model_init

// Network side.
void assets_on_binary(const uint8_t *frame, size_t len);  // one complete binary WebSocket frame
void assets_on_pets(void);                                 // a `pets` message was applied to the model
void assets_on_disconnect(void);                           // drops the running transfer and requests
// While connected, from the network task: sends request_asset for what is missing.
void assets_poll(bool (*send)(const char *json, void *ctx), void *ctx);

// UI task.
void assets_ui_sync(void);                     // once per frame: take over what the loader finished
const apk_t *assets_ui_pack(const char *hash);  // the loaded pack if it has this hash, else NULL
bool assets_ui_thumb(const char *hash, const uint8_t **rle, size_t *len);  // 64x64 RLE565 frame
float assets_ui_pack_progress(const char *hash);  // 0-1 while this pack is requested or arriving; < 0 otherwise
