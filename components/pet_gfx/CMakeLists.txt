idf_component_register(SRCS "pet_gfx.c" "font8x16.c"
                       INCLUDE_DIRS "include"
                       REQUIRES knob_hw
                       PRIV_REQUIRES esp_hw_support heap)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
