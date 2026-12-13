#include "app.hpp"
#include <cstring>
#include "esp_log.h"
#include "tcp.hpp"
#include "wifi.h"
#include "ws2812b.h"
#include "config.h"

extern "C" {
    #include "lua.h"
    #include "lauxlib.h"
    #include "lualib.h"
}

static const char *TAG = "APP";

// File-scoped TcpServer instance (stays alive for the FreeRTOS task)
static TcpServer tcp_server(TcpServer::Config{.port = 5000});

static ws2812_t *led_strip;

void processCommand(int client_sock, const uint8_t *data, size_t len)
{
    if (!data || len != 9) return;

    ESP_LOG_BUFFER_HEX_LEVEL(TAG, data, len, ESP_LOG_INFO);

    if (data[0] != 0xAA || data[1] != 0x55 ||
        data[7] != 0x55 || data[8] != 0xAA) {
        ESP_LOGW(TAG, "Invalid packet");
        return;
    }

    uint8_t command = data[2];
    uint8_t id = data[3];

    switch (command) {
        case 0x01: {
            uint8_t r = data[4];
            uint8_t g = data[5];
            uint8_t b = data[6];

            ESP_LOGI(TAG, "LED %u: R=%u G=%u B=%u", id, r, g, b);

            esp_err_t err = ws2812_set_pixel(led_strip, id, r, g, b);

            if (err == ESP_OK) {
                err = ws2812_show(led_strip);
            }

            uint8_t response[] = {
                0xAA, 0x55, 0x01,
                (uint8_t)(err == ESP_OK ? 0x00 : 0x01),
                0x55, 0xAA
            };

            tcp_server.sendToClient(client_sock, response, sizeof(response));
            break;
        }

        default:
            ESP_LOGW(TAG, "Unknown command: 0x%02X", command);
            break;
    }
}

// static void test_rgb_task(void *arg)
// {
//     ESP_LOGI(TAG, "Starting rgb task");

//     while (1) {
//         // RED
//         ESP_LOGI(TAG, "Displaying RED");
//         ESP_ERROR_CHECK(ws2812_set_all(led_strip, 50, 0, 0));
//         ESP_ERROR_CHECK(ws2812_show(led_strip));
//         vTaskDelay(pdMS_TO_TICKS(1000));

//         // GREEN
//         ESP_LOGI(TAG, "Displaying GREEN");
//         ESP_ERROR_CHECK(ws2812_set_all(led_strip, 0, 50, 0));
//         ESP_ERROR_CHECK(ws2812_show(led_strip));
//         vTaskDelay(pdMS_TO_TICKS(1000));

//         // BLUE
//         ESP_LOGI(TAG, "Displaying BLUE");
//         ESP_ERROR_CHECK(ws2812_set_all(led_strip, 0, 0, 50));
//         ESP_ERROR_CHECK(ws2812_show(led_strip));
//         vTaskDelay(pdMS_TO_TICKS(1000));
//     }
// }

esp_err_t peripherals_init() {
    esp_err_t err = ws2812_init(&led_strip, (gpio_num_t)CONFIG_GPIO_LED, (gpio_num_t)CONFIG_LED_COUNT);
    // xTaskCreate(test_rgb_task, "test_rgb_task", 4 * 1024, NULL, 5, NULL);
    return err;
}

esp_err_t bytes_init(uint16_t port) {

    wifi_init();
    if(!wifi_wait_connected(5000)) return ESP_FAIL;
    // Re-initialize with the requested port if different from default
    static TcpServer::Config cfg;
    cfg.port = port;

    // Placement-new or pointer if you need dynamic port at runtime;
    // otherwise, if port is fixed at 5000, simply attach callback and start:
    tcp_server.setReceiveCallback(processCommand);
    return tcp_server.start();
}
