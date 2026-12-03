%%
%% Copyright (c) 2021 dushin.net
%% All rights reserved.
%%
%% Licensed under the Apache License, Version 2.0 (the "License");
%% you may not use this file except in compliance with the License.
%% You may obtain a copy of the License at
%%
%%     http://www.apache.org/licenses/LICENSE-2.0
%%
%% Unless required by applicable law or agreed to in writing, software
%% distributed under the License is distributed on an "AS IS" BASIS,
%% WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
%% See the License for the specific language governing permissions and
%% limitations under the License.
%%
%%-----------------------------------------------------------------------------
%% @doc WS2812/SK6812 LED Strip support.
%%
%% Use this module to drive a strip of WS2812 or SK6812 LED strips.
%%
%% Each LED in a strip is individually addressable and can be configured in
%% 24-bit color (RGB) or 32-bit color (RGBW for SK6812), using either a
%% Red-Green-Blue (RGB/RGBW) or Hue-Saturation-Value (HSV) color space.
%%
%% Handles returned by {@link start/2} and {@link start/3} are opaque NIF
%% resources backed by a C-level mutex — calls invoke the NIF directly with
%% no intermediate `gen_server` process overhead, while remaining safe to share
%% across processes. Unreferenced handles are cleaned up automatically on GC;
%% call {@link stop/1} to release hardware resources immediately.
%%
%% Global brightness control is supported (0-255); see {@link set_brightness/2}.
%%
%% Options:
%% <ul>
%%   <li>`led_type' - `rgb' (default) or `rgbw' for SK6812 RGBW strips</li>
%%   <li>`led_model' - `ws2812' (default), `sk6812', `ws2811', or `ws2816'</li>
%%   <li>`color_order' - `default' (default), `grb', `rgb', `grbw', or `rgbw';
%%       the `grbw'/`rgbw' orders require `led_type' = `rgbw'</li>
%%   <li>`invert_out' - `true' to invert the output signal (default `false')</li>
%%   <li>`dither' - `true' to enable 4-frame temporal dithering when scaling
%%       global brightness (default `false')</li>
%%   <li>`timeout' - Legacy refresh timeout option in ms (default 100, ignored
%%       by ESP-IDF 5.x)</li>
%%   <li>`channel' - Legacy RMT channel option (ignored with ESP-IDF >= 5.2)</li>
%% </ul>
%% @end
%%-----------------------------------------------------------------------------
-module(led_strip).

-export([
    start/2, start/3, stop/1, clear/1,
    set_pixel_rgb/5, set_pixel_rgbw/6, set_pixel_hsv/5, set_pixel_hsvw/6,
    refresh/1, refresh_async/1, refresh_async_done/1,
    switch_gpio/2, switch_gpio/3,
    set_brightness/2, get_brightness/1,
    fill_rgb/4, fill_rgbw/5, fill_hsv/4, fill_hsvw/5,
    fill_rgb_async/4, fill_rgbw_async/5, fill_hsv_async/4, fill_hsvw_async/5,
    set_pixels_rgb/2, set_pixels_rgb/3, set_pixels_rgbw/2, set_pixels_rgbw/3,
    render_rgb/2, render_rgb/3, render_rgbw/2, render_rgbw/3,
    render_rgb_async/2, render_rgb_async/3, render_rgbw_async/2, render_rgbw_async/3,
    render_indexed/3, render_indexed/4, render_indexed_async/3, render_indexed_async/4,
    render_lerp_indexed/5, render_lerp_indexed/6,
    render_lerp_indexed_async/5, render_lerp_indexed_async/6
]).
-export([
    nif_init/8, nif_tini/1, nif_clear/1,
    nif_refresh/1, nif_refresh_async/1, nif_refresh_async_done/1,
    nif_switch_gpio/3,
    nif_set_pixel_rgb/5, nif_set_pixel_rgbw/6, nif_set_pixel_hsv/5, nif_set_pixel_hsvw/6,
    nif_set_brightness/2, nif_get_brightness/1,
    nif_fill_rgb/4, nif_fill_rgbw/5, nif_fill_hsv/4, nif_fill_hsvw/5,
    nif_fill_rgb_async/4, nif_fill_rgbw_async/5, nif_fill_hsv_async/4, nif_fill_hsvw_async/5,
    nif_set_pixels_rgb/3, nif_set_pixels_rgbw/3,
    nif_render_rgb/3, nif_render_rgbw/3,
    nif_render_rgb_async/3, nif_render_rgbw_async/3,
    nif_render_indexed/4, nif_render_indexed_async/4,
    nif_render_lerp_indexed/6, nif_render_lerp_indexed_async/6
]). %% internal nif APIs

-opaque led_strip() :: reference().
-type pin() :: non_neg_integer().
-type options() :: map() | proplists:proplist().
-type channel() :: channel_0 | channel_1 | channel_2 | channel_3.
-type led_type() :: rgb | rgbw.
-type led_model() :: ws2812 | sk6812 | ws2811 | ws2816.
-type color_order() :: default | grb | rgb | grbw | rgbw.

-export_type([led_strip/0, channel/0, led_type/0, led_model/0, color_order/0]).

-type color() :: 0..255.
-type brightness() :: 0..255.
-type hue() :: 0..359.
-type saturation() :: 0..100.
-type value() :: 0..100.
-type alpha() :: 0..256.
-type rgb_color() :: {color(), color(), color()}.
-type rgbw_color() :: {color(), color(), color(), color()}.

-define(DEFAULT_OPTIONS, #{
    timeout => 100,
    channel => channel_0,
    led_type => rgb,
    led_model => ws2812,
    color_order => default,
    invert_out => false,
    dither => false
}).

%%-----------------------------------------------------------------------------
%% @param   Pin     pin connected to LED strip.
%% @returns {ok, LedStrip} | {error, Reason}
%% @doc     Start an LED strip driver.
%% @end
%%-----------------------------------------------------------------------------
-spec start(Pin::pin(), NumPixels::pos_integer()) -> {ok, led_strip()} | {error, Reason::term()}.
start(Pin, NumPixels) ->
    start(Pin, NumPixels, maps:new()).

%%-----------------------------------------------------------------------------
%% @param   Pin         pin connected to LED strip
%% @param   NumPixels   number of LEDs in the strip
%% @param   Options     extra options
%% @returns {ok, LedStrip} | {error, Reason}
%% @doc     Start an LED strip driver.
%%
%% Returns an opaque NIF resource handle. Calls on this handle invoke the C NIF
%% directly without an intermediate `gen_server' process.
%% @end
%%-----------------------------------------------------------------------------
-spec start(Pin::pin(), NumPixels::pos_integer(), Options::options()) -> {ok, led_strip()} | {error, Reason::term()}.
start(Pin, NumPixels, Options) when is_integer(Pin), Pin >= 0, is_integer(NumPixels), NumPixels > 0 ->
    NormalizedOpts = normalize_options(Options),
    MergedOpts = validate_options(maps:merge(?DEFAULT_OPTIONS, NormalizedOpts)),
    ?MODULE:nif_init(
        Pin,
        NumPixels,
        maps:get(channel, MergedOpts),
        maps:get(led_type, MergedOpts),
        maps:get(led_model, MergedOpts),
        maps:get(color_order, MergedOpts),
        maps:get(invert_out, MergedOpts),
        maps:get(dither, MergedOpts)
    );
start(_Pin, _NumPixels, _Options) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @returns ok | {error, Reason}
%% @doc     Stop the specified LED strip driver and release hardware resources.
%%
%% Safe to call more than once. Any subsequent operations on the stopped handle
%% return `{error, invalid_state}'.
%% @end
%%-----------------------------------------------------------------------------
-spec stop(LedStrip::led_strip()) -> ok | {error, Reason::term()}.
stop(LedStrip) when is_reference(LedStrip) ->
    ?MODULE:nif_tini(LedStrip);
stop(_LedStrip) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Clear the LED strip (turn all pixels off).
%% @end
%%-----------------------------------------------------------------------------
-spec clear(LedStrip::led_strip()) -> ok | {error, Reason::term()}.
clear(LedStrip) when is_reference(LedStrip) ->
    ?MODULE:nif_clear(LedStrip);
clear(_LedStrip) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Refresh the LED strip synchronously.
%% @end
%%-----------------------------------------------------------------------------
-spec refresh(LedStrip::led_strip()) -> ok | {error, Reason::term()}.
refresh(LedStrip) when is_reference(LedStrip) ->
    ?MODULE:nif_refresh(LedStrip);
refresh(_LedStrip) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Start an asynchronous refresh of the LED strip.
%%
%% Returns as soon as the DMA transmission has been queued. If a previous async
%% transfer is still in flight, waits for it to complete first. Callers may
%% call {@link refresh_async_done/1} explicitly or simply invoke the next
%% mutating/render call, which automatically awaits any in-flight transfer.
%%
%% Returns `{error, not_supported}' if the selected backend does not support
%% asynchronous refresh.
%% @end
%%-----------------------------------------------------------------------------
-spec refresh_async(LedStrip::led_strip()) -> ok | {error, Reason::term()}.
refresh_async(LedStrip) when is_reference(LedStrip) ->
    ?MODULE:nif_refresh_async(LedStrip);
refresh_async(_LedStrip) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Wait for an in-flight asynchronous refresh to complete.
%%
%% Returns `{error, invalid_state}' if no async refresh is currently in flight.
%% @end
%%-----------------------------------------------------------------------------
-spec refresh_async_done(LedStrip::led_strip()) -> ok | {error, Reason::term()}.
refresh_async_done(LedStrip) when is_reference(LedStrip) ->
    ?MODULE:nif_refresh_async_done(LedStrip);
refresh_async_done(_LedStrip) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Switch the LED strip to a different GPIO pin (RMT backend only).
%% @end
%%-----------------------------------------------------------------------------
-spec switch_gpio(LedStrip::led_strip(), NewPin::pin()) -> ok | {error, Reason::term()}.
switch_gpio(LedStrip, NewPin) ->
    switch_gpio(LedStrip, NewPin, false).

%%-----------------------------------------------------------------------------
%% @doc     Switch the LED strip to a different GPIO pin (RMT backend only).
%% @end
%%-----------------------------------------------------------------------------
-spec switch_gpio(LedStrip::led_strip(), NewPin::pin(), InvertOutput::boolean()) -> ok | {error, Reason::term()}.
switch_gpio(LedStrip, NewPin, InvertOutput) when is_reference(LedStrip), is_integer(NewPin), NewPin >= 0, is_boolean(InvertOutput) ->
    ?MODULE:nif_switch_gpio(LedStrip, NewPin, InvertOutput);
switch_gpio(_LedStrip, _NewPin, _InvertOutput) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Set a pixel value in the RGB color space.
%% @end
%%-----------------------------------------------------------------------------
-spec set_pixel_rgb(LedStrip::led_strip(), I::non_neg_integer(), R::color(), G::color(), B::color()) -> ok | {error, Reason::term()}.
set_pixel_rgb(LedStrip, I, R, G, B) when is_reference(LedStrip), is_integer(I), I >= 0, 0 =< R, R =< 255, 0 =< G, G =< 255, 0 =< B, B =< 255 ->
    ?MODULE:nif_set_pixel_rgb(LedStrip, I, R, G, B);
set_pixel_rgb(_LedStrip, _I, _R, _G, _B) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Set a pixel value in the RGBW color space (for SK6812 RGBW strips).
%% @end
%%-----------------------------------------------------------------------------
-spec set_pixel_rgbw(LedStrip::led_strip(), I::non_neg_integer(), R::color(), G::color(), B::color(), W::color()) -> ok | {error, Reason::term()}.
set_pixel_rgbw(LedStrip, I, R, G, B, W) when is_reference(LedStrip), is_integer(I), I >= 0, 0 =< R, R =< 255, 0 =< G, G =< 255, 0 =< B, B =< 255, 0 =< W, W =< 255 ->
    ?MODULE:nif_set_pixel_rgbw(LedStrip, I, R, G, B, W);
set_pixel_rgbw(_LedStrip, _I, _R, _G, _B, _W) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Set a pixel value in the HSV color space.
%% @end
%%-----------------------------------------------------------------------------
-spec set_pixel_hsv(LedStrip::led_strip(), I::non_neg_integer(), H::hue(), S::saturation(), V::value()) -> ok | {error, Reason::term()}.
set_pixel_hsv(LedStrip, I, H, S, V) when is_reference(LedStrip), is_integer(I), I >= 0, 0 =< H, H < 360, 0 =< S, S =< 100, 0 =< V, V =< 100 ->
    ?MODULE:nif_set_pixel_hsv(LedStrip, I, H, S, V);
set_pixel_hsv(_LedStrip, _I, _H, _S, _V) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Set a pixel value in the HSVW color space (for SK6812 RGBW strips).
%% @end
%%-----------------------------------------------------------------------------
-spec set_pixel_hsvw(LedStrip::led_strip(), I::non_neg_integer(), H::hue(), S::saturation(), V::value(), W::color()) -> ok | {error, Reason::term()}.
set_pixel_hsvw(LedStrip, I, H, S, V, W) when is_reference(LedStrip), is_integer(I), I >= 0, 0 =< H, H < 360, 0 =< S, S =< 100, 0 =< V, V =< 100, 0 =< W, W =< 255 ->
    ?MODULE:nif_set_pixel_hsvw(LedStrip, I, H, S, V, W);
set_pixel_hsvw(_LedStrip, _I, _H, _S, _V, _W) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Set global brightness for the strip (`0..255').
%% @end
%%-----------------------------------------------------------------------------
-spec set_brightness(LedStrip::led_strip(), Brightness::brightness()) -> ok | {error, Reason::term()}.
set_brightness(LedStrip, Brightness) when is_reference(LedStrip), 0 =< Brightness, Brightness =< 255 ->
    ?MODULE:nif_set_brightness(LedStrip, Brightness);
set_brightness(_LedStrip, _Brightness) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Get current global brightness for the strip (`0..255').
%% @end
%%-----------------------------------------------------------------------------
-spec get_brightness(LedStrip::led_strip()) -> brightness() | {error, Reason::term()}.
get_brightness(LedStrip) when is_reference(LedStrip) ->
    ?MODULE:nif_get_brightness(LedStrip);
get_brightness(_LedStrip) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Fill entire strip with a single RGB color (call `refresh/1' to display).
%% @end
%%-----------------------------------------------------------------------------
-spec fill_rgb(LedStrip::led_strip(), R::color(), G::color(), B::color()) -> ok | {error, Reason::term()}.
fill_rgb(LedStrip, R, G, B) when is_reference(LedStrip), 0 =< R, R =< 255, 0 =< G, G =< 255, 0 =< B, B =< 255 ->
    ?MODULE:nif_fill_rgb(LedStrip, R, G, B);
fill_rgb(_LedStrip, _R, _G, _B) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Fill entire strip with a single RGB color and start an async refresh.
%% @end
%%-----------------------------------------------------------------------------
-spec fill_rgb_async(LedStrip::led_strip(), R::color(), G::color(), B::color()) -> ok | {error, Reason::term()}.
fill_rgb_async(LedStrip, R, G, B) when is_reference(LedStrip), 0 =< R, R =< 255, 0 =< G, G =< 255, 0 =< B, B =< 255 ->
    ?MODULE:nif_fill_rgb_async(LedStrip, R, G, B);
fill_rgb_async(_LedStrip, _R, _G, _B) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Fill entire strip with a single RGBW color (SK6812 RGBW strips).
%% @end
%%-----------------------------------------------------------------------------
-spec fill_rgbw(LedStrip::led_strip(), R::color(), G::color(), B::color(), W::color()) -> ok | {error, Reason::term()}.
fill_rgbw(LedStrip, R, G, B, W) when is_reference(LedStrip), 0 =< R, R =< 255, 0 =< G, G =< 255, 0 =< B, B =< 255, 0 =< W, W =< 255 ->
    ?MODULE:nif_fill_rgbw(LedStrip, R, G, B, W);
fill_rgbw(_LedStrip, _R, _G, _B, _W) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Fill entire strip with a single RGBW color and start an async refresh.
%% @end
%%-----------------------------------------------------------------------------
-spec fill_rgbw_async(LedStrip::led_strip(), R::color(), G::color(), B::color(), W::color()) -> ok | {error, Reason::term()}.
fill_rgbw_async(LedStrip, R, G, B, W) when is_reference(LedStrip), 0 =< R, R =< 255, 0 =< G, G =< 255, 0 =< B, B =< 255, 0 =< W, W =< 255 ->
    ?MODULE:nif_fill_rgbw_async(LedStrip, R, G, B, W);
fill_rgbw_async(_LedStrip, _R, _G, _B, _W) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Fill entire strip with a single HSV color (call `refresh/1' to display).
%% @end
%%-----------------------------------------------------------------------------
-spec fill_hsv(LedStrip::led_strip(), H::hue(), S::saturation(), V::value()) -> ok | {error, Reason::term()}.
fill_hsv(LedStrip, H, S, V) when is_reference(LedStrip), 0 =< H, H < 360, 0 =< S, S =< 100, 0 =< V, V =< 100 ->
    ?MODULE:nif_fill_hsv(LedStrip, H, S, V);
fill_hsv(_LedStrip, _H, _S, _V) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Fill entire strip with a single HSV color and start an async refresh.
%% @end
%%-----------------------------------------------------------------------------
-spec fill_hsv_async(LedStrip::led_strip(), H::hue(), S::saturation(), V::value()) -> ok | {error, Reason::term()}.
fill_hsv_async(LedStrip, H, S, V) when is_reference(LedStrip), 0 =< H, H < 360, 0 =< S, S =< 100, 0 =< V, V =< 100 ->
    ?MODULE:nif_fill_hsv_async(LedStrip, H, S, V);
fill_hsv_async(_LedStrip, _H, _S, _V) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Fill entire strip with a single HSVW color (SK6812 RGBW strips).
%% @end
%%-----------------------------------------------------------------------------
-spec fill_hsvw(LedStrip::led_strip(), H::hue(), S::saturation(), V::value(), W::color()) -> ok | {error, Reason::term()}.
fill_hsvw(LedStrip, H, S, V, W) when is_reference(LedStrip), 0 =< H, H < 360, 0 =< S, S =< 100, 0 =< V, V =< 100, 0 =< W, W =< 255 ->
    ?MODULE:nif_fill_hsvw(LedStrip, H, S, V, W);
fill_hsvw(_LedStrip, _H, _S, _V, _W) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Fill entire strip with a single HSVW color and start an async refresh.
%% @end
%%-----------------------------------------------------------------------------
-spec fill_hsvw_async(LedStrip::led_strip(), H::hue(), S::saturation(), V::value(), W::color()) -> ok | {error, Reason::term()}.
fill_hsvw_async(LedStrip, H, S, V, W) when is_reference(LedStrip), 0 =< H, H < 360, 0 =< S, S =< 100, 0 =< V, V =< 100, 0 =< W, W =< 255 ->
    ?MODULE:nif_fill_hsvw_async(LedStrip, H, S, V, W);
fill_hsvw_async(_LedStrip, _H, _S, _V, _W) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Set multiple pixels from a list of `{R, G, B}' tuples.
%% @end
%%-----------------------------------------------------------------------------
-spec set_pixels_rgb(LedStrip::led_strip(), Colors::[rgb_color()]) -> ok | {error, Reason::term()}.
set_pixels_rgb(LedStrip, Colors) ->
    set_pixels_rgb(LedStrip, 0, Colors).

-spec set_pixels_rgb(LedStrip::led_strip(), Offset::non_neg_integer(), Colors::[rgb_color()]) -> ok | {error, Reason::term()}.
set_pixels_rgb(LedStrip, Offset, Colors) when is_reference(LedStrip), is_integer(Offset), Offset >= 0, is_list(Colors) ->
    ?MODULE:nif_set_pixels_rgb(LedStrip, Offset, Colors);
set_pixels_rgb(_LedStrip, _Offset, _Colors) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Set multiple pixels from a list of `{R, G, B, W}' tuples (SK6812).
%% @end
%%-----------------------------------------------------------------------------
-spec set_pixels_rgbw(LedStrip::led_strip(), Colors::[rgbw_color()]) -> ok | {error, Reason::term()}.
set_pixels_rgbw(LedStrip, Colors) ->
    set_pixels_rgbw(LedStrip, 0, Colors).

-spec set_pixels_rgbw(LedStrip::led_strip(), Offset::non_neg_integer(), Colors::[rgbw_color()]) -> ok | {error, Reason::term()}.
set_pixels_rgbw(LedStrip, Offset, Colors) when is_reference(LedStrip), is_integer(Offset), Offset >= 0, is_list(Colors) ->
    ?MODULE:nif_set_pixels_rgbw(LedStrip, Offset, Colors);
set_pixels_rgbw(_LedStrip, _Offset, _Colors) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Set pixels from a packed RGB binary (`<<R,G,B,...>>') and refresh.
%% @end
%%-----------------------------------------------------------------------------
-spec render_rgb(LedStrip::led_strip(), Binary::binary()) -> ok | {error, Reason::term()}.
render_rgb(LedStrip, Binary) ->
    render_rgb(LedStrip, 0, Binary).

-spec render_rgb(LedStrip::led_strip(), Offset::non_neg_integer(), Binary::binary()) -> ok | {error, Reason::term()}.
render_rgb(LedStrip, Offset, Binary) when is_reference(LedStrip), is_integer(Offset), Offset >= 0, is_binary(Binary) ->
    ?MODULE:nif_render_rgb(LedStrip, Offset, Binary);
render_rgb(_LedStrip, _Offset, _Binary) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Set pixels from a packed RGBW binary (`<<R,G,B,W,...>>') and refresh.
%% @end
%%-----------------------------------------------------------------------------
-spec render_rgbw(LedStrip::led_strip(), Binary::binary()) -> ok | {error, Reason::term()}.
render_rgbw(LedStrip, Binary) ->
    render_rgbw(LedStrip, 0, Binary).

-spec render_rgbw(LedStrip::led_strip(), Offset::non_neg_integer(), Binary::binary()) -> ok | {error, Reason::term()}.
render_rgbw(LedStrip, Offset, Binary) when is_reference(LedStrip), is_integer(Offset), Offset >= 0, is_binary(Binary) ->
    ?MODULE:nif_render_rgbw(LedStrip, Offset, Binary);
render_rgbw(_LedStrip, _Offset, _Binary) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Set pixels from a packed RGB binary and start an async refresh.
%%
%% Automatically awaits any previous in-flight async transfer before updating
%% the pixel buffer, so animation loops can call `render_rgb_async/2' once per
%% frame without a separate `refresh_async_done/1' call.
%% @end
%%-----------------------------------------------------------------------------
-spec render_rgb_async(LedStrip::led_strip(), Binary::binary()) -> ok | {error, Reason::term()}.
render_rgb_async(LedStrip, Binary) ->
    render_rgb_async(LedStrip, 0, Binary).

-spec render_rgb_async(LedStrip::led_strip(), Offset::non_neg_integer(), Binary::binary()) -> ok | {error, Reason::term()}.
render_rgb_async(LedStrip, Offset, Binary) when is_reference(LedStrip), is_integer(Offset), Offset >= 0, is_binary(Binary) ->
    ?MODULE:nif_render_rgb_async(LedStrip, Offset, Binary);
render_rgb_async(_LedStrip, _Offset, _Binary) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Set pixels from a packed RGBW binary and start an async refresh.
%% @end
%%-----------------------------------------------------------------------------
-spec render_rgbw_async(LedStrip::led_strip(), Binary::binary()) -> ok | {error, Reason::term()}.
render_rgbw_async(LedStrip, Binary) ->
    render_rgbw_async(LedStrip, 0, Binary).

-spec render_rgbw_async(LedStrip::led_strip(), Offset::non_neg_integer(), Binary::binary()) -> ok | {error, Reason::term()}.
render_rgbw_async(LedStrip, Offset, Binary) when is_reference(LedStrip), is_integer(Offset), Offset >= 0, is_binary(Binary) ->
    ?MODULE:nif_render_rgbw_async(LedStrip, Offset, Binary);
render_rgbw_async(_LedStrip, _Offset, _Binary) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Map 8-bit palette indices through a 768-byte (256 x RGB) LUT and refresh.
%% @end
%%-----------------------------------------------------------------------------
-spec render_indexed(LedStrip::led_strip(), Indices::binary(), Lut::binary()) -> ok | {error, Reason::term()}.
render_indexed(LedStrip, Indices, Lut) ->
    render_indexed(LedStrip, 0, Indices, Lut).

-spec render_indexed(LedStrip::led_strip(), Offset::non_neg_integer(), Indices::binary(), Lut::binary()) -> ok | {error, Reason::term()}.
render_indexed(LedStrip, Offset, Indices, Lut)
    when is_reference(LedStrip), is_integer(Offset), Offset >= 0,
         is_binary(Indices), is_binary(Lut), byte_size(Lut) =:= 768 ->
    ?MODULE:nif_render_indexed(LedStrip, Offset, Indices, Lut);
render_indexed(_LedStrip, _Offset, _Indices, _Lut) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Map 8-bit palette indices through a 768-byte (256 x RGB) LUT and
%%          start an async refresh.
%% @end
%%-----------------------------------------------------------------------------
-spec render_indexed_async(LedStrip::led_strip(), Indices::binary(), Lut::binary()) -> ok | {error, Reason::term()}.
render_indexed_async(LedStrip, Indices, Lut) ->
    render_indexed_async(LedStrip, 0, Indices, Lut).

-spec render_indexed_async(LedStrip::led_strip(), Offset::non_neg_integer(), Indices::binary(), Lut::binary()) -> ok | {error, Reason::term()}.
render_indexed_async(LedStrip, Offset, Indices, Lut)
    when is_reference(LedStrip), is_integer(Offset), Offset >= 0,
         is_binary(Indices), is_binary(Lut), byte_size(Lut) =:= 768 ->
    ?MODULE:nif_render_indexed_async(LedStrip, Offset, Indices, Lut);
render_indexed_async(_LedStrip, _Offset, _Indices, _Lut) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Linearly interpolate two 8-bit index buffers (`Prev' and `Curr')
%%          with blend factor `Alpha' (`0..256'), map through a 768-byte RGB
%%          LUT, and refresh synchronously.
%%
%% Each pixel index is computed as `(prev * (256 - Alpha) + curr * Alpha) bsr 8'.
%% @end
%%-----------------------------------------------------------------------------
-spec render_lerp_indexed(LedStrip::led_strip(), Prev::binary(), Curr::binary(), Alpha::alpha(), Lut::binary()) -> ok | {error, Reason::term()}.
render_lerp_indexed(LedStrip, Prev, Curr, Alpha, Lut) ->
    render_lerp_indexed(LedStrip, 0, Prev, Curr, Alpha, Lut).

-spec render_lerp_indexed(LedStrip::led_strip(), Offset::non_neg_integer(), Prev::binary(), Curr::binary(), Alpha::alpha(), Lut::binary()) -> ok | {error, Reason::term()}.
render_lerp_indexed(LedStrip, Offset, Prev, Curr, Alpha, Lut)
    when is_reference(LedStrip), is_integer(Offset), Offset >= 0,
         is_binary(Prev), is_binary(Curr), byte_size(Prev) =:= byte_size(Curr),
         is_integer(Alpha), Alpha >= 0, Alpha =< 256,
         is_binary(Lut), byte_size(Lut) =:= 768 ->
    ?MODULE:nif_render_lerp_indexed(LedStrip, Offset, Prev, Curr, Alpha, Lut);
render_lerp_indexed(_LedStrip, _Offset, _Prev, _Curr, _Alpha, _Lut) ->
    throw(badarg).

%%-----------------------------------------------------------------------------
%% @doc     Linearly interpolate two 8-bit index buffers (`Prev' and `Curr')
%%          with blend factor `Alpha' (`0..256'), map through a 768-byte RGB
%%          LUT, and start an async refresh.
%% @end
%%-----------------------------------------------------------------------------
-spec render_lerp_indexed_async(LedStrip::led_strip(), Prev::binary(), Curr::binary(), Alpha::alpha(), Lut::binary()) -> ok | {error, Reason::term()}.
render_lerp_indexed_async(LedStrip, Prev, Curr, Alpha, Lut) ->
    render_lerp_indexed_async(LedStrip, 0, Prev, Curr, Alpha, Lut).

-spec render_lerp_indexed_async(LedStrip::led_strip(), Offset::non_neg_integer(), Prev::binary(), Curr::binary(), Alpha::alpha(), Lut::binary()) -> ok | {error, Reason::term()}.
render_lerp_indexed_async(LedStrip, Offset, Prev, Curr, Alpha, Lut)
    when is_reference(LedStrip), is_integer(Offset), Offset >= 0,
         is_binary(Prev), is_binary(Curr), byte_size(Prev) =:= byte_size(Curr),
         is_integer(Alpha), Alpha >= 0, Alpha =< 256,
         is_binary(Lut), byte_size(Lut) =:= 768 ->
    ?MODULE:nif_render_lerp_indexed_async(LedStrip, Offset, Prev, Curr, Alpha, Lut);
render_lerp_indexed_async(_LedStrip, _Offset, _Prev, _Curr, _Alpha, _Lut) ->
    throw(badarg).

%%
%% internal operations
%%

%% @private
normalize_options(Options) when is_map(Options) ->
    Options;
normalize_options(Options) when is_list(Options) ->
    maps:from_list(Options);
normalize_options(_) ->
    throw(badarg).

%% @private
validate_options(Options) ->
    LedType = maps:get(led_type, Options, undefined),
    ColorOrder = maps:get(color_order, Options, undefined),
    validate_timeout_option(maps:get(timeout, Options, undefined)),
    validate_channel_option(maps:get(channel, Options, undefined)),
    validate_led_type_option(LedType),
    validate_led_model_option(maps:get(led_model, Options, undefined)),
    validate_color_order_option(ColorOrder, LedType),
    validate_boolean_option(maps:get(invert_out, Options, undefined)),
    validate_boolean_option(maps:get(dither, Options, undefined)),
    Options.

%% @private
validate_timeout_option(Timeout) when is_integer(Timeout), 0 =< Timeout -> ok;
validate_timeout_option(_Timeout) -> throw(badarg).

%% @private
validate_channel_option(channel_0) -> ok;
validate_channel_option(channel_1) -> ok;
validate_channel_option(channel_2) -> ok;
validate_channel_option(channel_3) -> ok;
validate_channel_option(_Channel) -> throw(badarg).

%% @private
validate_led_type_option(rgb) -> ok;
validate_led_type_option(rgbw) -> ok;
validate_led_type_option(_LedType) -> throw(badarg).

%% @private
validate_led_model_option(ws2812) -> ok;
validate_led_model_option(sk6812) -> ok;
validate_led_model_option(ws2811) -> ok;
validate_led_model_option(ws2816) -> ok;
validate_led_model_option(_LedModel) -> throw(badarg).

%% @private
validate_color_order_option(default, _LedType) -> ok;
validate_color_order_option(grb, rgb) -> ok;
validate_color_order_option(rgb, rgb) -> ok;
validate_color_order_option(grbw, rgbw) -> ok;
validate_color_order_option(rgbw, rgbw) -> ok;
validate_color_order_option(_ColorOrder, _LedType) -> throw(badarg).

%% @private
validate_boolean_option(Val) when is_boolean(Val) -> ok;
validate_boolean_option(_Val) -> throw(badarg).

%%
%% Nifs
%%

%% @hidden
nif_init(_Pin, _NumPixels, _Channel, _LedType, _LedModel, _ColorOrder, _InvertOut, _Dither) ->
    throw(nif_error).

%% @hidden
nif_tini(_Handle) ->
    throw(nif_error).

%% @hidden
nif_clear(_Handle) ->
    throw(nif_error).

%% @hidden
nif_refresh(_Handle) ->
    throw(nif_error).

%% @hidden
nif_refresh_async(_Handle) ->
    throw(nif_error).

%% @hidden
nif_refresh_async_done(_Handle) ->
    throw(nif_error).

%% @hidden
nif_switch_gpio(_Handle, _NewPin, _InvertOutput) ->
    throw(nif_error).

%% @hidden
nif_set_pixel_rgb(_Handle, _Index, _Red, _Green, _Blue) ->
    throw(nif_error).

%% @hidden
nif_set_pixel_rgbw(_Handle, _Index, _Red, _Green, _Blue, _White) ->
    throw(nif_error).

%% @hidden
nif_set_pixel_hsv(_Handle, _Index, _Hue, _Saturation, _Value) ->
    throw(nif_error).

%% @hidden
nif_set_pixel_hsvw(_Handle, _Index, _Hue, _Saturation, _Value, _White) ->
    throw(nif_error).

%% @hidden
nif_set_brightness(_Handle, _Brightness) ->
    throw(nif_error).

%% @hidden
nif_get_brightness(_Handle) ->
    throw(nif_error).

%% @hidden
nif_fill_rgb(_Handle, _Red, _Green, _Blue) ->
    throw(nif_error).

%% @hidden
nif_fill_rgbw(_Handle, _Red, _Green, _Blue, _White) ->
    throw(nif_error).

%% @hidden
nif_fill_hsv(_Handle, _Hue, _Saturation, _Value) ->
    throw(nif_error).

%% @hidden
nif_fill_hsvw(_Handle, _Hue, _Saturation, _Value, _White) ->
    throw(nif_error).

%% @hidden
nif_fill_rgb_async(_Handle, _Red, _Green, _Blue) ->
    throw(nif_error).

%% @hidden
nif_fill_rgbw_async(_Handle, _Red, _Green, _Blue, _White) ->
    throw(nif_error).

%% @hidden
nif_fill_hsv_async(_Handle, _Hue, _Saturation, _Value) ->
    throw(nif_error).

%% @hidden
nif_fill_hsvw_async(_Handle, _Hue, _Saturation, _Value, _White) ->
    throw(nif_error).

%% @hidden
nif_set_pixels_rgb(_Handle, _Offset, _Colors) ->
    throw(nif_error).

%% @hidden
nif_set_pixels_rgbw(_Handle, _Offset, _Colors) ->
    throw(nif_error).

%% @hidden
nif_render_rgb(_Handle, _Offset, _Binary) ->
    throw(nif_error).

%% @hidden
nif_render_rgbw(_Handle, _Offset, _Binary) ->
    throw(nif_error).

%% @hidden
nif_render_rgb_async(_Handle, _Offset, _Binary) ->
    throw(nif_error).

%% @hidden
nif_render_rgbw_async(_Handle, _Offset, _Binary) ->
    throw(nif_error).

%% @hidden
nif_render_indexed(_Handle, _Offset, _Indices, _Lut) ->
    throw(nif_error).

%% @hidden
nif_render_indexed_async(_Handle, _Offset, _Indices, _Lut) ->
    throw(nif_error).

%% @hidden
nif_render_lerp_indexed(_Handle, _Offset, _Prev, _Curr, _Alpha, _Lut) ->
    throw(nif_error).

%% @hidden
nif_render_lerp_indexed_async(_Handle, _Offset, _Prev, _Curr, _Alpha, _Lut) ->
    throw(nif_error).
