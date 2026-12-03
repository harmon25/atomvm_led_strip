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
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <atomvm_led_strip.h>
#include <context.h>
#include <defaultatoms.h>
#include <erl_nif_priv.h>
#include <esp_log.h>
#include <esp32_sys.h>
#include <globalcontext.h>
#include <nifs.h>
#include <term.h>

// #define ENABLE_TRACE
#include "trace.h"

#define TAG "atomvm_led_strip"
#define LUT_RGB_SIZE (256 * 3)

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

struct LedStripResource
{
    avm_led_strip_t *strip;
    SemaphoreHandle_t lock;
};

static ErlNifResourceType *led_strip_resource_type = NULL;

static void led_strip_resource_dtor(ErlNifEnv *caller_env, void *obj)
{
    UNUSED(caller_env);
    struct LedStripResource *rsrc = (struct LedStripResource *) obj;
    if (rsrc->lock != NULL) {
        xSemaphoreTake(rsrc->lock, portMAX_DELAY);
        if (rsrc->strip != NULL) {
            rsrc->strip->del(rsrc->strip);
            rsrc->strip = NULL;
        }
        xSemaphoreGive(rsrc->lock);
        vSemaphoreDelete(rsrc->lock);
        rsrc->lock = NULL;
    } else if (rsrc->strip != NULL) {
        rsrc->strip->del(rsrc->strip);
        rsrc->strip = NULL;
    }
}

static const ErlNifResourceTypeInit LedStripResourceTypeInit = {
    .members = 1,
    .dtor = led_strip_resource_dtor,
};

static term make_error_tuple(Context *ctx, term reason)
{
    if (UNLIKELY(memory_ensure_free(ctx, TUPLE_SIZE(2)) != MEMORY_GC_OK)) {
        RAISE_ERROR(OUT_OF_MEMORY_ATOM);
    }
    term error_tuple = term_alloc_tuple(2, &ctx->heap);
    term_put_tuple_element(error_tuple, 0, ERROR_ATOM);
    term_put_tuple_element(error_tuple, 1, reason);
    return error_tuple;
}

static term led_strip_error(Context *ctx, esp_err_t err)
{
    term reason;
    if (err == ESP_ERR_NOT_SUPPORTED) {
        reason = globalcontext_make_atom(ctx->global, not_supported_atom);
    } else if (err == ESP_ERR_INVALID_STATE) {
        reason = globalcontext_make_atom(ctx->global, invalid_state_atom);
    } else if (err == ESP_ERR_INVALID_ARG) {
        reason = BADARG_ATOM;
    } else {
        reason = term_from_int(err);
    }
    return make_error_tuple(ctx, reason);
}

// Acquire the resource and its mutex. Returns:
//   0 -> locked and open (*rsrc_out and *strip_out set; caller must unlock)
//   1 -> invalid handle term (caller should RAISE_ERROR(BADARG_ATOM))
//   2 -> handle already stopped (not locked; caller should return invalid_state)
static int lock_strip(Context *ctx, term handle, struct LedStripResource **rsrc_out, avm_led_strip_t **strip_out)
{
    void *ptr = NULL;
    if (UNLIKELY(!enif_get_resource(erl_nif_env_from_context(ctx), handle, led_strip_resource_type, &ptr))) {
        return 1;
    }
    struct LedStripResource *rsrc = (struct LedStripResource *) ptr;
    xSemaphoreTake(rsrc->lock, portMAX_DELAY);
    if (UNLIKELY(rsrc->strip == NULL)) {
        xSemaphoreGive(rsrc->lock);
        return 2;
    }
    *rsrc_out = rsrc;
    *strip_out = rsrc->strip;
    return 0;
}

#define ACQUIRE_STRIP(ctx, handle, rsrc, strip)                         \
    struct LedStripResource *rsrc = NULL;                               \
    avm_led_strip_t *strip = NULL;                                      \
    do {                                                                \
        int _lock_rc = lock_strip((ctx), (handle), &(rsrc), &(strip));  \
        if (UNLIKELY(_lock_rc == 1)) {                                  \
            RAISE_ERROR(BADARG_ATOM);                                   \
        }                                                               \
        if (UNLIKELY(_lock_rc == 2)) {                                  \
            return led_strip_error((ctx), ESP_ERR_INVALID_STATE);       \
        }                                                               \
    } while (0)

#define RELEASE_STRIP(rsrc) xSemaphoreGive((rsrc)->lock)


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
    term dither_term = argv[7];
    VALIDATE_VALUE(dither_term, atom_is_boolean);
    // Note: channel argument is kept for API compatibility but ignored in ESP-IDF 5.x

    avm_led_strip_type_t led_type = AVM_LED_STRIP_RGB;
    if (globalcontext_is_term_equal_to_atom_string(ctx->global, led_type_term, rgbw_atom)) {
        led_type = AVM_LED_STRIP_RGBW;
    }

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
        .dither = (dither_term == TRUE_ATOM),
    };

    avm_led_strip_t *strip = avm_led_strip_new(&strip_config);
    if (!strip) {
        TRACE("Failed to install WS2812 driver.\n");
        return make_error_tuple(ctx, globalcontext_make_atom(ctx->global, led_strip_atom));
    }

    struct LedStripResource *rsrc = enif_alloc_resource(led_strip_resource_type, sizeof(struct LedStripResource));
    if (IS_NULL_PTR(rsrc)) {
        strip->del(strip);
        RAISE_ERROR(OUT_OF_MEMORY_ATOM);
    }

    rsrc->lock = xSemaphoreCreateMutex();
    if (rsrc->lock == NULL) {
        rsrc->strip = NULL;
        strip->del(strip);
        enif_release_resource(rsrc);
        RAISE_ERROR(OUT_OF_MEMORY_ATOM);
    }
    rsrc->strip = strip;

    if (UNLIKELY(memory_ensure_free(ctx, TERM_BOXED_RESOURCE_SIZE + TUPLE_SIZE(2)) != MEMORY_GC_OK)) {
        enif_release_resource(rsrc);
        RAISE_ERROR(OUT_OF_MEMORY_ATOM);
    }

    term handle_term = term_from_resource(rsrc, &ctx->heap);
    enif_release_resource(rsrc);

    term ok_tuple = term_alloc_tuple(2, &ctx->heap);
    term_put_tuple_element(ok_tuple, 0, OK_ATOM);
    term_put_tuple_element(ok_tuple, 1, handle_term);

    ESP_LOGI(TAG, "Installed WS2812 driver.");
    return ok_tuple;
}


static term nif_tini(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    void *ptr = NULL;
    if (UNLIKELY(!enif_get_resource(erl_nif_env_from_context(ctx), argv[0], led_strip_resource_type, &ptr))) {
        RAISE_ERROR(BADARG_ATOM);
    }

    struct LedStripResource *rsrc = (struct LedStripResource *) ptr;
    xSemaphoreTake(rsrc->lock, portMAX_DELAY);
    if (rsrc->strip == NULL) {
        xSemaphoreGive(rsrc->lock);
        return OK_ATOM;
    }

    esp_err_t err = rsrc->strip->del(rsrc->strip);
    rsrc->strip = NULL;
    xSemaphoreGive(rsrc->lock);

    if (err != ESP_OK) {
        TRACE("Failed to delete led strip.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }

    TRACE("LED strip tini'd\n");
    return OK_ATOM;
}


static term nif_clear(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = strip->clear(strip, 100);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        TRACE("Failed to clear led strip.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_refresh(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = strip->refresh(strip, 100);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        TRACE("Failed to refresh led strip.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_refresh_async(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = strip->refresh_async(strip);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        TRACE("Failed to asynchronously refresh led strip.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_refresh_async_done(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = strip->refresh_async_done(strip);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        TRACE("Failed to wait for asynchronous refresh.  err=%i\n", err);
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_switch_gpio(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term new_pin = argv[1];
    VALIDATE_VALUE(new_pin, term_is_integer);
    term invert_output = argv[2];
    VALIDATE_VALUE(invert_output, atom_is_boolean);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = strip->switch_gpio(strip, term_to_int(new_pin), invert_output == TRUE_ATOM);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        TRACE("Failed to switch led strip GPIO to %i.  err=%i\n", term_to_int(new_pin), err);
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_set_pixel_rgb(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term index = argv[1];
    VALIDATE_VALUE(index, term_is_integer);
    term red = argv[2];
    VALIDATE_VALUE(red, term_is_integer);
    term green = argv[3];
    VALIDATE_VALUE(green, term_is_integer);
    term blue = argv[4];
    VALIDATE_VALUE(blue, term_is_integer);

    avm_int_t i = term_to_int(index);
    if (i < 0) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = strip->set_pixel(strip, (uint32_t) i, term_to_int(red), term_to_int(green), term_to_int(blue));
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_set_pixel_rgbw(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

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

    avm_int_t i = term_to_int(index);
    if (i < 0) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = strip->set_pixel_rgbw(strip, (uint32_t) i, term_to_int(red), term_to_int(green), term_to_int(blue), term_to_int(white));
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_set_pixel_hsv(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term index = argv[1];
    VALIDATE_VALUE(index, term_is_integer);
    term hue = argv[2];
    VALIDATE_VALUE(hue, term_is_integer);
    term saturation = argv[3];
    VALIDATE_VALUE(saturation, term_is_integer);
    term value = argv[4];
    VALIDATE_VALUE(value, term_is_integer);

    avm_int_t i = term_to_int(index);
    if (i < 0) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    uint32_t red = 0, green = 0, blue = 0;
    avm_led_strip_hsv2rgb(term_to_int(hue), term_to_int(saturation), term_to_int(value), &red, &green, &blue);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = strip->set_pixel(strip, (uint32_t) i, red, green, blue);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_set_pixel_hsvw(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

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

    avm_int_t i = term_to_int(index);
    if (i < 0) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    uint32_t red = 0, green = 0, blue = 0;
    avm_led_strip_hsv2rgb(term_to_int(hue), term_to_int(saturation), term_to_int(value), &red, &green, &blue);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = strip->set_pixel_rgbw(strip, (uint32_t) i, red, green, blue, term_to_int(white));
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_set_brightness(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term brightness = argv[1];
    VALIDATE_VALUE(brightness, term_is_integer);

    avm_int_t br = term_to_int(brightness);
    if (br < 0 || br > 255) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = strip->set_brightness(strip, (uint8_t) br);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_get_brightness(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    uint8_t brightness = strip->get_brightness(strip);
    RELEASE_STRIP(rsrc);

    return term_from_int(brightness);
}


static term fill_rgb_common(Context *ctx, term argv[], bool async)
{
    term red = argv[1];
    VALIDATE_VALUE(red, term_is_integer);
    term green = argv[2];
    VALIDATE_VALUE(green, term_is_integer);
    term blue = argv[3];
    VALIDATE_VALUE(blue, term_is_integer);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = async
        ? strip->fill_async(strip, term_to_int(red), term_to_int(green), term_to_int(blue))
        : strip->fill(strip, term_to_int(red), term_to_int(green), term_to_int(blue));
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_fill_rgb(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return fill_rgb_common(ctx, argv, false);
}


static term nif_fill_rgb_async(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return fill_rgb_common(ctx, argv, true);
}


static term fill_rgbw_common(Context *ctx, term argv[], bool async)
{
    term red = argv[1];
    VALIDATE_VALUE(red, term_is_integer);
    term green = argv[2];
    VALIDATE_VALUE(green, term_is_integer);
    term blue = argv[3];
    VALIDATE_VALUE(blue, term_is_integer);
    term white = argv[4];
    VALIDATE_VALUE(white, term_is_integer);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = async
        ? strip->fill_rgbw_async(strip, term_to_int(red), term_to_int(green), term_to_int(blue), term_to_int(white))
        : strip->fill_rgbw(strip, term_to_int(red), term_to_int(green), term_to_int(blue), term_to_int(white));
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_fill_rgbw(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return fill_rgbw_common(ctx, argv, false);
}


static term nif_fill_rgbw_async(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return fill_rgbw_common(ctx, argv, true);
}


static term fill_hsv_common(Context *ctx, term argv[], bool async)
{
    term hue = argv[1];
    VALIDATE_VALUE(hue, term_is_integer);
    term saturation = argv[2];
    VALIDATE_VALUE(saturation, term_is_integer);
    term value = argv[3];
    VALIDATE_VALUE(value, term_is_integer);

    uint32_t red = 0, green = 0, blue = 0;
    avm_led_strip_hsv2rgb(term_to_int(hue), term_to_int(saturation), term_to_int(value), &red, &green, &blue);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = async
        ? strip->fill_async(strip, red, green, blue)
        : strip->fill(strip, red, green, blue);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_fill_hsv(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return fill_hsv_common(ctx, argv, false);
}


static term nif_fill_hsv_async(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return fill_hsv_common(ctx, argv, true);
}


static term fill_hsvw_common(Context *ctx, term argv[], bool async)
{
    term hue = argv[1];
    VALIDATE_VALUE(hue, term_is_integer);
    term saturation = argv[2];
    VALIDATE_VALUE(saturation, term_is_integer);
    term value = argv[3];
    VALIDATE_VALUE(value, term_is_integer);
    term white = argv[4];
    VALIDATE_VALUE(white, term_is_integer);

    uint32_t red = 0, green = 0, blue = 0;
    avm_led_strip_hsv2rgb(term_to_int(hue), term_to_int(saturation), term_to_int(value), &red, &green, &blue);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = async
        ? strip->fill_rgbw_async(strip, red, green, blue, term_to_int(white))
        : strip->fill_rgbw(strip, red, green, blue, term_to_int(white));
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_fill_hsvw(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return fill_hsvw_common(ctx, argv, false);
}


static term nif_fill_hsvw_async(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return fill_hsvw_common(ctx, argv, true);
}


static term nif_set_pixels_rgb(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term offset_term = argv[1];
    VALIDATE_VALUE(offset_term, term_is_integer);
    term pixel_list = argv[2];
    VALIDATE_VALUE(pixel_list, term_is_list);

    avm_int_t offset = term_to_int(offset_term);
    if (offset < 0) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);

    avm_int_t index = 0;
    term current = pixel_list;
    esp_err_t err = ESP_OK;
    bool bad_item = false;

    while (!term_is_nil(current)) {
        term color = term_get_list_head(current);
        if (!term_is_tuple(color) || term_get_tuple_arity(color) != 3) {
            bad_item = true;
            break;
        }

        term r_term = term_get_tuple_element(color, 0);
        term g_term = term_get_tuple_element(color, 1);
        term b_term = term_get_tuple_element(color, 2);

        if (!term_is_integer(r_term) || !term_is_integer(g_term) || !term_is_integer(b_term)) {
            bad_item = true;
            break;
        }

        err = strip->set_pixel(strip, (uint32_t)(offset + index), term_to_int(r_term), term_to_int(g_term), term_to_int(b_term));
        if (err != ESP_OK) {
            break;
        }

        current = term_get_list_tail(current);
        index++;
    }

    RELEASE_STRIP(rsrc);

    if (bad_item) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }
    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_set_pixels_rgbw(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);

    term offset_term = argv[1];
    VALIDATE_VALUE(offset_term, term_is_integer);
    term pixel_list = argv[2];
    VALIDATE_VALUE(pixel_list, term_is_list);

    avm_int_t offset = term_to_int(offset_term);
    if (offset < 0) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);

    avm_int_t index = 0;
    term current = pixel_list;
    esp_err_t err = ESP_OK;
    bool bad_item = false;

    while (!term_is_nil(current)) {
        term color = term_get_list_head(current);
        if (!term_is_tuple(color) || term_get_tuple_arity(color) != 4) {
            bad_item = true;
            break;
        }

        term r_term = term_get_tuple_element(color, 0);
        term g_term = term_get_tuple_element(color, 1);
        term b_term = term_get_tuple_element(color, 2);
        term w_term = term_get_tuple_element(color, 3);

        if (!term_is_integer(r_term) || !term_is_integer(g_term) || !term_is_integer(b_term) || !term_is_integer(w_term)) {
            bad_item = true;
            break;
        }

        err = strip->set_pixel_rgbw(strip, (uint32_t)(offset + index), term_to_int(r_term), term_to_int(g_term), term_to_int(b_term), term_to_int(w_term));
        if (err != ESP_OK) {
            break;
        }

        current = term_get_list_tail(current);
        index++;
    }

    RELEASE_STRIP(rsrc);

    if (bad_item) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }
    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term render_rgb_common(Context *ctx, term argv[], bool async)
{
    term offset_term = argv[1];
    VALIDATE_VALUE(offset_term, term_is_integer);
    term data_term = argv[2];
    VALIDATE_VALUE(data_term, term_is_binary);

    avm_int_t offset = term_to_int(offset_term);
    if (offset < 0 || (uint64_t) offset > UINT32_MAX) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    size_t size = term_binary_size(data_term);
    if (size % 3 != 0) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }
    uint32_t count = (uint32_t)(size / 3);
    const uint8_t *data = (const uint8_t *) term_binary_data(data_term);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = async
        ? strip->render_rgb_async(strip, (uint32_t) offset, data, count)
        : strip->render_rgb(strip, (uint32_t) offset, data, count);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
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
    term offset_term = argv[1];
    VALIDATE_VALUE(offset_term, term_is_integer);
    term data_term = argv[2];
    VALIDATE_VALUE(data_term, term_is_binary);

    avm_int_t offset = term_to_int(offset_term);
    if (offset < 0 || (uint64_t) offset > UINT32_MAX) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    size_t size = term_binary_size(data_term);
    if (size % 4 != 0) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }
    uint32_t count = (uint32_t)(size / 4);
    const uint8_t *data = (const uint8_t *) term_binary_data(data_term);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = async
        ? strip->render_rgbw_async(strip, (uint32_t) offset, data, count)
        : strip->render_rgbw(strip, (uint32_t) offset, data, count);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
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


static term render_indexed_common(Context *ctx, term argv[], bool async)
{
    term offset_term = argv[1];
    VALIDATE_VALUE(offset_term, term_is_integer);
    term indices_term = argv[2];
    VALIDATE_VALUE(indices_term, term_is_binary);
    term lut_term = argv[3];
    VALIDATE_VALUE(lut_term, term_is_binary);

    avm_int_t offset = term_to_int(offset_term);
    if (offset < 0 || (uint64_t) offset > UINT32_MAX) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    if (term_binary_size(lut_term) != LUT_RGB_SIZE) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    uint32_t count = (uint32_t) term_binary_size(indices_term);
    const uint8_t *indices = (const uint8_t *) term_binary_data(indices_term);
    const uint8_t *lut = (const uint8_t *) term_binary_data(lut_term);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = async
        ? strip->render_indexed_async(strip, (uint32_t) offset, indices, count, lut)
        : strip->render_indexed(strip, (uint32_t) offset, indices, count, lut);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_render_indexed(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return render_indexed_common(ctx, argv, false);
}


static term nif_render_indexed_async(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return render_indexed_common(ctx, argv, true);
}


static term render_lerp_indexed_common(Context *ctx, term argv[], bool async)
{
    term offset_term = argv[1];
    VALIDATE_VALUE(offset_term, term_is_integer);
    term prev_term = argv[2];
    VALIDATE_VALUE(prev_term, term_is_binary);
    term curr_term = argv[3];
    VALIDATE_VALUE(curr_term, term_is_binary);
    term alpha_term = argv[4];
    VALIDATE_VALUE(alpha_term, term_is_integer);
    term lut_term = argv[5];
    VALIDATE_VALUE(lut_term, term_is_binary);

    avm_int_t offset = term_to_int(offset_term);
    avm_int_t alpha = term_to_int(alpha_term);
    if (offset < 0 || (uint64_t) offset > UINT32_MAX || alpha < 0 || alpha > 256) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    size_t prev_size = term_binary_size(prev_term);
    if (prev_size != term_binary_size(curr_term) || term_binary_size(lut_term) != LUT_RGB_SIZE) {
        return make_error_tuple(ctx, BADARG_ATOM);
    }

    uint32_t count = (uint32_t) prev_size;
    const uint8_t *prev = (const uint8_t *) term_binary_data(prev_term);
    const uint8_t *curr = (const uint8_t *) term_binary_data(curr_term);
    const uint8_t *lut = (const uint8_t *) term_binary_data(lut_term);

    ACQUIRE_STRIP(ctx, argv[0], rsrc, strip);
    esp_err_t err = async
        ? strip->render_lerp_indexed_async(strip, (uint32_t) offset, prev, curr, count, (uint32_t) alpha, lut)
        : strip->render_lerp_indexed(strip, (uint32_t) offset, prev, curr, count, (uint32_t) alpha, lut);
    RELEASE_STRIP(rsrc);

    if (err != ESP_OK) {
        return led_strip_error(ctx, err);
    }
    return OK_ATOM;
}


static term nif_render_lerp_indexed(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return render_lerp_indexed_common(ctx, argv, false);
}


static term nif_render_lerp_indexed_async(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    return render_lerp_indexed_common(ctx, argv, true);
}


static const struct Nif init_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_init };
static const struct Nif tini_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_tini };
static const struct Nif clear_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_clear };
static const struct Nif refresh_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_refresh };
static const struct Nif refresh_async_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_refresh_async };
static const struct Nif refresh_async_done_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_refresh_async_done };
static const struct Nif switch_gpio_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_switch_gpio };
static const struct Nif set_pixel_rgb_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_set_pixel_rgb };
static const struct Nif set_pixel_rgbw_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_set_pixel_rgbw };
static const struct Nif set_pixel_hsv_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_set_pixel_hsv };
static const struct Nif set_pixel_hsvw_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_set_pixel_hsvw };
static const struct Nif set_brightness_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_set_brightness };
static const struct Nif get_brightness_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_get_brightness };
static const struct Nif fill_rgb_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_fill_rgb };
static const struct Nif fill_rgbw_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_fill_rgbw };
static const struct Nif fill_hsv_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_fill_hsv };
static const struct Nif fill_hsvw_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_fill_hsvw };
static const struct Nif fill_rgb_async_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_fill_rgb_async };
static const struct Nif fill_rgbw_async_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_fill_rgbw_async };
static const struct Nif fill_hsv_async_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_fill_hsv_async };
static const struct Nif fill_hsvw_async_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_fill_hsvw_async };
static const struct Nif set_pixels_rgb_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_set_pixels_rgb };
static const struct Nif set_pixels_rgbw_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_set_pixels_rgbw };
static const struct Nif render_rgb_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_render_rgb };
static const struct Nif render_rgbw_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_render_rgbw };
static const struct Nif render_rgb_async_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_render_rgb_async };
static const struct Nif render_rgbw_async_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_render_rgbw_async };
static const struct Nif render_indexed_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_render_indexed };
static const struct Nif render_indexed_async_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_render_indexed_async };
static const struct Nif render_lerp_indexed_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_render_lerp_indexed };
static const struct Nif render_lerp_indexed_async_nif = { .base.type = NIFFunctionType, .nif_ptr = nif_render_lerp_indexed_async };


//
// Component Nif Entrypoints
//

void atomvm_led_strip_init(GlobalContext *global)
{
    ErlNifEnv env;
    erl_nif_env_partial_init_from_globalcontext(&env, global);
    led_strip_resource_type = enif_init_resource_type(
        &env, "led_strip_resource", &LedStripResourceTypeInit, ERL_NIF_RT_CREATE, NULL);
}

const struct Nif *atomvm_led_strip_get_nif(const char *nifname)
{
    TRACE("Locating nif %s ...", nifname);
    if (strcmp("led_strip:nif_init/8", nifname) == 0) return &init_nif;
    if (strcmp("led_strip:nif_tini/1", nifname) == 0) return &tini_nif;
    if (strcmp("led_strip:nif_clear/1", nifname) == 0) return &clear_nif;
    if (strcmp("led_strip:nif_refresh/1", nifname) == 0) return &refresh_nif;
    if (strcmp("led_strip:nif_refresh_async/1", nifname) == 0) return &refresh_async_nif;
    if (strcmp("led_strip:nif_refresh_async_done/1", nifname) == 0) return &refresh_async_done_nif;
    if (strcmp("led_strip:nif_switch_gpio/3", nifname) == 0) return &switch_gpio_nif;
    if (strcmp("led_strip:nif_set_pixel_rgb/5", nifname) == 0) return &set_pixel_rgb_nif;
    if (strcmp("led_strip:nif_set_pixel_rgbw/6", nifname) == 0) return &set_pixel_rgbw_nif;
    if (strcmp("led_strip:nif_set_pixel_hsv/5", nifname) == 0) return &set_pixel_hsv_nif;
    if (strcmp("led_strip:nif_set_pixel_hsvw/6", nifname) == 0) return &set_pixel_hsvw_nif;
    if (strcmp("led_strip:nif_set_brightness/2", nifname) == 0) return &set_brightness_nif;
    if (strcmp("led_strip:nif_get_brightness/1", nifname) == 0) return &get_brightness_nif;
    if (strcmp("led_strip:nif_fill_rgb/4", nifname) == 0) return &fill_rgb_nif;
    if (strcmp("led_strip:nif_fill_rgbw/5", nifname) == 0) return &fill_rgbw_nif;
    if (strcmp("led_strip:nif_fill_hsv/4", nifname) == 0) return &fill_hsv_nif;
    if (strcmp("led_strip:nif_fill_hsvw/5", nifname) == 0) return &fill_hsvw_nif;
    if (strcmp("led_strip:nif_fill_rgb_async/4", nifname) == 0) return &fill_rgb_async_nif;
    if (strcmp("led_strip:nif_fill_rgbw_async/5", nifname) == 0) return &fill_rgbw_async_nif;
    if (strcmp("led_strip:nif_fill_hsv_async/4", nifname) == 0) return &fill_hsv_async_nif;
    if (strcmp("led_strip:nif_fill_hsvw_async/5", nifname) == 0) return &fill_hsvw_async_nif;
    if (strcmp("led_strip:nif_set_pixels_rgb/3", nifname) == 0) return &set_pixels_rgb_nif;
    if (strcmp("led_strip:nif_set_pixels_rgbw/3", nifname) == 0) return &set_pixels_rgbw_nif;
    if (strcmp("led_strip:nif_render_rgb/3", nifname) == 0) return &render_rgb_nif;
    if (strcmp("led_strip:nif_render_rgbw/3", nifname) == 0) return &render_rgbw_nif;
    if (strcmp("led_strip:nif_render_rgb_async/3", nifname) == 0) return &render_rgb_async_nif;
    if (strcmp("led_strip:nif_render_rgbw_async/3", nifname) == 0) return &render_rgbw_async_nif;
    if (strcmp("led_strip:nif_render_indexed/4", nifname) == 0) return &render_indexed_nif;
    if (strcmp("led_strip:nif_render_indexed_async/4", nifname) == 0) return &render_indexed_async_nif;
    if (strcmp("led_strip:nif_render_lerp_indexed/6", nifname) == 0) return &render_lerp_indexed_nif;
    if (strcmp("led_strip:nif_render_lerp_indexed_async/6", nifname) == 0) return &render_lerp_indexed_async_nif;
    return NULL;
}

#include <sdkconfig.h>
#ifdef CONFIG_AVM_LED_STRIP_ENABLE
REGISTER_NIF_COLLECTION(atomvm_led_strip, atomvm_led_strip_init, NULL, atomvm_led_strip_get_nif)
#endif
