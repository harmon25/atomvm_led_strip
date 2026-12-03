# LED Strip

This AtomVM Erlang library and Nif can be used to control WS2812 and SK6812 LED strips using the ESP32 SoC for any Erlang/Elixir programs targeted for AtomVM on the ESP32 platform.

The AtomVM LedStrip library is only supported on the ESP32 platform.

## Features

- **Direct NIF resource handle** - Zero `gen_server` process overhead; C-level FreeRTOS mutex for safe concurrent access and automatic GC cleanup
- **RGB LED support** (WS2812, WS2812B) - 24-bit color (3 bytes per pixel)
- **RGBW LED support** (SK6812) - 32-bit color with dedicated white channel (4 bytes per pixel)
- **Global brightness control** - Efficient brightness scaling with optional 4-frame temporal dithering (`dither => true`)
- **Multiple color spaces** - RGB, RGBW, and HSV
- **Pipelined asynchronous & palette-indexed refresh** - `render_rgb_async`, `render_indexed_async`, `render_lerp_indexed_async`, and `fill_*_async` auto-await any previous DMA transfer and start the next in a single NIF call
- **Runtime GPIO switching** - `switch_gpio/2,3` (RMT backend, ESP-IDF >= 5.4.2)
- **LED models** - WS2812, SK6812, WS2811 and WS2816 timings

> **Requirement:** this component requires ESP-IDF **>= 5.2** and pulls in
> `espressif/led_strip` `^3.1.1` (see `idf_component.yml`).

## Build Instructions

The AtomVM LedStrip library is implemented as an AtomVM component, which includes some native C code that must be linked into the ESP32 AtomVM image.  In order to build and deploy this client code, you must build an AtomVM binary image with this component compiled and linked into the image.

For general instructions about how to build AtomVM and include third-party components into an AtomVM image, see the [AtomVM Build Instructions](https://doc.atomvm.net/build-instructions.html).

Once the AtomVM image including this component has been built, you can flash the image to your ESP32 device.  For instructions about how to flash AtomVM images to your ESP32 device, see the AtomVM [Getting Started Guide](https://doc.atomvm.net/getting-started-guide.html).

Once the AtomVM image including this component has been flashed to your ESP32 device, you can then include this project into your [`rebar3`](https://www.rebar3.org) project using the [`atomvm_rebar3_plugin`](https://github.com/atomvm/atomvm_rebar3_plugin), which provides targets for building AtomVM packbeam files and flashing them to your device.

## Programmer's Guide

The `atomvm_led_strip` library can be used to drive a strip of [WS2812](https://cdn-shop.adafruit.com/datasheets/WS2812.pdf) "Neopixel" LEDs or [SK6812](https://cdn-shop.adafruit.com/product-files/2757/p2757_SK6812RGBW_REV01.pdf) RGBW LEDs.

Neopixel LED strips are individually addressable sets of "pixels". RGB strips (WS2812) contain 3 LEDs per pixel (red, green, blue), while RGBW strips (SK6812) contain 4 LEDs per pixel (red, green, blue, white). Each color channel can be configured using an 8-bit value (`0..255`).

Colors can be specified using:
- **RGB** - Red, Green, Blue values (`0..255` each)
- **RGBW** - Red, Green, Blue, White values (`0..255` each) - for SK6812 strips only
- **HSV** - Hue (`0..359`), Saturation (`0..100`), Value (`0..100`)

AtomVM programmers interface with the `atomvm_led_strip` API via the `led_strip` module, which returns an opaque NIF resource handle associated with a specified LED strip and invokes the C driver directly with zero `gen_server` IPC overhead.

This guide provides an overview of the interfaces provided by this module.

### Lifecycle

Use the `led_strip:start/2` function to initialize an LED strip instance. Specify the ESP32 pin to which the LED strip is connected, as well as the number of LEDs in the strip. This function returns `{ok, LedStrip}` where `LedStrip` is an opaque NIF resource reference used in subsequent operations.

    %% erlang
    Pin = 18,
    NumPixels = 4,
    {ok, LedStrip} = led_strip:start(Pin, NumPixels),
    ...

Use the `led_strip:start/3` function to initialize an LED strip instance with non-default options. Options can be specified as an Erlang map or a proplist (keyword list in Elixir). The permissible entries are encapsulated in the following table:

| Key | Type | Default | Description |
| ----- | ----- | ------| ----|
| `led_type` | `rgb \| rgbw` | `rgb` | LED strip type. Use `rgbw` for SK6812 RGBW strips. |
| `led_model` | `ws2812 \| sk6812 \| ws2811 \| ws2816` | `ws2812` | LED chip timing model. Choose the chip your strip uses so the driver emits the right bit timings. |
| `color_order` | `default \| grb \| rgb \| grbw \| rgbw` | `default` | Order of the color components in each pixel. `default` selects GRB for RGB strips and GRBW for RGBW strips. `grb`/`rgb` are only valid with `led_type => rgb`; `grbw`/`rgbw` are only valid with `led_type => rgbw`. |
| `invert_out` | `boolean()` | `false` | Invert the output signal (useful with inverting level shifters). |
| `dither` | `boolean()` | `false` | Enable 4-frame ordered temporal dithering when scaling global brightness (`0 < brightness < 255`), smoothing dim gradients at high frame rates. |
| `timeout`   | `non_neg_integer()` | 100 | Legacy timeout option (ignored with ESP-IDF >= 5.2) |
| `channel`   | `channel_0 \| channel_1 \| channel_2 \| channel_3` | `channel_0` | Legacy option, ignored with ESP-IDF >= 5.2 |

For example, to use an RGBW strip:

    %% erlang
    Pin = 18,
    NumPixels = 4,
    {ok, LedStrip} = led_strip:start(Pin, NumPixels, #{led_type => rgbw}),
    ...

Or to select a specific LED model and color order:

    %% erlang
    %% SK6812 timings with an RGB (not GRB) component order and inverted output
    {ok, LedStrip} = led_strip:start(18, 4, #{
        led_type => rgbw,
        led_model => sk6812,
        color_order => rgbw,
        invert_out => true
    }),

Or in Elixir with a keyword list:

    # elixir
    {:ok, led_strip} = :led_strip.start(18, 4, led_type: :rgbw)

The returned `LedStrip` instance should be used for subsequent operations.

Use the `led_strip:stop/1` function to stop an LED strip instance and immediately free any hardware resources in use by it. Unreferenced handles are also cleaned up automatically when garbage-collected, and calling operations on a stopped handle returns `{error, invalid_state}`.

    %% erlang
    ok = led_strip:stop(LedStrip).

### Multiple Strips

You can drive multiple LED strips simultaneously by starting multiple LED strip instances on different GPIO pins:

    %% erlang
    %% Start three independent strips
    {ok, Strip1} = led_strip:start(18, 30),              %% 30-pixel RGB strip on pin 18
    {ok, Strip2} = led_strip:start(19, 60),              %% 60-pixel RGB strip on pin 19
    {ok, Strip3} = led_strip:start(21, 16, #{led_type => rgbw}),  %% 16-pixel RGBW strip on pin 21

Or in Elixir:

    # elixir
    {:ok, strip1} = :led_strip.start(18, 30)
    {:ok, strip2} = :led_strip.start(19, 60)
    {:ok, strip3} = :led_strip.start(21, 16, led_type: :rgbw)

Each strip is completely independent:
- Separate NIF resource handle & mutex
- Separate pixel buffer
- Separate hardware peripheral / channel
- Can be controlled from different processes concurrently

**Hardware Limits:** The number of simultaneous strips is limited by available RMT TX channels:

| ESP32 Variant | Max TX Channels | Max Strips |
|---------------|-----------------|------------|
| ESP32         | 4-8*            | 4-8        |
| ESP32-S2      | 4               | 4          |
| ESP32-S3      | 4               | 4          |
| ESP32-C3      | 2               | 2          |
| ESP32-C6      | 2               | 2          |

*ESP32 has 8 RMT channels that can be configured as TX or RX. Default is 4 TX + 4 RX.

RMT channels are automatically allocated by ESP-IDF when you call `led_strip:start`. If no channels are available, start will return an error.

> **Note:** The `channel` option in `led_strip:start/3` is legacy and ignored with ESP-IDF >= 5.2. Channel allocation is now automatic.

### Clearing pixels

Use the `led_strip:clear/1` function to clear all the pixels in the LED strip to an "off" value.

    %% erlang
    ok = led_strip:clear(LedStrip).

Clearing the LED strip will set all RGB values to 0.

### Setting Pixel values

Pixel colors can be set using and RGB or HSV color space.

Note that setting values will not change the state of the LED strip until the LedStrip instance is refreshed (see below).

#### RGB Color Space

Pixel colors can be set using the RGB color space via the `led_strip:set_pixel_rgb/5` function.  Pixel indices are in the range `[0..NumPixels-1]`.

For example, to set the second pixel in the strip (index 1) to all red, use:

    %% erlang
    ok = led_strip:set_pixel_rgb(LedStrip, 1, 255, 0, 0).

RGB values and their ranges are summarized in the following table:

| Parameter | Range | Description |
| ----- | ----- | ------|
| red   | `0..255` | Value of red LED |
| green | `0..255` | Value of green LED |
| blue | `0..255` | Value of blue LED |

#### RGBW Color Space (SK6812 only)

For RGBW strips (SK6812), pixel colors can be set using the `led_strip:set_pixel_rgbw/6` function. This function is only available when the strip was initialized with `led_type => rgbw`.

For example, to set the second pixel to red with 50% white:

    %% erlang
    ok = led_strip:set_pixel_rgbw(LedStrip, 1, 255, 0, 0, 128).

Or in Elixir:

    # elixir
    :ok = :led_strip.set_pixel_rgbw(led_strip, 1, 255, 0, 0, 128)

RGBW values and their ranges are summarized in the following table:

| Parameter | Range | Description |
| ----- | ----- | ------|
| red   | `0..255` | Value of red LED |
| green | `0..255` | Value of green LED |
| blue  | `0..255` | Value of blue LED |
| white | `0..255` | Value of white LED |

> **Note:** Calling `set_pixel_rgbw/6` on an RGB strip will return `{error, not_supported}`.

> **Note:** You can use `set_pixel_rgb/5` on RGBW strips - the white channel will be set to 0.

#### HSV color space

Pixel colors can be set using the HSV color space via the `led_strip:set_pixel_hsv/5` function.  Pixel indices are in the range `[0..NumPixels-1]`.

Information about the HSV color space is available via [this article](https://en.wikipedia.org/wiki/HSL_and_HSV).

For example, to set the second pixel in the strip (index 1) to all red, use:

    %% erlang
    ok = led_strip:set_pixel_hsv(LedStrip, 1, 0, 100, 100).

HSV values and their ranges are summarized in the following table:

| Parameter | Range | Description |
| ----- | ----- | ------|
| hue   | `0..359` | Pixel hue, expressed as degrees of rotation around a circle, starting with red at 0 degrees, green at 120 degrees, and blue at 240 degrees. |
| saturation | `0..100` | Color saturation, as a percentage, with 0 being all white, and 100 maximum color saturation. |
| value | `0..100` | Value, as a percentage, with 0 being all dark, and 100 maximum brightness. |

#### HSVW color space (SK6812 only)

For RGBW strips, use `led_strip:set_pixel_hsvw/6` to set a pixel using HSV values plus an independent white channel. The HSV values control the RGB LEDs while the white parameter controls the dedicated white LED.

    %% erlang
    %% Set pixel 0 to orange (H=30) at full saturation and value, with 50% white
    ok = led_strip:set_pixel_hsvw(LedStrip, 0, 30, 100, 100, 128).

Or in Elixir:

    # elixir
    :ok = :led_strip.set_pixel_hsvw(led_strip, 0, 30, 100, 100, 128)

| Parameter | Range | Description |
| ----- | ----- | ------|
| hue   | `0..359` | Pixel hue (same as HSV) |
| saturation | `0..100` | Color saturation (same as HSV) |
| value | `0..100` | Value/brightness of RGB LEDs (same as HSV) |
| white | `0..255` | Value of the dedicated white LED |

> **Note:** Calling `set_pixel_hsvw/6` on an RGB strip will return `{error, not_supported}`.

### Filling the Strip

Use the `led_strip:fill_rgb/4` function to set all pixels in the strip to the same color with a single call.

    %% erlang
    %% Fill entire strip with red
    ok = led_strip:fill_rgb(LedStrip, 255, 0, 0).

Or in Elixir:

    # elixir
    :ok = :led_strip.fill_rgb(led_strip, 255, 0, 0)

For RGBW strips, use `led_strip:fill_rgbw/5`:

    %% erlang
    %% Fill entire strip with pure white (using white LED only)
    ok = led_strip:fill_rgbw(LedStrip, 0, 0, 0, 255).

> **Note:** Calling `fill_rgbw/5` on an RGB strip will return `{error, not_supported}`.

#### Filling with HSV Colors

Use `led_strip:fill_hsv/4` to fill the strip using the HSV color space. This is convenient for color cycling effects like rainbows:

    %% erlang
    %% Fill entire strip with red (hue=0)
    ok = led_strip:fill_hsv(LedStrip, 0, 100, 100).
    
    %% Fill with cyan (hue=180) at 50% brightness
    ok = led_strip:fill_hsv(LedStrip, 180, 100, 50).

Or in Elixir:

    # elixir
    # Rainbow cycle - just increment hue each frame
    :ok = :led_strip.fill_hsv(led_strip, hue, 100, 50)

For RGBW strips, use `led_strip:fill_hsvw/5` to combine HSV color with the white channel:

    %% erlang
    %% Warm white: orange tint (H=30) plus white LED
    ok = led_strip:fill_hsvw(LedStrip, 30, 50, 50, 200).

> **Note:** Calling `fill_hsvw/5` on an RGB strip will return `{error, not_supported}`.

### Setting Multiple Pixels

Use `led_strip:set_pixels_rgb/2` to set multiple pixels at once from a list of `{R, G, B}` tuples. Pixels are set starting at index 0.

    %% erlang
    %% Set first 3 pixels to red, green, blue
    Colors = [{255, 0, 0}, {0, 255, 0}, {0, 0, 255}],
    ok = led_strip:set_pixels_rgb(LedStrip, Colors).

Or in Elixir:

    # elixir
    colors = [{255, 0, 0}, {0, 255, 0}, {0, 0, 255}]
    :ok = :led_strip.set_pixels_rgb(led_strip, colors)

Use `led_strip:set_pixels_rgb/3` to set pixels starting at a specific offset:

    %% erlang
    %% Set pixels 5, 6, 7 to red, green, blue
    Colors = [{255, 0, 0}, {0, 255, 0}, {0, 0, 255}],
    ok = led_strip:set_pixels_rgb(LedStrip, 5, Colors).

Or in Elixir:

    # elixir
    :ok = :led_strip.set_pixels_rgb(led_strip, 5, colors)

For RGBW strips, use `led_strip:set_pixels_rgbw/2` or `led_strip:set_pixels_rgbw/3` with `{R, G, B, W}` tuples:

    %% erlang
    %% Set pixels 2, 3, 4 with different white levels
    Colors = [{255, 0, 0, 0}, {0, 255, 0, 128}, {0, 0, 255, 255}],
    ok = led_strip:set_pixels_rgbw(LedStrip, 2, Colors).

The list can be shorter than the strip length - only the specified pixels will be updated.

> **Note:** Calling `set_pixels_rgbw/2` or `set_pixels_rgbw/3` on an RGB strip will return `{error, not_supported}`.

### Rendering from a Binary (set + refresh in one call)

For fast per-frame animation, use `led_strip:render_rgb/2,3` (or `render_rgbw/2,3` for SK6812 RGBW strips). These functions accept a packed binary of pixel values, set all pixels in one bulk operation, and refresh the strip in a single NIF call — avoiding the overhead of unpacking Erlang tuples in the NIF.

The binary is a flat sequence of bytes: 3 bytes per pixel for RGB (`<<R,G,B, R,G,B, ...>>`) or 4 bytes per pixel for RGBW (`<<R,G,B,W, R,G,B,W, ...>>`). The length must be a multiple of 3 (or 4) and may be shorter than the strip length.

    %% erlang
    %% Set first 3 pixels to red, green, blue and refresh in one call
    Bin = <<255,0,0, 0,255,0, 0,0,255>>,
    ok = led_strip:render_rgb(LedStrip, Bin).

    %% Starting at offset 5
    ok = led_strip:render_rgb(LedStrip, 5, Bin).

Or in Elixir:

    # elixir
    bin = <<255,0,0, 0,255,0, 0,0,255>>
    :ok = :led_strip.render_rgb(led_strip, bin)

For RGBW strips:

    %% erlang
    Bin = <<255,0,0,0, 0,255,0,128, 0,0,255,255>>,
    ok = led_strip:render_rgbw(LedStrip, Bin).

> **Note:** Calling `render_rgbw/2` or `render_rgbw/3` on an RGB strip will return `{error, not_supported}`.

This is the recommended path for animation loops that update the entire strip every frame. The existing `set_pixels_*/2,3` + `refresh/1` APIs remain available for callers that stage multiple updates before a single refresh.

### Palette-Indexed & Temporally-Interpolated Rendering

For palette-driven animations (such as fire, plasma, or heatmaps), `render_indexed/3,4` and `render_lerp_indexed/5,6` (plus their `*_async` variants) move the per-pixel LUT lookup and temporal interpolation into C:

    %% erlang
    %% Map 1-byte-per-pixel indices through a 768-byte (256 x RGB) LUT
    ok = led_strip:render_indexed_async(LedStrip, IndicesBin, Lut768).

    %% Interpolate PrevBin and CurrBin with Alpha in 0..256, then map through Lut768
    %% Each pixel index is (prev * (256 - Alpha) + curr * Alpha) bsr 8
    ok = led_strip:render_lerp_indexed_async(LedStrip, PrevBin, CurrBin, Alpha, Lut768).

Or in Elixir:

    # elixir
    :ok = :led_strip.render_lerp_indexed_async(led_strip, prev_heat, curr_heat, alpha, lut_768)

### Refreshing pixels

Use the `led_strip:refresh/1` function to refresh all the pixels in the LED strip.

    %% erlang
    ok = led_strip:refresh(LedStrip).

Refreshing the LED strip will manifest any changes made via any previous `set_pixel_*` operations (see above).

### Asynchronous Refresh & Pipelined Rendering

`led_strip:refresh/1` blocks until the whole frame has been transmitted. The `*_async` functions (`refresh_async/1`, `render_rgb_async/2,3`, `render_rgbw_async/2,3`, `render_indexed_async/3,4`, `render_lerp_indexed_async/5,6`, `fill_rgb_async/4`, `fill_rgbw_async/5`, `fill_hsv_async/4`, `fill_hsvw_async/5`) queue the DMA transmission and return immediately so CPU work overlaps with hardware transmission.

The driver tracks in-flight async transfers internally and automatically waits for any active transfer to finish before mutating the pixel buffer on the next call. Animation loops therefore only need **one call per frame**:

    %% erlang
    loop(LedStrip, State) ->
        {NextState, Bin} = next_frame(State),
        ok = led_strip:render_rgb_async(LedStrip, Bin),
        loop(LedStrip, NextState).

Or in Elixir:

    # elixir
    :ok = :led_strip.render_rgb_async(led_strip, bin)

Call `refresh_async_done/1` explicitly if you need to synchronize before non-strip work (returns `{error, invalid_state}` if no async transfer is in flight).

### Switching GPIO

`led_strip:switch_gpio/2,3` moves an already-initialized strip to a different GPIO pin without tearing down the handle:

    %% erlang
    ok = led_strip:switch_gpio(LedStrip, 19).          %% move to GPIO 19
    ok = led_strip:switch_gpio(LedStrip, 19, true).    %% move to GPIO 19 and invert output

Or in Elixir:

    # elixir
    :ok = :led_strip.switch_gpio(led_strip, 19, true)

> **Note:** this is only supported by the RMT backend and requires ESP-IDF **>= 5.4.2**; otherwise `{error, not_supported}` is returned.

### Brightness Control

Use the `led_strip:set_brightness/2` function to set the global brightness for the strip. Brightness is a value from 0 (off) to 255 (full brightness).

    %% erlang
    ok = led_strip:set_brightness(LedStrip, 128).  %% 50% brightness

Or in Elixir:

    # elixir
    :ok = :led_strip.set_brightness(led_strip, 128)

Brightness scaling is applied efficiently at refresh time, so:
- Original color values are preserved in memory
- Changing brightness and calling `refresh/1` immediately shows the effect
- No precision loss from repeated brightness changes
- Pass `dither => true` in `start/3` to enable 4-frame ordered temporal dithering on brightness scaling (smooths dim gradients at high frame rates)

Use the `led_strip:get_brightness/1` function to get the current brightness:

    %% erlang
    Brightness = led_strip:get_brightness(LedStrip).

### Concurrency

Each LED strip handle is an opaque NIF resource protected by a C-level FreeRTOS mutex (`SemaphoreHandle_t`), eliminating the overhead of an intermediate `gen_server` process while remaining safe for concurrent access:

- **Direct NIF dispatch**: calls invoke the C driver directly with zero message-passing or process-switching overhead.
- **Thread-safe**: concurrent calls from multiple Erlang processes (even across both cores on dual-core ESP32 SMP) serialize cleanly on the per-strip mutex.
- **Automatic cleanup**: if all references to a handle are dropped and garbage-collected without calling `stop/1`, the resource destructor awaits any in-flight DMA and frees the driver automatically. Calling `stop/1` releases hardware immediately and marks the handle closed (later calls return `{error, invalid_state}`).

#### Performance Tips

1. **Use palette-indexed or binary async rendering**: `render_lerp_indexed_async/5,6`, `render_indexed_async/3,4`, and `render_rgb_async/2,3` perform the entire per-pixel work and queue DMA in a single NIF call while auto-awaiting any previous transfer.
2. **Use `fill_*_async` for solid-color animations**: `fill_rgb_async/4` and `fill_hsv_async/4` fill and refresh in one call.
3. **Enable temporal dithering for dim animations**: start with `#{dither => true}` when running animations at low global brightness.

### API Reference

To generate Reference API documentation in HTML, issue the rebar3 target

    shell$ rebar3 edoc

from the top level of the `atomvm_led_strip` source tree. Output is written to the `doc` directory.

### Future Optimizations

- **DMA Double-Buffering**: prepare the next frame in a second hardware buffer while DMA transmits the current frame so `render_*_async` never has to wait even on very long strips.

---

Contributions implementing any of these optimizations are welcome!
