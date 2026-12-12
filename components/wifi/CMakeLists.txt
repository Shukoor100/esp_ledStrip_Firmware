file(GLOB SOURCES CONFIGURE_DEPENDS "*.c" "*.cpp")

idf_component_register(
    SRCS ${SOURCES}
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_event esp_netif nvs_flash esp_http_server driver
    EMBED_TXTFILES "prov.html"
)