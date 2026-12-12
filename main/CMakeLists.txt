idf_component_register(
    SRCS "simpleWifi.cpp" "wifi.c" "tcp.cpp" "bytes.cpp"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_event esp_netif nvs_flash lwip
    PRIV_REQUIRES esp_http_server esp_http_client esp_https_ota esp-tls app_update driver
    EMBED_TXTFILES "prov.html"
)
