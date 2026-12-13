#include "app.hpp"
#include <cstdlib>
#include <cstring>
#include "esp_log.h"
#include "wifi.h"
#include "ws2812b.h"
#include "config.h"
#include "script_server.hpp"

#include "esp_littlefs.h"

extern "C" {
    #include "lua.h"
    #include "lauxlib.h"
    #include "lualib.h"
}

static const char *TAG = "APP";

static ws2812_t *led_strip;

// ---------- filesystem ----------

esp_err_t fs_init()
{
    esp_vfs_littlefs_conf_t conf = {};
    conf.base_path = "/lfs";
    conf.partition_label = "storage";   // must match the CSV name
    conf.format_if_mount_failed = true;
    conf.dont_mount = false;

    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LittleFS mount failed: %s", esp_err_to_name(err));
        return err;
    }
    size_t total = 0, used = 0;
    esp_littlefs_info("storage", &total, &used);
    ESP_LOGI(TAG, "LittleFS: %u / %u bytes used", (unsigned)used, (unsigned)total);
    return ESP_OK;
}

// ---------- HTTP LED API (replaces processCommand) ----------

static esp_err_t reply(httpd_req_t *req, const char *status, const char *json)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

// Reads an integer query parameter in [0, max]. Returns false if missing or invalid.
static bool query_uint(const char *query, const char *key, long max, long &out)
{
    char v[12];
    if (httpd_query_key_value(query, key, v, sizeof(v)) != ESP_OK) return false;
    char *end = nullptr;
    long x = strtol(v, &end, 10);
    if (end == v || *end != '\0' || x < 0 || x > max) return false;
    out = x;
    return true;
}

// Copies the URL query string into buf. Returns false if there is none.
static bool get_query(httpd_req_t *req, char *buf, size_t size)
{
    return httpd_req_get_url_query_str(req, buf, size) == ESP_OK;
}

// POST /led?id=3&r=255&g=0&b=0[&show=0]
static esp_err_t handle_led(httpd_req_t *req)
{
    char q[64];
    long id, r, g, b;
    if (!get_query(req, q, sizeof(q)) ||
        !query_uint(q, "id", CONFIG_LED_COUNT - 1, id) ||
        !query_uint(q, "r", 255, r) ||
        !query_uint(q, "g", 255, g) ||
        !query_uint(q, "b", 255, b)) {
        return reply(req, "400 Bad Request",
                     "{\"ok\":false,\"error\":\"need id (0..LED_COUNT-1), r, g, b (0..255)\"}");
    }

    long show = 1;
    query_uint(q, "show", 1, show);   // optional: show=0 to batch several updates

    ESP_LOGI(TAG, "LED %ld: R=%ld G=%ld B=%ld", id, r, g, b);

    esp_err_t err = ws2812_set_pixel(led_strip, id, r, g, b);
    if (err == ESP_OK && show) err = ws2812_show(led_strip);

    return err == ESP_OK
        ? reply(req, "200 OK", "{\"ok\":true}")
        : reply(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"led update failed\"}");
}

// POST /led/all?r=255&g=0&b=0
static esp_err_t handle_led_all(httpd_req_t *req)
{
    char q[64];
    long r, g, b;
    if (!get_query(req, q, sizeof(q)) ||
        !query_uint(q, "r", 255, r) ||
        !query_uint(q, "g", 255, g) ||
        !query_uint(q, "b", 255, b)) {
        return reply(req, "400 Bad Request",
                     "{\"ok\":false,\"error\":\"need r, g, b (0..255)\"}");
    }

    esp_err_t err = ws2812_set_all(led_strip, r, g, b);
    if (err == ESP_OK) err = ws2812_show(led_strip);

    return err == ESP_OK
        ? reply(req, "200 OK", "{\"ok\":true}")
        : reply(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"led update failed\"}");
}

static esp_err_t register_led_routes()
{
    httpd_handle_t server = script_server_handle();
    if (!server) return ESP_FAIL;

    httpd_uri_t led = {};
    led.uri = "/led";
    led.method = HTTP_POST;
    led.handler = handle_led;

    httpd_uri_t all = {};
    all.uri = "/led/all";
    all.method = HTTP_POST;
    all.handler = handle_led_all;

    esp_err_t err = httpd_register_uri_handler(server, &led);
    if (err == ESP_OK) err = httpd_register_uri_handler(server, &all);
    return err;
}

// ---------- init ----------

esp_err_t peripherals_init()
{
    esp_err_t err = ws2812_init(&led_strip, (gpio_num_t)CONFIG_GPIO_LED, (gpio_num_t)CONFIG_LED_COUNT);
    err |= fs_init();
    return err;
}

// Name kept so main.cpp doesn't change. It now starts the HTTP server.
esp_err_t bytes_init(uint16_t port)
{
    wifi_init();
    if (!wifi_wait_connected(5000)) return ESP_FAIL;

    esp_err_t err = script_server_start("/lfs", port);
    if (err == ESP_OK) err = register_led_routes();
    return err;
}