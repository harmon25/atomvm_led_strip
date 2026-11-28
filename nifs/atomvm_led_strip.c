//
// Copyright (c) 2021 dushin.net
// All rights reserved.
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
//

#include <stdlib.h>
#include <stdint.h>

#include <atomvm_led_strip.h>
#include <context.h>
#include <defaultatoms.h>
#include <esp_log.h>
#include <esp32_sys.h>
#include <nifs.h>
#include <term.h>

// #define ENABLE_TRACE
#include "trace.h"

#define TAG "atomvm_led_strip"

static const char *const led_strip_atom = "\x9" "led_strip";
static const char *const rgbw_atom = "\x4" "rgbw";
static const char *const not_supported_atom = "\xD" "not_supported";
static const char *const invalid_state_atom = "\xD" "invalid_state";
static const char *const ws2812_atom = "\x6" "ws2812";
static const char *const sk6812_atom = "\x6" "sk6812";
static const char *const ws2811_atom = "\x6" "ws2811";
static const char *const ws2816_atom = "\x6" "ws2816";
static const char *const default_atom = "\x7" "default";
static const char *const grb_atom = "\x3" "grb";
static const char *const rgb_atom = "\x3" "rgb";
static const char *const grbw_atom = "\x4" "grbw";


static inline term ptr_to_binary(void *ptr, Context* ctx)
{
    return term_from_literal_binary(&ptr, sizeof(void *), &ctx->heap, ctx->global);
}


static inline void *binary_to_ptr(term binary)
{
    if (term_binary_size(binary) != sizeof(void *)) {
        return NULL;
    }
    const char *ptr = term_binary_data(binary);
    return *((void **) ptr);
}


static term led_strip_error(Context *ctx, esp_err_t err)
{
    if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
        RAISE_ERROR(OUT_OF_MEMORY_ATOM);
    }
    term reason;
    if (err == ESP_ERR_NOT_SUPPORTED) {
        reason = globalcontext_make_atom(ctx->global, not_supported_atom);
    } else if (err == ESP_ERR_INVALID_STATE) {
        reason = globalcontext_make_atom(ctx->global, invalid_state_atom);
    } else {
        reason = term_from_int(err);
    }
    term error_tuple = term_alloc_tuple(2, &ctx->heap);
    term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
    term_put_tuple_element(error_tuple, 1, reason);
    return error_tuple;
}


static term nif_init(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term pin = argv[0];
    VALIDATE_VALUE(pin, term_is_integer);
    term num_pixels = argv[1];
    VALIDATE_VALUE(num_pixels, term_is_integer);
    term channel = argv[2];
    VALIDATE_VALUE(channel, term_is_atom);
    term led_type_term = argv[3];
    VALIDATE_VALUE(led_type_term, term_is_atom);
    term led_model_term = argv[4];
    VALIDATE_VALUE(led_model_term, term_is_atom);
    term color_order_term = argv[5];
    VALIDATE_VALUE(color_order_term, term_is_atom);
    term invert_out_term = argv[6];
    VALIDATE_VALUE(invert_out_term, atom_is_boolean);
    // Note: channel argument is kept for API compatibility but ignored in ESP-IDF 5.x

    if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
        RAISE_ERROR(OUT_OF_MEMORY_ATOM);
    }

    // Determine LED type from atom
    avm_led_strip_type_t led_type = AVM_LED_STRIP_RGB;
    if (globalcontext_is_term_equal_to_atom_string(ctx->global, led_type_term, rgbw_atom)) {
        led_type = AVM_LED_STRIP_RGBW;
    }

    // Determine LED model (timing) from atom
    avm_led_model_t led_model = AVM_LED_MODEL_WS2812;
    if (globalcontext_is_term_equal_to_atom_string(ctx->global, led_model_term, sk6812_atom)) {
        led_model = AVM_LED_MODEL_SK6812;
    } else if (globalcontext_is_term_equal_to_atom_string(ctx->global, led_model_term, ws2811_atom)) {
        led_model = AVM_LED_MODEL_WS2811;
    } else if (globalcontext_is_term_equal_to_atom_string(ctx->global, led_model_term, ws2816_atom)) {
        led_model = AVM_LED_MODEL_WS2816;
    } else if (globalcontext_is_term_equal_to_atom_string(ctx->global, led_model_term, ws2812_atom)) {
        led_model = AVM_LED_MODEL_WS2812;
    }

    // Determine color component order from atom
    avm_color_order_t color_order = AVM_COLOR_ORDER_DEFAULT;
    if (globalcontext_is_term_equal_to_atom_string(ctx->global, color_order_term, grb_atom)) {
        color_order = AVM_COLOR_ORDER_GRB;
    } else if (globalcontext_is_term_equal_to_atom_string(ctx->global, color_order_term, rgb_atom)) {
        color_order = AVM_COLOR_ORDER_RGB;
    } else if (globalcontext_is_term_equal_to_atom_string(ctx->global, color_order_term, grbw_atom)) {
        color_order = AVM_COLOR_ORDER_GRBW;
    } else if (globalcontext_is_term_equal_to_atom_string(ctx->global, color_order_term, rgbw_atom)) {
        color_order = AVM_COLOR_ORDER_RGBW;
    } else if (globalcontext_is_term_equal_to_atom_string(ctx->global, color_order_term, default_atom)) {
        color_order = AVM_COLOR_ORDER_DEFAULT;
    }

    avm_led_strip_config_t strip_config = {
        .max_leds = term_to_int(num_pixels),
        .gpio_num = term_to_int(pin),
        .led_type = led_type,
        .led_model = led_model,
        .color_order = color_order,
        .invert_out = (invert_out_term == TRUE_ATOM),
    };
    
    avm_led_strip_t *strip = avm_led_strip_new(&strip_config);
    if (!strip) {
        TRACE("Failed to install WS2812 driver.\n");
        term error_tuple = term_alloc_tuple(2, &ctx->heap);
        term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
        term_put_tuple_element(error_tuple, 1, globalcontext_make_atom(ctx->global, led_strip_atom));
        return error_tuple;
    }
    
    ESP_LOGI(TAG, "Installed WS2812 driver.");
    return ptr_to_binary(strip, ctx);
}


static term nif_clear(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term timeout = argv[1];
    VALIDATE_VALUE(timeout, term_is_integer);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    esp_err_t err = strip->clear(strip, term_to_int(timeout));
    if (err != ESP_OK) {
        TRACE("Failed to clear led strip.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    TRACE("Cleared led strip.\n");
    return OK_ATOM;
}


static term nif_refresh(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term timeout = argv[1];
    VALIDATE_VALUE(timeout, term_is_integer);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    esp_err_t err = strip->refresh(strip, term_to_int(timeout));
    if (err != ESP_OK) {
        TRACE("Failed to refresh led strip.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    TRACE("Refreshed led strip.\n");
    return OK_ATOM;
}


static term nif_refresh_async(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    esp_err_t err = strip->refresh_async(strip);
    if (err != ESP_OK) {
        TRACE("Failed to asynchronously refresh led strip.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    TRACE("Started asynchronous refresh of led strip.\n");
    return OK_ATOM;
}


static term nif_refresh_async_done(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    esp_err_t err = strip->refresh_async_done(strip);
    if (err != ESP_OK) {
        TRACE("Failed to wait for asynchronous refresh.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    TRACE("Asynchronous refresh of led strip completed.\n");
    return OK_ATOM;
}


static term nif_switch_gpio(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term new_pin = argv[1];
    VALIDATE_VALUE(new_pin, term_is_integer);
    term invert_output = argv[2];
    VALIDATE_VALUE(invert_output, atom_is_boolean);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    esp_err_t err = strip->switch_gpio(strip, term_to_int(new_pin), invert_output == TRUE_ATOM);
    if (err != ESP_OK) {
        TRACE("Failed to switch led strip GPIO to %i.  err=%i\n", term_to_int(new_pin), err);
        return led_strip_error(ctx, err);
    }
    TRACE("Switched led strip GPIO to %i\n", term_to_int(new_pin));
    return OK_ATOM;
}


static term nif_set_pixel_rgb(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term index = argv[1];
    VALIDATE_VALUE(index, term_is_integer);
    term red = argv[2];
    VALIDATE_VALUE(red, term_is_integer);
    term green = argv[3];
    VALIDATE_VALUE(green, term_is_integer);
    term blue = argv[4];
    VALIDATE_VALUE(blue, term_is_integer);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    avm_int_t i = term_to_int(index);
    esp_err_t err = strip->set_pixel(strip, i, term_to_int(red), term_to_int(green), term_to_int(blue));
    if (err != ESP_OK) {
        TRACE("Failed to set pixel value on index %i (r=%i g=%i b=%i).  err=%i\n", i, red, green, blue, err);
        return led_strip_error(ctx, err);
    }
    TRACE("Set pixel %i to r=%i g=%i b=%i\n", i, term_to_int(red), term_to_int(green), term_to_int(blue));
    return OK_ATOM;
}


static term nif_set_pixel_hsv(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term index = argv[1];
    VALIDATE_VALUE(index, term_is_integer);
    term hue = argv[2];
    VALIDATE_VALUE(hue, term_is_integer);
    term saturation = argv[3];
    VALIDATE_VALUE(saturation, term_is_integer);
    term value = argv[4];
    VALIDATE_VALUE(value, term_is_integer);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    uint32_t red = 0;
    uint32_t green = 0;
    uint32_t blue = 0;
    avm_led_strip_hsv2rgb(term_to_int(hue), term_to_int(saturation), term_to_int(value), &red, &green, &blue);

    avm_int_t i = term_to_int(index);
    esp_err_t err = strip->set_pixel(strip, i, red, green, blue);
    if (err != ESP_OK) {
        TRACE("Failed to set pixel value on index %i (r=%i g=%i b=%i).  err=%i\n", i, red, green, blue, err);
        return led_strip_error(ctx, err);
    }
    TRACE("Set pixel %i to r=%i g=%i b=%i\n", i, term_to_int(red), term_to_int(green), term_to_int(blue));
    return OK_ATOM;
}


static term nif_set_pixel_hsvw(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term index = argv[1];
    VALIDATE_VALUE(index, term_is_integer);
    term hue = argv[2];
    VALIDATE_VALUE(hue, term_is_integer);
    term saturation = argv[3];
    VALIDATE_VALUE(saturation, term_is_integer);
    term value = argv[4];
    VALIDATE_VALUE(value, term_is_integer);
    term white = argv[5];
    VALIDATE_VALUE(white, term_is_integer);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    uint32_t red = 0;
    uint32_t green = 0;
    uint32_t blue = 0;
    avm_led_strip_hsv2rgb(term_to_int(hue), term_to_int(saturation), term_to_int(value), &red, &green, &blue);

    avm_int_t i = term_to_int(index);
    esp_err_t err = strip->set_pixel_rgbw(strip, i, red, green, blue, term_to_int(white));
    if (err != ESP_OK) {
        TRACE("Failed to set pixel value on index %i via HSVW.  err=%i\n", i, err);
        return led_strip_error(ctx, err);
    }
    TRACE("Set pixel %i via HSVW\n", i);
    return OK_ATOM;
}


static term nif_set_pixel_rgbw(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term index = argv[1];
    VALIDATE_VALUE(index, term_is_integer);
    term red = argv[2];
    VALIDATE_VALUE(red, term_is_integer);
    term green = argv[3];
    VALIDATE_VALUE(green, term_is_integer);
    term blue = argv[4];
    VALIDATE_VALUE(blue, term_is_integer);
    term white = argv[5];
    VALIDATE_VALUE(white, term_is_integer);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    avm_int_t i = term_to_int(index);
    esp_err_t err = strip->set_pixel_rgbw(strip, i, term_to_int(red), term_to_int(green), term_to_int(blue), term_to_int(white));
    if (err != ESP_OK) {
        TRACE("Failed to set pixel value on index %i (r=%i g=%i b=%i w=%i).  err=%i\n", i, term_to_int(red), term_to_int(green), term_to_int(blue), term_to_int(white), err);
        return led_strip_error(ctx, err);
    }
    TRACE("Set pixel %i to r=%i g=%i b=%i w=%i\n", i, term_to_int(red), term_to_int(green), term_to_int(blue), term_to_int(white));
    return OK_ATOM;
}


static term nif_set_brightness(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term brightness = argv[1];
    VALIDATE_VALUE(brightness, term_is_integer);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    avm_int_t br = term_to_int(brightness);
    if (br < 0 || br > 255) {
        if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
            RAISE_ERROR(OUT_OF_MEMORY_ATOM);
        }
        term error_tuple = term_alloc_tuple(2, &ctx->heap);
        term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
        term_put_tuple_element(error_tuple, 1, BADARG_ATOM);
        return error_tuple;
    }

    esp_err_t err = strip->set_brightness(strip, (uint8_t)br);
    if (err != ESP_OK) {
        TRACE("Failed to set brightness to %i.  err=%i\n", br, err);
        if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
            RAISE_ERROR(OUT_OF_MEMORY_ATOM);
        }
        term error_tuple = term_alloc_tuple(2, &ctx->heap);
        term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
        term_put_tuple_element(error_tuple, 1, term_from_int(err));
        return error_tuple;
    }
    TRACE("Set brightness to %i\n", br);
    return OK_ATOM;
}


static term nif_get_brightness(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    uint8_t brightness = strip->get_brightness(strip);
    return term_from_int(brightness);
}


static term nif_fill_rgb(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term num_pixels = argv[1];
    VALIDATE_VALUE(num_pixels, term_is_integer);
    term red = argv[2];
    VALIDATE_VALUE(red, term_is_integer);
    term green = argv[3];
    VALIDATE_VALUE(green, term_is_integer);
    term blue = argv[4];
    VALIDATE_VALUE(blue, term_is_integer);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);
    
    // Use optimized direct buffer fill
    esp_err_t err = strip->fill(strip, term_to_int(red), term_to_int(green), term_to_int(blue));
    if (err != ESP_OK) {
        TRACE("Failed to fill pixels.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    TRACE("Filled pixels with r=%i g=%i b=%i\n", term_to_int(red), term_to_int(green), term_to_int(blue));
    return OK_ATOM;
}


static term nif_fill_rgbw(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term num_pixels = argv[1];
    VALIDATE_VALUE(num_pixels, term_is_integer);
    term red = argv[2];
    VALIDATE_VALUE(red, term_is_integer);
    term green = argv[3];
    VALIDATE_VALUE(green, term_is_integer);
    term blue = argv[4];
    VALIDATE_VALUE(blue, term_is_integer);
    term white = argv[5];
    VALIDATE_VALUE(white, term_is_integer);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);
    
    // Use optimized direct buffer fill
    esp_err_t err = strip->fill_rgbw(strip, term_to_int(red), term_to_int(green), term_to_int(blue), term_to_int(white));
    if (err != ESP_OK) {
        TRACE("Failed to fill pixels (r=%i g=%i b=%i w=%i).  err=%i\n", term_to_int(red), term_to_int(green), term_to_int(blue), term_to_int(white), err);
        return led_strip_error(ctx, err);
    }
    TRACE("Filled pixels with r=%i g=%i b=%i w=%i\n", term_to_int(red), term_to_int(green), term_to_int(blue), term_to_int(white));
    return OK_ATOM;
}


static term nif_fill_hsv(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term num_pixels = argv[1];
    VALIDATE_VALUE(num_pixels, term_is_integer);
    term hue = argv[2];
    VALIDATE_VALUE(hue, term_is_integer);
    term saturation = argv[3];
    VALIDATE_VALUE(saturation, term_is_integer);
    term value = argv[4];
    VALIDATE_VALUE(value, term_is_integer);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);
    
    // Convert HSV to RGB
    uint32_t red = 0, green = 0, blue = 0;
    avm_led_strip_hsv2rgb(term_to_int(hue), term_to_int(saturation), term_to_int(value), &red, &green, &blue);
    
    // Use optimized direct buffer fill with converted RGB values
    esp_err_t err = strip->fill(strip, red, green, blue);
    if (err != ESP_OK) {
        TRACE("Failed to fill pixels.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    TRACE("Filled pixels with h=%i s=%i v=%i (r=%i g=%i b=%i)\n", 
          term_to_int(hue), term_to_int(saturation), term_to_int(value), red, green, blue);
    return OK_ATOM;
}


static term nif_fill_hsvw(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term num_pixels = argv[1];
    VALIDATE_VALUE(num_pixels, term_is_integer);
    term hue = argv[2];
    VALIDATE_VALUE(hue, term_is_integer);
    term saturation = argv[3];
    VALIDATE_VALUE(saturation, term_is_integer);
    term value = argv[4];
    VALIDATE_VALUE(value, term_is_integer);
    term white = argv[5];
    VALIDATE_VALUE(white, term_is_integer);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);
    
    // Convert HSV to RGB
    uint32_t red = 0, green = 0, blue = 0;
    avm_led_strip_hsv2rgb(term_to_int(hue), term_to_int(saturation), term_to_int(value), &red, &green, &blue);
    
    // Use optimized direct buffer fill with converted RGB + white values
    esp_err_t err = strip->fill_rgbw(strip, red, green, blue, term_to_int(white));
    if (err != ESP_OK) {
        TRACE("Failed to fill pixels (h=%i s=%i v=%i w=%i).  err=%i\n",
              term_to_int(hue), term_to_int(saturation), term_to_int(value), term_to_int(white), err);
        return led_strip_error(ctx, err);
    }
    TRACE("Filled pixels with h=%i s=%i v=%i w=%i\n", 
          term_to_int(hue), term_to_int(saturation), term_to_int(value), term_to_int(white));
    return OK_ATOM;
}


static term nif_set_pixels_rgb(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term offset_term = argv[1];
    VALIDATE_VALUE(offset_term, term_is_integer);
    term pixel_list = argv[2];
    VALIDATE_VALUE(pixel_list, term_is_list);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);
    avm_int_t offset = term_to_int(offset_term);

    avm_int_t index = 0;
    term current = pixel_list;
    while (!term_is_nil(current)) {
        term color = term_get_list_head(current);
        if (!term_is_tuple(color) || term_get_tuple_arity(color) != 3) {
            TRACE("Invalid color tuple at index %i\n", index);
            if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
                RAISE_ERROR(OUT_OF_MEMORY_ATOM);
            }
            term error_tuple = term_alloc_tuple(2, &ctx->heap);
            term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
            term_put_tuple_element(error_tuple, 1, BADARG_ATOM);
            return error_tuple;
        }

        term r_term = term_get_tuple_element(color, 0);
        term g_term = term_get_tuple_element(color, 1);
        term b_term = term_get_tuple_element(color, 2);

        if (!term_is_integer(r_term) || !term_is_integer(g_term) || !term_is_integer(b_term)) {
            TRACE("Invalid color values at index %i\n", index);
            if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
                RAISE_ERROR(OUT_OF_MEMORY_ATOM);
            }
            term error_tuple = term_alloc_tuple(2, &ctx->heap);
            term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
            term_put_tuple_element(error_tuple, 1, BADARG_ATOM);
            return error_tuple;
        }

        esp_err_t err = strip->set_pixel(strip, offset + index, term_to_int(r_term), term_to_int(g_term), term_to_int(b_term));
        if (err != ESP_OK) {
            TRACE("Failed to set pixel %i.  err=%i\n", offset + index, err);
            return led_strip_error(ctx, err);
        }

        current = term_get_list_tail(current);
        index++;
    }
    TRACE("Set %i pixels from list starting at offset %i\n", index, offset);
    return OK_ATOM;
}


static term nif_set_pixels_rgbw(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term offset_term = argv[1];
    VALIDATE_VALUE(offset_term, term_is_integer);
    term pixel_list = argv[2];
    VALIDATE_VALUE(pixel_list, term_is_list);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);
    avm_int_t offset = term_to_int(offset_term);

    avm_int_t index = 0;
    term current = pixel_list;
    while (!term_is_nil(current)) {
        term color = term_get_list_head(current);
        if (!term_is_tuple(color) || term_get_tuple_arity(color) != 4) {
            TRACE("Invalid color tuple at index %i\n", index);
            if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
                RAISE_ERROR(OUT_OF_MEMORY_ATOM);
            }
            term error_tuple = term_alloc_tuple(2, &ctx->heap);
            term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
            term_put_tuple_element(error_tuple, 1, BADARG_ATOM);
            return error_tuple;
        }

        term r_term = term_get_tuple_element(color, 0);
        term g_term = term_get_tuple_element(color, 1);
        term b_term = term_get_tuple_element(color, 2);
        term w_term = term_get_tuple_element(color, 3);

        if (!term_is_integer(r_term) || !term_is_integer(g_term) || !term_is_integer(b_term) || !term_is_integer(w_term)) {
            TRACE("Invalid color values at index %i\n", index);
            if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
                RAISE_ERROR(OUT_OF_MEMORY_ATOM);
            }
            term error_tuple = term_alloc_tuple(2, &ctx->heap);
            term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
            term_put_tuple_element(error_tuple, 1, BADARG_ATOM);
            return error_tuple;
        }

        esp_err_t err = strip->set_pixel_rgbw(strip, offset + index, term_to_int(r_term), term_to_int(g_term), term_to_int(b_term), term_to_int(w_term));
        if (err != ESP_OK) {
            TRACE("Failed to set pixel %i.  err=%i\n", offset + index, err);
            return led_strip_error(ctx, err);
        }

        current = term_get_list_tail(current);
        index++;
    }
    TRACE("Set %i RGBW pixels from list starting at offset %i\n", index, offset);
    return OK_ATOM;
}


static term render_rgb_common(Context *ctx, term argv[], bool async)
{
    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term offset_term = argv[1];
    VALIDATE_VALUE(offset_term, term_is_integer);
    term data_term = argv[2];
    VALIDATE_VALUE(data_term, term_is_binary);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);
    avm_int_t offset = term_to_int(offset_term);
    if (offset < 0 || (uint64_t) offset > UINT32_MAX) {
        TRACE("render_rgb: offset %i out of range\n", offset);
        if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
            RAISE_ERROR(OUT_OF_MEMORY_ATOM);
        }
        term error_tuple = term_alloc_tuple(2, &ctx->heap);
        term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
        term_put_tuple_element(error_tuple, 1, BADARG_ATOM);
        return error_tuple;
    }

    size_t size = term_binary_size(data_term);
    if (size % 3 != 0) {
        TRACE("render_rgb: binary size %u not multiple of 3\n", (unsigned)size);
        if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
            RAISE_ERROR(OUT_OF_MEMORY_ATOM);
        }
        term error_tuple = term_alloc_tuple(2, &ctx->heap);
        term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
        term_put_tuple_element(error_tuple, 1, BADARG_ATOM);
        return error_tuple;
    }
    uint32_t count = (uint32_t)(size / 3);
    const uint8_t *data = (const uint8_t *) term_binary_data(data_term);

    esp_err_t err = async
        ? strip->render_rgb_async(strip, offset, data, count)
        : strip->render_rgb(strip, offset, data, count);
    if (err != ESP_OK) {
        TRACE("render_rgb failed.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    TRACE("Rendered %u RGB pixels from binary at offset %i\n", (unsigned)count, offset);
    return OK_ATOM;
}


static term nif_render_rgb(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    return render_rgb_common(ctx, argv, false);
}


static term nif_render_rgb_async(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    return render_rgb_common(ctx, argv, true);
}


static term render_rgbw_common(Context *ctx, term argv[], bool async)
{
    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term offset_term = argv[1];
    VALIDATE_VALUE(offset_term, term_is_integer);
    term data_term = argv[2];
    VALIDATE_VALUE(data_term, term_is_binary);

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);
    avm_int_t offset = term_to_int(offset_term);
    if (offset < 0 || (uint64_t) offset > UINT32_MAX) {
        TRACE("render_rgbw: offset %i out of range\n", offset);
        if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
            RAISE_ERROR(OUT_OF_MEMORY_ATOM);
        }
        term error_tuple = term_alloc_tuple(2, &ctx->heap);
        term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
        term_put_tuple_element(error_tuple, 1, BADARG_ATOM);
        return error_tuple;
    }

    size_t size = term_binary_size(data_term);
    if (size % 4 != 0) {
        TRACE("render_rgbw: binary size %u not multiple of 4\n", (unsigned)size);
        if (UNLIKELY(memory_ensure_free(ctx, 3) != MEMORY_GC_OK)) {
            RAISE_ERROR(OUT_OF_MEMORY_ATOM);
        }
        term error_tuple = term_alloc_tuple(2, &ctx->heap);
        term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
        term_put_tuple_element(error_tuple, 1, BADARG_ATOM);
        return error_tuple;
    }
    uint32_t count = (uint32_t)(size / 4);
    const uint8_t *data = (const uint8_t *) term_binary_data(data_term);

    esp_err_t err = async
        ? strip->render_rgbw_async(strip, offset, data, count)
        : strip->render_rgbw(strip, offset, data, count);
    if (err != ESP_OK) {
        TRACE("render_rgbw failed.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    TRACE("Rendered %u RGBW pixels from binary at offset %i\n", (unsigned)count, offset);
    return OK_ATOM;
}


static term nif_render_rgbw(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    return render_rgbw_common(ctx, argv, false);
}


static term nif_render_rgbw_async(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    return render_rgbw_common(ctx, argv, true);
}


static term nif_tini(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term handle = argv[0];
    VALIDATE_VALUE(handle, term_is_binary);
    term channel = argv[1];
    VALIDATE_VALUE(channel, term_is_atom);
    // Note: channel argument is kept for API compatibility but ignored in ESP-IDF 5.x

    avm_led_strip_t *strip = (avm_led_strip_t *) binary_to_ptr(handle);

    esp_err_t err = strip->del(strip);
    if (err != ESP_OK) {
        TRACE("Failed to delete led strip.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }

    TRACE("LED strip tini'd\n");
    return OK_ATOM;
}


static const struct Nif init_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_init
};
static const struct Nif clear_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_clear
};
static const struct Nif refresh_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_refresh
};
static const struct Nif refresh_async_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_refresh_async
};
static const struct Nif refresh_async_done_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_refresh_async_done
};
static const struct Nif switch_gpio_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_switch_gpio
};
static const struct Nif set_pixel_hsv_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_set_pixel_hsv
};
static const struct Nif set_pixel_hsvw_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_set_pixel_hsvw
};
static const struct Nif set_pixel_rgb_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_set_pixel_rgb
};
static const struct Nif set_pixel_rgbw_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_set_pixel_rgbw
};
static const struct Nif set_brightness_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_set_brightness
};
static const struct Nif get_brightness_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_get_brightness
};
static const struct Nif fill_rgb_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_fill_rgb
};
static const struct Nif fill_rgbw_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_fill_rgbw
};
static const struct Nif fill_hsv_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_fill_hsv
};
static const struct Nif fill_hsvw_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_fill_hsvw
};
static const struct Nif set_pixels_rgb_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_set_pixels_rgb
};
static const struct Nif set_pixels_rgbw_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_set_pixels_rgbw
};
static const struct Nif render_rgb_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_render_rgb
};
static const struct Nif render_rgbw_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_render_rgbw
};
static const struct Nif render_rgb_async_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_render_rgb_async
};
static const struct Nif render_rgbw_async_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_render_rgbw_async
};
static const struct Nif tini_nif =
{
    .base.type = NIFFunctionType,
    .nif_ptr = nif_tini
};


//
// Component Nif Entrypoints
//

void atomvm_led_strip_init(GlobalContext *global)
{
    // no-op
}

const struct Nif *atomvm_led_strip_get_nif(const char *nifname)
{
    TRACE("Locating nif %s ...", nifname);
    if (strcmp("led_strip:nif_init/7", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &init_nif;
    }
    if (strcmp("led_strip:nif_clear/2", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &clear_nif;
    }
    if (strcmp("led_strip:nif_refresh/2", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &refresh_nif;
    }
    if (strcmp("led_strip:nif_refresh_async/1", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &refresh_async_nif;
    }
    if (strcmp("led_strip:nif_refresh_async_done/1", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &refresh_async_done_nif;
    }
    if (strcmp("led_strip:nif_switch_gpio/3", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &switch_gpio_nif;
    }
    if (strcmp("led_strip:nif_set_pixel_rgb/5", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &set_pixel_rgb_nif;
    }
    if (strcmp("led_strip:nif_set_pixel_rgbw/6", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &set_pixel_rgbw_nif;
    }
    if (strcmp("led_strip:nif_set_pixel_hsv/5", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &set_pixel_hsv_nif;
    }
    if (strcmp("led_strip:nif_set_pixel_hsvw/6", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &set_pixel_hsvw_nif;
    }
    if (strcmp("led_strip:nif_set_brightness/2", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &set_brightness_nif;
    }
    if (strcmp("led_strip:nif_get_brightness/1", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &get_brightness_nif;
    }
    if (strcmp("led_strip:nif_fill_rgb/5", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &fill_rgb_nif;
    }
    if (strcmp("led_strip:nif_fill_rgbw/6", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &fill_rgbw_nif;
    }
    if (strcmp("led_strip:nif_fill_hsv/5", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &fill_hsv_nif;
    }
    if (strcmp("led_strip:nif_fill_hsvw/6", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &fill_hsvw_nif;
    }
    if (strcmp("led_strip:nif_set_pixels_rgb/3", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &set_pixels_rgb_nif;
    }
    if (strcmp("led_strip:nif_set_pixels_rgbw/3", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &set_pixels_rgbw_nif;
    }
    if (strcmp("led_strip:nif_render_rgb/3", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &render_rgb_nif;
    }
    if (strcmp("led_strip:nif_render_rgbw/3", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &render_rgbw_nif;
    }
    if (strcmp("led_strip:nif_render_rgb_async/3", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &render_rgb_async_nif;
    }
    if (strcmp("led_strip:nif_render_rgbw_async/3", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &render_rgbw_async_nif;
    }
    if (strcmp("led_strip:nif_tini/2", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &tini_nif;
    }
    return NULL;
}

#include <sdkconfig.h>
#ifdef CONFIG_AVM_LED_STRIP_ENABLE
REGISTER_NIF_COLLECTION(atomvm_led_strip, atomvm_led_strip_init, NULL, atomvm_led_strip_get_nif)
#endif
