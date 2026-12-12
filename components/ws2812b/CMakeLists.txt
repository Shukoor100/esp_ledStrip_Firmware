idf_component_register(
    SRCS "ws2812b.c"
    INCLUDE_DIRS "."
    REQUIRES driver
    PRIV_REQUIRES esp_rom
)