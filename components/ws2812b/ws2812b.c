
#include "ws2812b.h"

#include <stdlib.h>
#include <string.h>

#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "esp_rom_sys.h"

#define RMT_RESOLUTION_HZ  10000000
#define WS2812_RESET_US    80

struct ws2812_t {
    size_t led_count;
    uint8_t *pixels;

    rmt_channel_handle_t channel;
    rmt_encoder_handle_t encoder;
};

esp_err_t ws2812_init(ws2812_t **strip, gpio_num_t gpio, size_t led_count)
{
    if (!strip || led_count == 0 || led_count > SIZE_MAX / 3) {
        return ESP_ERR_INVALID_ARG;
    }

    *strip = NULL;

    ws2812_t *s = calloc(1, sizeof(ws2812_t));
    if (!s) return ESP_ERR_NO_MEM;

    s->led_count = led_count;
    s->pixels = calloc(led_count, 3);

    if (!s->pixels) {
        free(s);
        return ESP_ERR_NO_MEM;
    }

    rmt_tx_channel_config_t tx_config = {
        .gpio_num = gpio,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = RMT_RESOLUTION_HZ,
        .mem_block_symbols = 64,
        .trans_queue_depth = 1,
    };

    esp_err_t err = rmt_new_tx_channel(&tx_config, &s->channel);
    if (err != ESP_OK) goto fail;

    rmt_bytes_encoder_config_t encoder_config = {
        .bit0 = {
            .duration0 = 4,
            .level0 = 1,
            .duration1 = 9,
            .level1 = 0,
        },
        .bit1 = {
            .duration0 = 8,
            .level0 = 1,
            .duration1 = 5,
            .level1 = 0,
        },
        .flags.msb_first = true,
    };

    err = rmt_new_bytes_encoder(&encoder_config, &s->encoder);
    if (err != ESP_OK) goto fail;

    err = rmt_enable(s->channel);
    if (err != ESP_OK) goto fail;

    *strip = s;
    return ESP_OK;

fail:
    if (s->encoder) rmt_del_encoder(s->encoder);
    if (s->channel) rmt_del_channel(s->channel);

    free(s->pixels);
    free(s);

    return err;
}

esp_err_t ws2812_set_pixel(ws2812_t *s, size_t index,
                           uint8_t red, uint8_t green, uint8_t blue)
{
    if (!s || index >= s->led_count) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t offset = index * 3;

    s->pixels[offset]     = green;
    s->pixels[offset + 1] = red;
    s->pixels[offset + 2] = blue;

    return ESP_OK;
}

esp_err_t ws2812_set_all(ws2812_t *s,
                         uint8_t red, uint8_t green, uint8_t blue)
{
    if (!s) return ESP_ERR_INVALID_ARG;

    for (size_t i = 0; i < s->led_count; i++) {
        ws2812_set_pixel(s, i, red, green, blue);
    }

    return ESP_OK;
}

esp_err_t ws2812_clear(ws2812_t *s)
{
    if (!s) return ESP_ERR_INVALID_ARG;

    memset(s->pixels, 0, s->led_count * 3);

    return ESP_OK;
}

esp_err_t ws2812_show(ws2812_t *s)
{
    if (!s) return ESP_ERR_INVALID_ARG;

    rmt_transmit_config_t tx_config = {
        .loop_count = 0,
        .flags = {
            .eot_level = 0,
        },
    };

    esp_err_t err = rmt_transmit(
        s->channel,
        s->encoder,
        s->pixels,
        s->led_count * 3,
        &tx_config
    );

    if (err != ESP_OK) return err;

    err = rmt_tx_wait_all_done(s->channel, -1);

    if (err != ESP_OK) return err;

    esp_rom_delay_us(WS2812_RESET_US);

    return ESP_OK;
}

void ws2812_deinit(ws2812_t *s)
{
    if (!s) return;

    rmt_disable(s->channel);

    rmt_del_encoder(s->encoder);
    rmt_del_channel(s->channel);

    free(s->pixels);
    free(s);
}
