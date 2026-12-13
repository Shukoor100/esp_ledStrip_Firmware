#include "app.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"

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

// ---------- tunables ----------

static constexpr const char *FS_BASE        = "/lfs";
static constexpr size_t      LUA_MEM_LIMIT  = 64 * 1024;  // max heap one script may use
static constexpr uint32_t    LUA_STACK_BYTES = 12 * 1024; // FreeRTOS task stack for the interpreter
static constexpr UBaseType_t LUA_PRIORITY   = 3;          // below the HTTP server (5) and Wi-Fi
static constexpr int         HOOK_COUNT     = 1000;       // VM instructions between stop checks
static constexpr unsigned    YIELD_EVERY    = 32;         // sleep 1 tick every N hook calls (feeds idle task/WDT)
static constexpr uint32_t    STOP_TIMEOUT_MS = 2000;      // how long /stop and /run wait for a script to exit
static constexpr uint32_t    RUN_GRACE_MS   = 300;        // /run waits this long to report load/syntax errors
static constexpr EventBits_t STOP_BIT       = (1 << 0);
static constexpr EventBits_t DONE_BIT       = (1 << 1);

static ws2812_t *led_strip;

// ============================================================================
// Filesystem
// ============================================================================

esp_err_t fs_init()
{
    esp_vfs_littlefs_conf_t conf = {};
    conf.base_path = FS_BASE;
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

// ============================================================================
// Shared LED access (HTTP handlers and the Lua task both go through these)
// ============================================================================

static SemaphoreHandle_t s_led_lock;

static esp_err_t led_set(uint32_t idx, uint8_t r, uint8_t g, uint8_t b)
{
    xSemaphoreTake(s_led_lock, portMAX_DELAY);
    esp_err_t err = ws2812_set_pixel(led_strip, idx, r, g, b);
    xSemaphoreGive(s_led_lock);
    return err;
}

static esp_err_t led_fill(uint8_t r, uint8_t g, uint8_t b)
{
    xSemaphoreTake(s_led_lock, portMAX_DELAY);
    esp_err_t err = ws2812_set_all(led_strip, r, g, b);
    xSemaphoreGive(s_led_lock);
    return err;
}

static esp_err_t led_show()
{
    xSemaphoreTake(s_led_lock, portMAX_DELAY);
    esp_err_t err = ws2812_show(led_strip);
    xSemaphoreGive(s_led_lock);
    return err;
}

// ============================================================================
// Lua executor: one script at a time
//
// RULE for every l_* function below: no C++ objects with destructors (std::string,
// lock guards, ...) may be alive when a luaL_* call that can raise an error is
// made. Lua is built as C and raises errors with longjmp, which would skip them.
// ============================================================================

static SemaphoreHandle_t s_ctl_lock;      // serializes run/stop requests
static SemaphoreHandle_t s_status_lock;   // protects s_status
static EventGroupHandle_t s_events;       // STOP_BIT, DONE_BIT
static volatile bool s_running = false;
static volatile bool s_last_failed = false;

static struct {
    char name[40];
    char result[160];
} s_status;

static void status_set(const char *name, const char *result, bool failed)
{
    xSemaphoreTake(s_status_lock, portMAX_DELAY);
    if (name)   snprintf(s_status.name, sizeof(s_status.name), "%s", name);
    if (result) snprintf(s_status.result, sizeof(s_status.result), "%s", result);
    s_last_failed = failed;
    xSemaphoreGive(s_status_lock);
}

// ---- memory-capped allocator: a runaway script can't eat the whole heap ----

struct LuaMem { size_t used; size_t limit; };

static void *exec_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
    LuaMem *m = (LuaMem *)ud;
    size_t old = ptr ? osize : 0;          // when ptr is NULL, osize is a type tag, not a size

    if (nsize == 0) {
        if (ptr) { m->used -= old; free(ptr); }
        return nullptr;
    }
    if (m->used - old + nsize > m->limit) return nullptr;

    void *p = realloc(ptr, nsize);
    if (p) m->used = m->used - old + nsize;
    return p;
}

// ---- stop check, called by the VM every HOOK_COUNT instructions ----

static void exec_hook(lua_State *L, lua_Debug *)
{
    static unsigned calls = 0;
    if (xEventGroupGetBits(s_events) & STOP_BIT) {
        luaL_error(L, "stopped");
    }
    if ((++calls % YIELD_EVERY) == 0) {
        vTaskDelay(1);   // let the idle task run so a tight loop can't trip the watchdog
    }
}

// ---- Lua API: global functions ----

// delay(ms): sleeps, but wakes immediately if a stop is requested
static int l_delay(lua_State *L)
{
    lua_Integer ms = luaL_checkinteger(L, 1);
    if (ms < 0) ms = 0;
    if (ms > 3600000) ms = 3600000;

    TickType_t ticks = pdMS_TO_TICKS((uint32_t)ms);
    if (ms > 0 && ticks == 0) ticks = 1;

    EventBits_t bits = xEventGroupWaitBits(s_events, STOP_BIT, pdFALSE, pdFALSE, ticks);
    if (bits & STOP_BIT) return luaL_error(L, "stopped");
    if (ticks == 0) taskYIELD();
    return 0;
}

// millis(): milliseconds since boot (wraps with 32-bit Lua integers, so subtract, don't compare)
static int l_millis(lua_State *L)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    lua_pushinteger(L, (lua_Integer)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000));
    return 1;
}

// ---- Lua API: led table (indexes are 0-based, same as the HTTP API) ----

static uint8_t clamp8(lua_Integer v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v); }

static int check_led_result(lua_State *L, esp_err_t err)
{
    if (err != ESP_OK) return luaL_error(L, "led error: %s", esp_err_to_name(err));
    return 0;
}

// led.count() -> number of LEDs
static int l_led_count(lua_State *L)
{
    lua_pushinteger(L, CONFIG_LED_COUNT);
    return 1;
}

// led.set(i, r, g, b): update one pixel (call led.show() to display it)
static int l_led_set(lua_State *L)
{
    lua_Integer i = luaL_checkinteger(L, 1);
    lua_Integer r = luaL_checkinteger(L, 2);
    lua_Integer g = luaL_checkinteger(L, 3);
    lua_Integer b = luaL_checkinteger(L, 4);
    luaL_argcheck(L, i >= 0 && i < CONFIG_LED_COUNT, 1, "LED index out of range");
    return check_led_result(L, led_set((uint32_t)i, clamp8(r), clamp8(g), clamp8(b)));
}

// led.fill(r, g, b): set every pixel (call led.show() to display it)
static int l_led_fill(lua_State *L)
{
    lua_Integer r = luaL_checkinteger(L, 1);
    lua_Integer g = luaL_checkinteger(L, 2);
    lua_Integer b = luaL_checkinteger(L, 3);
    return check_led_result(L, led_fill(clamp8(r), clamp8(g), clamp8(b)));
}

// led.clear(): same as led.fill(0, 0, 0)
static int l_led_clear(lua_State *L)
{
    return check_led_result(L, led_fill(0, 0, 0));
}

// led.show(): push the pixel buffer to the strip
static int l_led_show(lua_State *L)
{
    return check_led_result(L, led_show());
}

// led.hsv(h, s, v) -> r, g, b     h: 0..359 (wraps), s and v: 0..255
static int l_led_hsv(lua_State *L)
{
    lua_Integer h = luaL_checkinteger(L, 1);
    lua_Integer s = luaL_checkinteger(L, 2);
    lua_Integer v = luaL_checkinteger(L, 3);

    int H = (int)(((h % 360) + 360) % 360);
    int S = clamp8(s), V = clamp8(v);

    int region = H / 60;
    int rem = (H % 60) * 255 / 60;
    int p = V * (255 - S) / 255;
    int q = V * (255 - S * rem / 255) / 255;
    int t = V * (255 - S * (255 - rem) / 255) / 255;

    int r, g, b;
    switch (region) {
        case 0:  r = V; g = t; b = p; break;
        case 1:  r = q; g = V; b = p; break;
        case 2:  r = p; g = V; b = t; break;
        case 3:  r = p; g = q; b = V; break;
        case 4:  r = t; g = p; b = V; break;
        default: r = V; g = p; b = q; break;
    }
    lua_pushinteger(L, r);
    lua_pushinteger(L, g);
    lua_pushinteger(L, b);
    return 3;
}

// ---- interpreter setup + script body, run under lua_pcall ----

static const luaL_Reg k_libs[] = {
    { LUA_GNAME,       luaopen_base      },
    { LUA_COLIBNAME,   luaopen_coroutine },
    { LUA_TABLIBNAME,  luaopen_table     },
    { LUA_STRLIBNAME,  luaopen_string    },
    { LUA_MATHLIBNAME, luaopen_math      },
    { LUA_UTF8LIBNAME, luaopen_utf8      },
    // Not opened on purpose: io, os, package (not needed) and debug
    // (a script could remove the stop hook with debug.sethook).
    { nullptr, nullptr }
};

static const luaL_Reg k_led_funcs[] = {
    { "count", l_led_count },
    { "set",   l_led_set   },
    { "fill",  l_led_fill  },
    { "clear", l_led_clear },
    { "show",  l_led_show  },
    { "hsv",   l_led_hsv   },
    { nullptr, nullptr }
};

// Called in protected mode; any error (even out-of-memory during setup) is caught by the caller.
static int l_main(lua_State *L)
{
    const char *path = (const char *)lua_touserdata(L, 1);

    for (const luaL_Reg *lib = k_libs; lib->func; lib++) {
        luaL_requiref(L, lib->name, lib->func, 1);
        lua_pop(L, 1);
    }

    lua_pushcfunction(L, l_delay);
    lua_setglobal(L, "delay");
    lua_pushcfunction(L, l_millis);
    lua_setglobal(L, "millis");
    luaL_newlib(L, k_led_funcs);
    lua_setglobal(L, "led");

    lua_sethook(L, exec_hook, LUA_MASKCOUNT, HOOK_COUNT);

    if (luaL_loadfile(L, path) != LUA_OK) return lua_error(L);   // syntax error / unreadable file
    lua_call(L, 0, 0);
    return 0;
}

// ---- the task that owns the interpreter ----

static void exec_task(void *)
{
    char path[64];
    snprintf(path, sizeof(path), "%s/%s", FS_BASE, s_status.name);

    LuaMem mem = { 0, LUA_MEM_LIMIT };
    char result[sizeof(s_status.result)];
    bool failed = false;

    ESP_LOGI(TAG, "script start: %s", path);

    lua_State *L = lua_newstate(exec_alloc, &mem);
    if (!L) {
        snprintf(result, sizeof(result), "error: out of memory");
        failed = true;
    } else {
        lua_pushcfunction(L, l_main);
        lua_pushlightuserdata(L, path);
        int rc = lua_pcall(L, 1, 0, 0);

        if (xEventGroupGetBits(s_events) & STOP_BIT) {
            snprintf(result, sizeof(result), "stopped");
        } else if (rc != LUA_OK) {
            const char *msg = lua_tostring(L, -1);
            snprintf(result, sizeof(result), "error: %s", msg ? msg : "(non-string error)");
            failed = true;
        } else {
            snprintf(result, sizeof(result), "finished");
        }
        lua_close(L);
    }

    ESP_LOGI(TAG, "script end: %s", result);
    status_set(nullptr, result, failed);
    s_running = false;
    xEventGroupSetBits(s_events, DONE_BIT);
    vTaskDelete(nullptr);
}

// ---- control: call with s_ctl_lock held ----

static bool exec_stop_locked()
{
    if (!s_running) return true;
    xEventGroupSetBits(s_events, STOP_BIT);
    EventBits_t bits = xEventGroupWaitBits(s_events, DONE_BIT, pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(STOP_TIMEOUT_MS));
    return (bits & DONE_BIT) != 0;
}

// Stops the running script (if any). Optionally blanks the strip afterwards.
static bool exec_stop(bool clear_after)
{
    xSemaphoreTake(s_ctl_lock, portMAX_DELAY);
    bool ok = exec_stop_locked();
    if (ok && clear_after) {
        led_fill(0, 0, 0);
        led_show();
    }
    xSemaphoreGive(s_ctl_lock);
    return ok;
}

// Stops whatever is running, then starts name. Returns nullptr on success, else an error message.
static const char *exec_start(const char *name)
{
    const char *err = nullptr;
    xSemaphoreTake(s_ctl_lock, portMAX_DELAY);

    if (!exec_stop_locked()) {
        err = "previous script did not stop";
    } else {
        xEventGroupClearBits(s_events, STOP_BIT | DONE_BIT);
        status_set(name, "running", false);
        s_running = true;
        if (xTaskCreate(exec_task, "lua", LUA_STACK_BYTES, nullptr, LUA_PRIORITY, nullptr) != pdPASS) {
            s_running = false;
            err = "cannot create task (low memory)";
            status_set(nullptr, err, true);
        }
    }

    xSemaphoreGive(s_ctl_lock);
    return err;
}

static esp_err_t exec_init()
{
    s_led_lock    = xSemaphoreCreateMutex();
    s_ctl_lock    = xSemaphoreCreateMutex();
    s_status_lock = xSemaphoreCreateMutex();
    s_events      = xEventGroupCreate();
    if (!s_led_lock || !s_ctl_lock || !s_status_lock || !s_events) return ESP_ERR_NO_MEM;
    status_set("", "idle", false);
    return ESP_OK;
}

// ============================================================================
// HTTP API
//
//   POST /led?id=3&r=255&g=0&b=0[&show=0]     set one LED      (409 while a script runs)
//   POST /led/all?r=0&g=0&b=50                set all LEDs     (409 while a script runs)
//   POST /run/<name>.lua                      stop current script, run this one
//   POST /stop[?clear=1]                      stop the script (optionally blank the strip)
//   GET  /status                              what is running / how the last one ended
// ============================================================================

static esp_err_t reply(httpd_req_t *req, const char *status, const char *json)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t reply(httpd_req_t *req, const char *status, const std::string &json)
{
    return reply(req, status, json.c_str());
}

static std::string json_str(const char *s)
{
    std::string o = "\"";
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20)         { o += ' '; }
        else                       { o += (char)c; }
    }
    o += '"';
    return o;
}

static std::string status_json(bool ok)
{
    char name[sizeof(s_status.name)];
    char result[sizeof(s_status.result)];
    xSemaphoreTake(s_status_lock, portMAX_DELAY);
    snprintf(name, sizeof(name), "%s", s_status.name);
    snprintf(result, sizeof(result), "%s", s_status.result);
    xSemaphoreGive(s_status_lock);

    std::string j = ok ? "{\"ok\":true," : "{\"ok\":false,";
    j += "\"running\":";
    j += s_running ? "true" : "false";
    j += ",\"name\":" + json_str(name);
    j += ",\"result\":" + json_str(result) + "}";
    return j;
}

// Same rules as the file server: letters, digits, _ - . ; max 32 chars; ends in .lua; no leading dot.
static bool valid_script_name(const std::string &n)
{
    if (n.size() < 5 || n.size() > 32 || n[0] == '.') return false;
    for (char c : n) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    return n.compare(n.size() - 4, 4, ".lua") == 0;
}

static bool name_from_uri(httpd_req_t *req, const char *prefix, std::string &name)
{
    size_t plen = strlen(prefix);
    if (strncmp(req->uri, prefix, plen) != 0) return false;
    const char *p = req->uri + plen;
    name.assign(p, strcspn(p, "?#"));
    return valid_script_name(name);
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

static bool get_query(httpd_req_t *req, char *buf, size_t size)
{
    return httpd_req_get_url_query_str(req, buf, size) == ESP_OK;
}

static esp_err_t busy_reply(httpd_req_t *req)
{
    return reply(req, "409 Conflict",
                 "{\"ok\":false,\"error\":\"a script is running; POST /stop first\"}");
}

// ---- LEDs ----

static esp_err_t handle_led(httpd_req_t *req)
{
    if (s_running) return busy_reply(req);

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

    esp_err_t err = led_set((uint32_t)id, (uint8_t)r, (uint8_t)g, (uint8_t)b);
    if (err == ESP_OK && show) err = led_show();

    return err == ESP_OK
        ? reply(req, "200 OK", "{\"ok\":true}")
        : reply(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"led update failed\"}");
}

static esp_err_t handle_led_all(httpd_req_t *req)
{
    if (s_running) return busy_reply(req);

    char q[64];
    long r, g, b;
    if (!get_query(req, q, sizeof(q)) ||
        !query_uint(q, "r", 255, r) ||
        !query_uint(q, "g", 255, g) ||
        !query_uint(q, "b", 255, b)) {
        return reply(req, "400 Bad Request",
                     "{\"ok\":false,\"error\":\"need r, g, b (0..255)\"}");
    }

    esp_err_t err = led_fill((uint8_t)r, (uint8_t)g, (uint8_t)b);
    if (err == ESP_OK) err = led_show();

    return err == ESP_OK
        ? reply(req, "200 OK", "{\"ok\":true}")
        : reply(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"led update failed\"}");
}

// ---- scripts ----

static esp_err_t handle_run(httpd_req_t *req)
{
    std::string name;
    if (!name_from_uri(req, "/run/", name)) {
        return reply(req, "400 Bad Request", "{\"ok\":false,\"error\":\"use /run/<name>.lua\"}");
    }

    // Check the file first, so a typo doesn't kill the script that is currently playing.
    std::string path = std::string(FS_BASE) + "/" + name;
    struct stat st;
    if (stat(path.c_str(), &st) != 0) {
        return reply(req, "404 Not Found", "{\"ok\":false,\"error\":\"script not found\"}");
    }

    const char *err = exec_start(name.c_str());
    if (err) {
        return reply(req, "500 Internal Server Error",
                     std::string("{\"ok\":false,\"error\":") + json_str(err) + "}");
    }

    // Give the script a moment so syntax/load errors can be reported right away.
    EventBits_t bits = xEventGroupWaitBits(s_events, DONE_BIT, pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(RUN_GRACE_MS));
    bool failed = (bits & DONE_BIT) && s_last_failed;

    return reply(req, failed ? "422 Unprocessable Entity" : "200 OK", status_json(!failed));
}

static esp_err_t handle_stop(httpd_req_t *req)
{
    bool clear = false;
    char q[32];
    long v;
    if (get_query(req, q, sizeof(q)) && query_uint(q, "clear", 1, v)) clear = (v == 1);

    bool was_running = s_running;
    std::string before = status_json(true);   // name of the script being stopped

    if (!exec_stop(clear)) {
        return reply(req, "500 Internal Server Error",
                     "{\"ok\":false,\"error\":\"script did not stop in time\"}");
    }

    std::string j = std::string("{\"ok\":true,\"was_running\":") + (was_running ? "true" : "false");
    if (was_running) {
        // reuse the name field from the snapshot taken before stopping
        size_t a = before.find("\"name\":");
        size_t b = before.find(",\"result\"");
        if (a != std::string::npos && b != std::string::npos) {
            j += "," + before.substr(a, b - a);
        }
    }
    j += "}";
    return reply(req, "200 OK", j);
}

static esp_err_t handle_status(httpd_req_t *req)
{
    return reply(req, "200 OK", status_json(true));
}

static esp_err_t add_route(httpd_handle_t server, const char *uri, httpd_method_t method,
                           esp_err_t (*handler)(httpd_req_t *))
{
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = method;
    u.handler = handler;
    esp_err_t err = httpd_register_uri_handler(server, &u);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register %s failed: %s", uri, esp_err_to_name(err));
    }
    return err;
}

static esp_err_t register_routes()
{
    httpd_handle_t server = script_server_handle();
    if (!server) return ESP_FAIL;

    esp_err_t err = ESP_OK;
    err |= add_route(server, "/led",     HTTP_POST, handle_led);
    err |= add_route(server, "/led/all", HTTP_POST, handle_led_all);
    err |= add_route(server, "/run/*",   HTTP_POST, handle_run);
    err |= add_route(server, "/stop",    HTTP_POST, handle_stop);
    err |= add_route(server, "/status",  HTTP_GET,  handle_status);
    return err;
}

// ============================================================================
// Init
// ============================================================================

esp_err_t peripherals_init()
{
    esp_err_t err = exec_init();
    err |= ws2812_init(&led_strip, (gpio_num_t)CONFIG_GPIO_LED, (gpio_num_t)CONFIG_LED_COUNT);
    err |= fs_init();
    return err;
}

// Name kept so main.cpp doesn't change. It starts the HTTP server.
esp_err_t bytes_init(uint16_t port)
{
    wifi_init();
    if (!wifi_wait_connected(5000)) return ESP_FAIL;

    esp_err_t err = script_server_start(FS_BASE, port);
    if (err == ESP_OK) err = register_routes();
    return err;
}