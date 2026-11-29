idf_component_register(SRCS "main.c" "input.c" "scroll.c" "pet_model.c" "pager.c" "page_pet.c" "page_stats.c"
                            "page_settings.c" "storage.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES knob_hw pet_gfx esp_timer nvs_flash)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
