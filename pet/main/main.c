// desk-pet P0: the agentpet pet on the Waveshare ESP32-S3 knob, driven over WebSocket by the
// agentpet host (demo data until it connects). Runs on core 1; networking runs on core 0.
//   Knob: change page (Settings / All pets <- Pet -> Stats); touch acts within the page.
//   The mapping is reversible in input_map.h (NAV_MODE).
#include <stdio.h>
#include "assets.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "console.h"
#include "input.h"
#include "knob_hw.h"
#include "nvs_flash.h"
#include "net.h"
#include "pager.h"
#include "pet_gfx.h"
#include "pet_model.h"
#include "storage.h"

static gfx_t G;

void app_main(void)
{
    vTaskDelay(pdMS_TO_TICKS(3000));  // give the host console time to attach after flashing
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    storage_mount();
    knob_hw_init(80);
    gfx_init(&G);
    pet_model_init();
    assets_init();
    net_init();
    console_start();
    input_init();
    pager_init();
    printf("PET ready\n");

    input_t in;
    int frames = 0;
    int64_t last = esp_timer_get_time(), log_t = last;
    for (;;) {
        int64_t now = esp_timer_get_time();
        float dt = (now - last) / 1e6f;
        if (dt > 0.05f) dt = 0.05f;
        last = now;

        pet_model_sync();
        assets_ui_sync();
        input_poll(&in, dt);
        pager_update(dt, &in);
        pager_draw(&G);
        knob_push_frame(gfx_gen, &G);

        frames++;
        if (now - log_t > 10000000) {
            net_status_t net;
            net_get_status(&net);
            printf("FPS %.1f page=%s mood=%s net=%s\n", frames * 1e6f / (now - log_t), pager_current_name(),
                   pet_mood_name(pet_model_frame()->mood), net_state_name(net.state));
            frames = 0;
            log_t = now;
        }
    }
}
