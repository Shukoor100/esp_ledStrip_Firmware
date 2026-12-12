#pragma once

#include <cstdint>
#include <cstddef>
#include "esp_err.h"

esp_err_t bytes_init(uint16_t port = 5000);
void processCommand(int client_sock, const uint8_t *data, size_t len);
