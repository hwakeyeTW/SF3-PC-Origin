# Full-screen filter integration

The last stage filters the already-composed, opaque video from GPU VDP2 or the
software framebuffer, before Direct2D host menu/OSD. It does not change video
RAM, media, material alpha/priority, save data, internal resolution, or the
3D/2D choices. `ScreenFilter` owns presentation shaders/resources;
`Fsr1Filter` is the separate RGB-only shared service also usable by a material
cache. The two pinned original AMD FSR1 headers remain byte-identical upstream
LF sources in `third_party/fidelityfx-fsr1`. The package embeds the MIT notices
inside the existing managed `licenses/SF3-PC-Origin.txt` so 1.0.1's exact
updater inventory need not change.

## Routing

* `screen_filter`: 0 = last legacy `filter` (0 sharp dots, 1 smooth); 1 = CRT
  scanlines; 2 = EASU; 3 = EASU + weak RCAS. The original Sharp is the existing
  one-output-pixel blend at fractional scales, not a newly substituted nearest.
* Legacy mode keeps the original `display.hlsl` pixel shader and floating
  viewport calculation. CRT bases its pattern on the emulated native visible
  row count, not the internal render height. Its base is the last legacy scaler;
  at one output row per native row or less it returns exactly to that scaler.
  CRT is scanlines only, not a full tube/curvature/afterglow simulator.
* For EASU, allocate integral output texels for the original floating viewport,
  including its native wide overscan. Clip at the backbuffer exactly like the
  unfiltered view; do not fit the full overscanned texture back into the window.
  Both destination axes must be strictly larger than source and at most twice
  source. The single EASU dispatch directly produces the actual target size;
  RCAS, when selected, executes exactly once at that same size with one stop.
  The final shader loads the filtered texture 1:1. No subsequent scaler or
  hidden sharpening. Other ratios are not claimed; both modes fall back to the
  last legacy scaler with the *original* floating viewport, not an integer
  approximation. Nothing modifies manually selected resolution or Auto detail.
  Auto often already renders at/above the viewport, so an FSR selection may be
  inactive. The saved choice is retained and the OSD distinguishes active vs
  fallback; to obtain FSR magnification, choose a sufficiently lower supported
  detail or larger viewport.
* D3D11 output scratch is reusable on size match; source content generation,
  exact source view and dimensions, target size and mode key the screen result.
  The paused overlay redraw can use that result (zero compute dispatches), while
  a genuinely fresh frame invalidates it. `ClearState` on window resize is safe:
  the final draw rebinds state and the changed target invalidates the result.
  Optional shader/resource creation failure returns to the previous display
  mode, and device-loss handling remains at the existing swapchain path.
* Original black clear and host Direct2D UI remain after/before their original
  boundaries; F12 `grab()` reads the actual final backbuffer, after the host UI,
  not the pre-display `--gpu-shots` output. Existing renderer GPU timing still
  measures the renderer, not the added final-screen compute work.

Logs are emitted at changes of effective selection/ratio, rather than every
frame. `screen-filter: selected=... effective=... fallback=sharp|smooth reason=... source=WxH target=WxH viewport=... EASU=... RCAS=... reused=...`
Reason: 0 none, 1 unsupported dimensions, 2 unavailable resources. EASU/RCAS
counts refer to that draw (zero when reuse or fallback). Actual on-screen
verification uses those logs and the final F12 capture, with an isolated copied
game/settings fixture, never the player's active installation.

## Local production-module acceptance

`py -3 -B tests/screen_filter.py` builds a synthetic no-window test linked
against the actual `build/native/obj/host/fsr1_filter.obj` and
`screen_filter.obj`, not the earlier POC. `--run` explicitly requests a native
D3D11 hardware device; `--warp --run` explicitly selects WARP. Neither mode
launches a game, window, audio, or a visible desktop. Re-run only in an approved
GPU slot. Temporary results under `build/` are excluded from the package.

The test exercises the production objects with numerical RGB patterns, not game
assets. Independently calculated legacy viewport/shader output is compared with
the new route. Supported cases include 1.5×, 2×, noninteger scale and wide
viewport, while 1×, downscale and >2× cases must exactly match the last legacy
scaler. Additional checks cover constant colors, bounds, black bars, CRT row
pitch, source-generation reuse, shared-resource alias rejection and fallback.
This verifies processing but does not replace a real game/window test, driver
compatibility, or visual/performance assessment in the intended environment.

For an actual local game-window test, use a separate test installation with
your own supported media and copies of any test state. Keep the player’s files
out of the test tree. Observe the selected/effective mode, source and destination
dimensions in the log, and the final F12 screenshot. Verify Auto detail bypass
and manual detail activation, changing modes while the menu is paused, and
both settings persistence and legacy scaler fallback. Do not include original
game data or screenshots in the package.
