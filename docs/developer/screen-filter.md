# Full-screen filter integration

The final display stage uses the already-composed, opaque VDP2 picture or
software framebuffer, before the Direct2D host UI. It does not change video
RAM, media, saves, material coverage, priority, or internal render scale.

## Routing and configuration

* `screen_filter` accepts `sharp`, `smooth`, or `crt`. The original numeric
  `filter` field (0 clear dots, 1 smooth) is retained: an explicit sharp or
  smooth token selects that scaler, while CRT keeps the saved scaler underneath.
  Both Off choices mean no additional postprocessing. They do not remove the
  display's necessary scaling or change the original one-output-pixel blend.
* The final screen token is interpreted after the numeric keys. A missing or
  unknown token, including the retired `fsr_easu` and `fsr_easu_rcas_weak`, leaves
  postprocessing off and keeps the final numeric `filter` selection. Saving
  normalizes it to sharp or smooth. No migration is required for the 2D or 3D
  material settings (their tokens are independent).
* CRT uses the unchanged display scaler and original floating viewport. Its
  pattern follows the emulated visible row count, not the internal supersampled
  texture height. At one output row per native row or less, or if the optional
  CRT shader is unavailable, it falls back to exactly the saved display scaler.
  CRT provides scanlines only, not tube curvature or afterglow simulation.
* The original viewport and overscan clipping remain authoritative; reporting
  uses the raster sample extents of the unclipped viewport. No fit, internal
  detail reduction, extra FSR dispatch, or resampling is performed here.
* FSR1 EASU and selectable RCAS strengths remain supported by the independent
  2D material route. The shared FSR1 code and upstream AMD MIT notice remain
  necessary for that route. `Fsr1Filter` is not instantiated by `ScreenFilter`.
  See [2D material rendering](material-2d.md).

## Runtime and diagnostics

The native picture menu and in-game menu expose the same three whole-screen
choices. The status reflects the effective last picture, with a waiting status
when paused changes require a fresh composed frame. F12 reads the actual
backbuffer after the display stage and host UI; `--gpu-shots` reads the
pre-display renderer output.

The `screen-filter: selected=... effective=... fallback=sharp|smooth reason=... source=WxH target=WxH viewport=...`
line records route changes, sizes and actual viewport. A reason of 0 indicates
no fallback, 1 unsupported size, and 2 unavailable resources (also defensive
rejection of invalid or retired mode IDs). The display stage does not claim
any EASU or RCAS dispatches.

## Verification

`python -B tests/screen_filter.py` compiles the focused synthetic display test
using the actual product objects. Add `--run` to execute D3D11 hardware tests,
or `--run --warp` for WARP. It checks legacy sharp and smooth against an
independent reference viewport and shader route, including clipping and
fractional/wide canvases; CRT on/off, native scanline pitch and low-size
fallback; retired/invalid mode IDs matching the original scaler;
redraw/rebinding and host-overlay ordering. The explicit, separate shared
FSR service tests also cover source identity/dimensions, no aliasing,
two-stage 2x+2x materials, invalid result clearing and all three RCAS strengths
so removing the screen feature cannot accidentally remove material support.
No game or player data is required.
