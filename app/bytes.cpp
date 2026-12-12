#include "bytes.hpp"
#include <cstring>
#include "esp_log.h"
#include "tcp.hpp"
#include "wifi.h"

static const char *TAG = "BYTES";

// File-scoped TcpServer instance (stays alive for the FreeRTOS task)
static TcpServer tcp_server(TcpServer::Config{.port = 5000});

void processCommand(int client_sock, const uint8_t *data, size_t len) {
    if (!data || len == 0) {
        return;
    }

    ESP_LOGI(TAG, "Processing %zu bytes from sock %d", len, client_sock);
    ESP_LOG_BUFFER_HEX_LEVEL(TAG, data, len, ESP_LOG_INFO);

    // Example command handling (replace with your protocol logic)
    if (data[0] == 0x01) {
        ESP_LOGI(TAG, "Command 0x01: PING");
        const uint8_t pong[] = {0x01, 0xAA};
        tcp_server.sendToClient(client_sock, pong, sizeof(pong));
    } else if (len >= 4 && std::memcmp(data, "INFO", 4) == 0) {
        const char *reply = "ESP32-C3 READY\n";
        tcp_server.sendToClient(client_sock, reply, std::strlen(reply));
    } else {
        ESP_LOGW(TAG, "Unknown command: 0x%02X", data[0]);
        const uint8_t nack[] = {0xFF};
        tcp_server.sendToClient(client_sock, nack, sizeof(nack));
    }
}

esp_err_t bytes_init(uint16_t port) {

    wifi_init();
    // Re-initialize with the requested port if different from default
    static TcpServer::Config cfg;
    cfg.port = port;

    // Placement-new or pointer if you need dynamic port at runtime;
    // otherwise, if port is fixed at 5000, simply attach callback and start:
    tcp_server.setReceiveCallback(processCommand);
    return tcp_server.start();
}
