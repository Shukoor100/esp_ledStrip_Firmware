#pragma once

#include <cstdint>
#include <cstddef>
#include "esp_err.h"

// Packet header
#define PROTOCOL_HEADER_1       0xAA
#define PROTOCOL_HEADER_2       0x55

// Packet footer
#define PROTOCOL_FOOTER_1       0x55
#define PROTOCOL_FOOTER_2       0xAA

// Commands
#define CMD_SET_RGB             0x01

// Packet size
#define RGB_PACKET_SIZE         9

esp_err_t bytes_init(uint16_t port = 5000);
esp_err_t peripherals_init();
void processCommand(int client_sock, const uint8_t *data, size_t len);
