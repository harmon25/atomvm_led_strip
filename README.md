# AtomVM LED Strip Library

This AtomVM Erlang library and Nif can be used to control WS2812 and SK6812 LED strips using the ESP32 SoC for any Erlang/Elixir programs targeted for AtomVM on the ESP32 platform.

## Features

- **Direct NIF resource handle** - Zero `gen_server` IPC overhead; C-side FreeRTOS mutex keeps multi-process access safe and automatic GC cleanup prevents handle leaks
- **RGB LED support** (WS2812, WS2812B) - 24-bit color (3 bytes per pixel)
- **RGBW LED support** (SK6812) - 32-bit color with dedicated white channel (4 bytes per pixel)
- **Global brightness control** - Efficient brightness scaling (0-255) with optional 4-frame temporal dithering (`dither => true`) for smooth low-brightness gradients
- **Multiple color spaces** - RGB, RGBW, HSV, and HSVW
- **Batch operations** - Fill entire strip (`fill_*` / `fill_*_async`) or set multiple pixels in a single call
- **Binary & palette-indexed rendering** - `render_rgb`/`render_rgbw`, `render_indexed`, and `render_lerp_indexed` (plus `*_async` variants) combine pixel update + DMA refresh in one NIF call
- **Multiple strips** - Drive multiple LED strips simultaneously on different GPIO pins
- **Pipelined asynchronous refresh** - `*_async` calls queue DMA and return immediately, automatically awaiting any previous in-flight transfer before touching the pixel buffer
- **Runtime GPIO switching** - `switch_gpio` moves a strip to another pin without restarting
- **LED models** - WS2812, SK6812, WS2811, and WS2816 timings, selectable at `start/3`
- **ESP-IDF >= 5.2 compatible** - Requires `espressif/led_strip` `^3.1.1`

This Nif is included as an add-on to the AtomVM base image.  In order to use this Nif in your AtomVM program, you must be able to build the AtomVM virtual machine, which in turn requires installation of the Espressif IDF SDK and tool chain.

## Quick Start

### Basic Usage (Erlang)

```erlang
%% Start a 4-pixel RGB LED strip on GPIO pin 18
{ok, LedStrip} = led_strip:start(18, 4),

%% Set individual pixels using RGB (0-255 per channel)
ok = led_strip:set_pixel_rgb(LedStrip, 0, 255, 0, 0),    %% Red
ok = led_strip:set_pixel_rgb(LedStrip, 1, 0, 255, 0),    %% Green
ok = led_strip:set_pixel_rgb(LedStrip, 2, 0, 0, 255),    %% Blue
ok = led_strip:set_pixel_rgb(LedStrip, 3, 255, 255, 0),  %% Yellow

%% Refresh to display changes
ok = led_strip:refresh(LedStrip).
```

### Basic Usage (Elixir)

```elixir
# Start a 4-pixel RGB LED strip on GPIO pin 18
{:ok, led_strip} = :led_strip.start(18, 4)

# Set individual pixels using RGB (0-255 per channel)
:ok = :led_strip.set_pixel_rgb(led_strip, 0, 255, 0, 0)    # Red
:ok = :led_strip.set_pixel_rgb(led_strip, 1, 0, 255, 0)    # Green
:ok = :led_strip.set_pixel_rgb(led_strip, 2, 0, 0, 255)    # Blue
:ok = :led_strip.set_pixel_rgb(led_strip, 3, 255, 255, 0)  # Yellow

# Refresh to display changes
:ok = :led_strip.refresh(led_strip)
```

### RGBW Strip (SK6812)

```erlang
%% Start a 4-pixel RGBW strip
{ok, LedStrip} = led_strip:start(18, 4, #{led_type => rgbw}),

%% Set pixels with RGBW (includes dedicated white channel)
ok = led_strip:set_pixel_rgbw(LedStrip, 0, 255, 0, 0, 0),    %% Pure red
ok = led_strip:set_pixel_rgbw(LedStrip, 1, 0, 0, 0, 255),    %% Pure white LED
ok = led_strip:refresh(LedStrip).
```

### HSV Color Space

```erlang
%% HSV: Hue (0-359), Saturation (0-100), Value (0-100)
ok = led_strip:set_pixel_hsv(LedStrip, 0, 0, 100, 50),    %% Red at 50% brightness
ok = led_strip:set_pixel_hsv(LedStrip, 1, 120, 100, 50),  %% Green
ok = led_strip:set_pixel_hsv(LedStrip, 2, 240, 100, 50),  %% Blue
ok = led_strip:refresh(LedStrip).
```

### Fill Entire Strip

```erlang
%% Fill all pixels with the same color
ok = led_strip:fill_rgb(LedStrip, 255, 0, 255),  %% Magenta
ok = led_strip:refresh(LedStrip).

%% Or with HSV
ok = led_strip:fill_hsv(LedStrip, 180, 100, 50), %% Cyan
ok = led_strip:refresh(LedStrip).
```

### Set Multiple Pixels at Once

```erlang
%% Set multiple pixels with a list of RGB tuples
Colors = [{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 0}],
ok = led_strip:set_pixels_rgb(LedStrip, Colors),
ok = led_strip:refresh(LedStrip).

%% With explicit starting index
ok = led_strip:set_pixels_rgb(LedStrip, 0, Colors),
ok = led_strip:refresh(LedStrip).
```

### Render from a Binary (set + refresh in one call)

For fast per-frame animation, pack pixel values into a binary and use
`render_rgb`/`render_rgbw` — set and refresh happen in a single NIF call,
and the NIF processes a flat binary instead of walking Erlang tuples.

```erlang
%% Packed RGB binary: <<R,G,B, R,G,B, ...>>
Bin = <<255,0,0, 0,255,0, 0,0,255, 255,255,0>>,
ok = led_strip:render_rgb(LedStrip, Bin).

%% Starting at offset 5
ok = led_strip:render_rgb(LedStrip, 5, Bin).

%% RGBW strips: <<R,G,B,W, R,G,B,W, ...>>
BinW = <<255,0,0,0, 0,255,0,128, 0,0,255,255>>,
ok = led_strip:render_rgbw(LedStrip, BinW).
```

```elixir
# Elixir
bin = <<255,0,0, 0,255,0, 0,0,255, 255,255,0>>
:ok = :led_strip.render_rgb(led_strip, bin)
```

### Brightness Control

```erlang
%% Set global brightness (0-255, default is 255)
ok = led_strip:set_brightness(LedStrip, 128),  %% 50% brightness

%% Get current brightness
Brightness = led_strip:get_brightness(LedStrip).
```

### Asynchronous Refresh & Pipelined Rendering

`refresh/1` blocks until the frame has been transmitted. The `*_async`
functions (`refresh_async/1`, `render_rgb_async/2,3`, `render_rgbw_async/2,3`,
`render_indexed_async/3,4`, `render_lerp_indexed_async/5,6`, `fill_*_async`)
queue the DMA transfer and return immediately so CPU work overlaps with
transmission.

Because the driver tracks in-flight async transfers internally, the next
mutating or render call automatically waits for the previous DMA transfer to
complete before updating the shared pixel buffer — animation loops only need
**one call per frame**:

```erlang
loop(LedStrip, Frame) ->
    Bin = next_frame(Frame),               %% <<R,G,B, R,G,B, ...>>
    ok = led_strip:render_rgb_async(LedStrip, Bin),
    loop(LedStrip, compute_next_state(Frame)).
```

```elixir
# Elixir
:ok = :led_strip.render_rgb_async(led_strip, bin)
```

You can still call `refresh_async_done/1` explicitly whenever you want to
synchronize before doing non-strip work (returns `{error, invalid_state}` if
no transfer is currently in flight).

### Palette-Indexed & Interpolated Rendering (fastest animation path)

For palette-driven effects (fire, plasma, heatmaps), pass an 8-bit index
binary (`1 byte/pixel`) and a 768-byte (`256 x 3`) RGB LUT binary directly to
C — avoiding per-pixel palette lookups and RGB binary construction in
Erlang/Elixir:

```erlang
%% Map 8-bit indices through a 256-entry RGB LUT and start async DMA
ok = led_strip:render_indexed_async(LedStrip, IndicesBin, Lut768).

%% Interpolate two 8-bit buffers (Alpha in 0..256), map through LUT, and start async DMA
%% Per pixel: idx = (prev * (256 - Alpha) + curr * Alpha) bsr 8
ok = led_strip:render_lerp_indexed_async(LedStrip, PrevBin, CurrBin, Alpha, Lut768).
```

```elixir
# Elixir
:ok = :led_strip.render_lerp_indexed_async(led_strip, prev_heat, curr_heat, alpha, lut_768)
```

### Switching GPIO

`switch_gpio/2,3` moves an existing strip to another GPIO pin at runtime
(RMT backend only; requires ESP-IDF >= 5.4.2, otherwise `{error, not_supported}`):

```erlang
ok = led_strip:switch_gpio(LedStrip, 19),          %% move to pin 19
ok = led_strip:switch_gpio(LedStrip, 19, true).    %% move and invert output
```

### Rainbow Animation Example

```erlang
-module(rainbow).
-export([start/0]).

-define(PIN, 18).
-define(NUM_PIXELS, 4).

start() ->
    {ok, LedStrip} = led_strip:start(?PIN, ?NUM_PIXELS),
    ok = led_strip:clear(LedStrip),
    %% Start a rainbow cycle on each pixel
    lists:foreach(
        fun(I) ->
            spawn(fun() -> loop(LedStrip, I, I * 90, 50) end)
        end,
        lists:seq(0, ?NUM_PIXELS - 1)
    ),
    timer:sleep(infinity).

loop(LedStrip, Index, Hue, DelayMs) ->
    ok = led_strip:set_pixel_hsv(LedStrip, Index, Hue, 100, 20),
    ok = led_strip:refresh(LedStrip),
    timer:sleep(DelayMs),
    loop(LedStrip, Index, (Hue + 1) rem 360, DelayMs).
```

## API Reference

### Lifecycle Functions

| Function | Description |
|----------|-------------|
| `start(Pin, NumPixels)` | Start an RGB LED strip driver |
| `start(Pin, NumPixels, Options)` | Start with options (led_type, led_model, color_order, invert_out, timeout) |
| `stop(LedStrip)` | Stop the LED strip driver |
| `clear(LedStrip)` | Turn off all pixels |
| `refresh(LedStrip)` | Push pixel buffer to the strip |
| `refresh_async(LedStrip)` | Start pushing the pixel buffer, returning immediately |
| `refresh_async_done(LedStrip)` | Wait for a `refresh_async` to complete |
| `switch_gpio(LedStrip, NewPin)` | Move the strip to another GPIO pin (RMT backend) |
| `switch_gpio(LedStrip, NewPin, InvertOutput)` | Move the strip and optionally invert the output |

### Pixel Functions

| Function | Description |
|----------|-------------|
| `set_pixel_rgb(LedStrip, I, R, G, B)` | Set pixel I to RGB color |
| `set_pixel_rgbw(LedStrip, I, R, G, B, W)` | Set pixel I to RGBW color (SK6812 only) |
| `set_pixel_hsv(LedStrip, I, H, S, V)` | Set pixel I to HSV color |
| `set_pixel_hsvw(LedStrip, I, H, S, V, W)` | Set pixel I to HSVW color (SK6812 only) |

### Batch Functions

| Function | Description |
|----------|-------------|
| `fill_rgb(LedStrip, R, G, B)` | Fill all pixels with RGB color |
| `fill_rgb_async(LedStrip, R, G, B)` | Fill all pixels with RGB color and start an async refresh |
| `fill_rgbw(LedStrip, R, G, B, W)` | Fill all pixels with RGBW color |
| `fill_rgbw_async(LedStrip, R, G, B, W)` | Fill all pixels with RGBW color and start an async refresh |
| `fill_hsv(LedStrip, H, S, V)` | Fill all pixels with HSV color |
| `fill_hsv_async(LedStrip, H, S, V)` | Fill all pixels with HSV color and start an async refresh |
| `fill_hsvw(LedStrip, H, S, V, W)` | Fill all pixels with HSVW color |
| `fill_hsvw_async(LedStrip, H, S, V, W)` | Fill all pixels with HSVW color and start an async refresh |
| `set_pixels_rgb(LedStrip, ColorList)` | Set multiple pixels from list of {R,G,B} tuples |
| `set_pixels_rgbw(LedStrip, ColorList)` | Set multiple pixels from list of {R,G,B,W} tuples |
| `render_rgb(LedStrip, Binary)` | Set pixels from packed `<<R,G,B,...>>` binary and refresh in one call |
| `render_rgb(LedStrip, Offset, Binary)` | Like `render_rgb/2` starting at `Offset` |
| `render_rgbw(LedStrip, Binary)` | Set pixels from packed `<<R,G,B,W,...>>` binary and refresh (SK6812 only) |
| `render_rgbw(LedStrip, Offset, Binary)` | Like `render_rgbw/2` starting at `Offset` |
| `render_rgb_async(LedStrip, Binary)` | Set pixels from packed `<<R,G,B,...>>` binary and start an async refresh |
| `render_rgb_async(LedStrip, Offset, Binary)` | Like `render_rgb_async/2` starting at `Offset` |
| `render_rgbw_async(LedStrip, Binary)` | Set pixels from packed `<<R,G,B,W,...>>` binary and start an async refresh (SK6812 only) |
| `render_rgbw_async(LedStrip, Offset, Binary)` | Like `render_rgbw_async/2` starting at `Offset` |
| `render_indexed(LedStrip, Indices, Lut)` | Map 8-bit palette indices through a 768-byte RGB LUT and refresh |
| `render_indexed(LedStrip, Offset, Indices, Lut)` | Like `render_indexed/3` starting at `Offset` |
| `render_indexed_async(LedStrip, Indices, Lut)` | Map 8-bit palette indices through a 768-byte RGB LUT and start an async refresh |
| `render_indexed_async(LedStrip, Offset, Indices, Lut)` | Like `render_indexed_async/3` starting at `Offset` |
| `render_lerp_indexed(LedStrip, Prev, Curr, Alpha, Lut)` | Interpolate two 8-bit index buffers (`Alpha` `0..256`), map through 768-byte LUT, and refresh |
| `render_lerp_indexed(LedStrip, Offset, Prev, Curr, Alpha, Lut)` | Like `render_lerp_indexed/5` starting at `Offset` |
| `render_lerp_indexed_async(LedStrip, Prev, Curr, Alpha, Lut)` | Interpolate two 8-bit index buffers (`Alpha` `0..256`), map through 768-byte LUT, and start async refresh |
| `render_lerp_indexed_async(LedStrip, Offset, Prev, Curr, Alpha, Lut)` | Like `render_lerp_indexed_async/5` starting at `Offset` |

### Brightness Functions

| Function | Description |
|----------|-------------|
| `set_brightness(LedStrip, Brightness)` | Set global brightness (0-255) |
| `get_brightness(LedStrip)` | Get current brightness setting |

### Options

| Key | Type | Default | Description |
|-----|------|---------|-------------|
| `led_type` | `rgb \| rgbw` | `rgb` | LED strip type |
| `led_model` | `ws2812 \| sk6812 \| ws2811 \| ws2816` | `ws2812` | LED chip timing model |
| `color_order` | `default \| grb \| rgb \| grbw \| rgbw` | `default` | Color component order. `default` is GRB, or GRBW for RGBW strips. `grb`/`rgb` require `led_type => rgb`; `grbw`/`rgbw` require `led_type => rgbw`. |
| `invert_out` | `boolean()` | `false` | Invert the output signal |
| `dither` | `boolean()` | `false` | Enable 4-frame ordered temporal dithering when scaling global brightness |
| `timeout` | `non_neg_integer()` | `100` | Legacy timeout option (ignored by ESP-IDF 5.x) |

## Documentation

* [Programmer's Guide](markdown/led_strip.md) - Detailed usage guide
* [LED Strip Example Program](examples/led_strip_example/README.md) - Complete example application

## Building

For instructions on building AtomVM with this component, see the [AtomVM Build Instructions](https://doc.atomvm.net/build-instructions.html).

## License

Apache License 2.0
