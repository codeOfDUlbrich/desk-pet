idf_component_register(SRCS "main.c" "input.c" "scroll.c" "pet_model.c" "pager.c" "page_pet.c" "page_stats.c"
                            "page_settings.c" "storage.c" "net.c" "proto.c" "console.c"
                            "asset_fmt.c" "asset_req.c" "asset_store.c" "assets.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES knob_hw pet_gfx esp_timer nvs_flash esp_wifi esp_netif esp_event json lwip
                                     esp_driver_usb_serial_jtag)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
