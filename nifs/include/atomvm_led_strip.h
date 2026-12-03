// Copyright 2019 Espressif Systems (Shanghai) PTE LTD
// Copyright 2024 dushin.net (modifications for AtomVM)
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// Internal AtomVM LED strip interface
// This wraps the ESP-IDF led_strip component with our interface

#ifndef ATOMVM_LED_STRIP_H
#define ATOMVM_LED_STRIP_H

#ifdef __cplusplus
extern "C" {
#endif

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

/**
 * @brief AtomVM LED Strip Type (forward declaration)
 */
typedef struct avm_led_strip_s avm_led_strip_t;

/**
 * @brief AtomVM LED Strip interface structure
 */
struct avm_led_strip_s {
    esp_err_t (*set_pixel)(avm_led_strip_t *strip, uint32_t index, uint32_t red, uint32_t green, uint32_t blue);
    esp_err_t (*set_pixel_rgbw)(avm_led_strip_t *strip, uint32_t index, uint32_t red, uint32_t green, uint32_t blue, uint32_t white);
    esp_err_t (*refresh)(avm_led_strip_t *strip, uint32_t timeout_ms);
    esp_err_t (*refresh_async)(avm_led_strip_t *strip);
    esp_err_t (*refresh_async_done)(avm_led_strip_t *strip);
    esp_err_t (*clear)(avm_led_strip_t *strip, uint32_t timeout_ms);
    esp_err_t (*del)(avm_led_strip_t *strip);
    esp_err_t (*set_brightness)(avm_led_strip_t *strip, uint8_t brightness);
    uint8_t (*get_brightness)(avm_led_strip_t *strip);
    esp_err_t (*fill)(avm_led_strip_t *strip, uint32_t red, uint32_t green, uint32_t blue);
    esp_err_t (*fill_rgbw)(avm_led_strip_t *strip, uint32_t red, uint32_t green, uint32_t blue, uint32_t white);
    esp_err_t (*fill_async)(avm_led_strip_t *strip, uint32_t red, uint32_t green, uint32_t blue);
    esp_err_t (*fill_rgbw_async)(avm_led_strip_t *strip, uint32_t red, uint32_t green, uint32_t blue, uint32_t white);
    esp_err_t (*render_rgb)(avm_led_strip_t *strip, uint32_t offset, const uint8_t *data, uint32_t count);
    esp_err_t (*render_rgbw)(avm_led_strip_t *strip, uint32_t offset, const uint8_t *data, uint32_t count);
    esp_err_t (*render_rgb_async)(avm_led_strip_t *strip, uint32_t offset, const uint8_t *data, uint32_t count);
    esp_err_t (*render_rgbw_async)(avm_led_strip_t *strip, uint32_t offset, const uint8_t *data, uint32_t count);
    esp_err_t (*render_indexed)(avm_led_strip_t *strip, uint32_t offset, const uint8_t *indices, uint32_t count, const uint8_t *lut);
    esp_err_t (*render_indexed_async)(avm_led_strip_t *strip, uint32_t offset, const uint8_t *indices, uint32_t count, const uint8_t *lut);
    esp_err_t (*render_lerp_indexed)(avm_led_strip_t *strip, uint32_t offset, const uint8_t *prev, const uint8_t *curr, uint32_t count, uint32_t alpha, const uint8_t *lut);
    esp_err_t (*render_lerp_indexed_async)(avm_led_strip_t *strip, uint32_t offset, const uint8_t *prev, const uint8_t *curr, uint32_t count, uint32_t alpha, const uint8_t *lut);
    esp_err_t (*switch_gpio)(avm_led_strip_t *strip, int new_gpio_num, bool invert_output);
};

/**
 * @brief LED Strip Type (RGB vs RGBW)
 */
typedef enum {
    AVM_LED_STRIP_RGB = 0,   /*!< RGB LEDs (WS2812, WS2812B) - 3 bytes per pixel */
    AVM_LED_STRIP_RGBW = 1,  /*!< RGBW LEDs (SK6812) - 4 bytes per pixel */
} avm_led_strip_type_t;

/**
 * @brief LED Strip Model (timing characteristics of the LED chip)
 */
typedef enum {
    AVM_LED_MODEL_WS2812 = 0,  /*!< WS2812 (default) */
    AVM_LED_MODEL_SK6812 = 1,  /*!< SK6812 */
    AVM_LED_MODEL_WS2811 = 2,  /*!< WS2811 */
    AVM_LED_MODEL_WS2816 = 3,  /*!< WS2816 */
} avm_led_model_t;

/**
 * @brief Order of color components in each pixel
 */
typedef enum {
    AVM_COLOR_ORDER_DEFAULT = 0,  /*!< Default: GRB (RGB strips) or GRBW (RGBW strips) */
    AVM_COLOR_ORDER_GRB = 1,      /*!< Green, Red, Blue */
    AVM_COLOR_ORDER_RGB = 2,      /*!< Red, Green, Blue */
    AVM_COLOR_ORDER_GRBW = 3,     /*!< Green, Red, Blue, White */
    AVM_COLOR_ORDER_RGBW = 4,     /*!< Red, Green, Blue, White */
} avm_color_order_t;

/**
 * @brief AtomVM LED Strip Configuration
 */
typedef struct {
    uint32_t max_leds;             /*!< Maximum LEDs in a single strip */
    int gpio_num;                  /*!< GPIO number */
    uint8_t brightness;            /*!< Global brightness (0-255), default 255 */
    avm_led_strip_type_t led_type; /*!< LED type (RGB or RGBW), default RGB */
    avm_led_model_t led_model;     /*!< LED model (timing), default WS2812 */
    avm_color_order_t color_order; /*!< Color component order, default GRB/GRBW */
    bool invert_out;               /*!< Invert the output signal, default false */
    bool dither;                   /*!< Enable 4-frame temporal dithering on brightness scaling */
} avm_led_strip_config_t;

/**
 * @brief Create a new LED strip driver
 *
 * Uses ESP-IDF led_strip component internally with automatic backend selection:
 * - ESP32 (original): SPI with DMA (best WiFi coexistence), RMT fallback
 * - ESP32-S3/C6/P4: RMT with DMA, SPI fallback
 * - Other targets: RMT, SPI fallback
 *
 * @param config LED strip configuration
 * @return LED strip instance or NULL on failure
 */
avm_led_strip_t *avm_led_strip_new(const avm_led_strip_config_t *config);

/**
 * @brief Convert HSV to RGB color space
 */
void avm_led_strip_hsv2rgb(uint32_t h, uint32_t s, uint32_t v, uint32_t *r, uint32_t *g, uint32_t *b);

#ifdef __cplusplus
}
#endif

#endif // ATOMVM_LED_STRIP_H
