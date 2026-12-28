# Full-screen filter integration (R1)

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
* For EASU, fit the intended aspect into a centered integral active viewport.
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

2026-12-28: actual hardware test exit 0, NVIDIA GeForce RTX 4080 SUPER, D3D11
feature level 11.1. Tests use original numerical opaque 64x48 RGB patterns
and constant fields, not game assets. Results:

| Source -> active destination | Actual EASU / EASU+RCAS passes |Result|
|---|---|---|
|64x48 -> 64x48|0+0 / 0+0|exact last legacy Sharp/Smooth fallback|
|64x48 -> 48x36|0+0 / 0+0|exact last legacy Sharp/Smooth fallback|
|64x48 -> 96x72|1+0 / 1+1|distinct genuine filter output; exact final copy|
|64x48 -> 128x96|1+0 / 1+1|distinct genuine filter output; exact final copy|
|64x48 -> 89x67|1+0 / 1+1|nonmultiple-of-8 bounds + fractional legacy viewport|
|64x48 -> 149x112|0+0 / 0+0|exact last legacy Sharp/Smooth fallback (>2x)|
|64x36 -> 114x64|1+1|wide viewport, pillarbox, exact final copy|

Independent pre-change display implementation in the test verifies exact
legacy outputs (original product VS/PS). Each active viewport equals direct
shared-service raw GPU output after the real production screen route. Active
paths verify distinct EASU/RCAS output, constant color within one 8-bit value
at edges, equivalent BGRX/RGBA inputs, black borders, a synthetic host overlay
marker unchanged, source-generation invalidation and paused reuse after
ClearState. CRT native24/source48/viewport96 measured red 80,80,70,56 repeating
over four output rows; low-size fallback exactly Smooth; overlay unchanged.
The shared service also rejects wrong source dimensions and feeding its own
borrowed scratch back into itself, clears failed results, and supports a
caller-owned intermediate 2x+2x cascade with opaque result.

The independent C branch full native build (55/55) used the exact provisional
`Config::screen_filter=0` field during local compilation only, and restored
the original config bytes. Planner's separate UI branch supplies this field,
its persisted setting and localized menus. Synthetic harness does not use
that temporary declaration. Package creation and unchanged current
`converter/update.complete` passed with 56 files, including the exact MIT
notice in the existing managed file, and no test files. Build-only candidate
not an approved shipping artifact. Actual game/window/host Direct2D UI,
start-up and resize in the integrated executable, settings reload and other
GPUs are separate acceptance; no FPS or visual quality promise.
