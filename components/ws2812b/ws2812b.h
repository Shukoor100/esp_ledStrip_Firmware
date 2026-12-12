
#pragma once

#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
#include "driver/gpio.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ws2812_t ws2812_t;

esp_err_t ws2812_init(ws2812_t **strip, gpio_num_t gpio, size_t led_count);

esp_err_t ws2812_set_pixel(ws2812_t *strip, size_t index,
                           uint8_t red, uint8_t green, uint8_t blue);

esp_err_t ws2812_set_all(ws2812_t *strip,
                         uint8_t red, uint8_t green, uint8_t blue);

esp_err_t ws2812_clear(ws2812_t *strip);

esp_err_t ws2812_show(ws2812_t *strip);

void ws2812_deinit(ws2812_t *strip);

#ifdef __cplusplus
}
#endif
