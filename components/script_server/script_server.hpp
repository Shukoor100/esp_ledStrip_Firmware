#pragma once

#include <cstdint>
#include "esp_err.h"
#include "esp_http_server.h"

// Starts the HTTP server (script file management on /files).
// Call after Wi-Fi is connected and the filesystem is mounted.
esp_err_t script_server_start(const char *base_path = "/lfs", uint16_t port = 80);
esp_err_t script_server_stop();

// Lets other code register extra URI handlers on the same server.
httpd_handle_t script_server_handle();