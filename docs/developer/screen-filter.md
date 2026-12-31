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

The native picture menu and in-game menu expose the same three legacy
whole-screen choices, plus the optional Slang preset. The status reflects the effective last picture, with a waiting status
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

## Optional Slang screen preset

The existing clear/soft and native CRT routes remain unchanged. The optional `SlangAdapter` is limited to the pinned, stateless SDR CRT-Lottes profile (one pass; no external include, LUT, history or feedback). `third_party/librashader/README.md` and `shaders/screen/crt-lottes/manifest.json` specify the exact runtime and source. The C header is MIT; the separated DLL is chosen MPL-2.0. No arbitrary preset or DLL import is supported.

A bounded worker verifies the fixed catalog and runtime, prepares a D3D11 chain on a clean deferred context, finishes its command list and hands the newest generation to the render owner. Initialization is submitted before the first trial draw. The active chain and its runtime parameters stay render-owned; stale requests cannot activate. Compilation is not a gameplay pause or restart. Frame calls record on a separate deferred context and preserve the host immediate context state when submitted. The composed SRV is processed into a private integer-sample output before exact pixel copy into the original floating viewport (clipping/overscan, no extra scaling); host D2D UI is drawn afterwards. Existing material filtering, geometry and priority are unaffected. Invalid or excessive requests fall back to the original display route; unsupported or missing DLLs do not block the game. The upstream shared disk cache stays disabled.

The parameter UI uses the effective preset defaults, limits, step and runtime getter/setter. The genuine default and inclusive maximum may be off-grid. Editing is admitted after the current chain has successfully presented a frame. Edits take effect on the existing chain, not by compiling a new chain. The separate versioned `shader-settings.ini` is player-owned; it is neither part of the package nor an updater-managed file. Apply queues a save only after a successful external-filter Present for its unchanged generation and parameter revision; a dedicated bounded writer reports the durable result. Cancel or leaving the preview without applying restores the previous values. A failed or unsupported profile is preserved. Shutdown drains the writer and joins the shader worker before process exit.

For isolated QA, `SF3_TEST_SLANG_TIMING=1` records fresh successful Present times, composed source/client/viewport, generation and external status, and independently delayed screen-stage GPU timestamps. Missing, disjoint, ring-full, and unresolved tail measurements are explicitly labeled and not zero-time results. The first successfully presented external frame is recorded separately with request and Present QPC; steady-state cadence must not exclude the activation boundary from cold-request analysis. CPU draw submission time is not GPU execution time, and the legacy VDP GPU aggregate is not mapped to screen-stage frames.

The managed package includes the fixed DLL, curated preset, MPL and C header MIT notices, corresponding source index, conservative actual-build dependency/notice inventory, and Rust library notice (see third_party/librashader/SOURCE.txt). The inventory is not a linked SBOM; objects in static archives and partial PDB source/module references do not establish complete final linkage. Distribution still requires independent review of unresolved license/notice provenance and clean Windows runtime-dependency verification. The former fixed-inventory updater is not bypassed.

CRT-Lottes uses the optional Microsoft Visual C++ v14 x64 Redistributable (at least 14.44.35207) from the Windows system loader; the official installer is https://aka.ms/vc14/vc_redist.x64.exe. The package neither installs it automatically nor copies System32 DLLs. Only a confirmed missing/old runtime after a validated package/load failure offers the explicit copy-URL action. It does not launch a browser or install anything. Other failures are distinguished where proven; missing or failed runtime loads leave the existing screen filter and game path usable.

With Origin 1.16.0 interpolation, generated fields may use the already active stateless chain but cannot consume a Ready chain, establish its first successful presentation or persist a preview. The presentation record distinguishes genuine source, generated field and real-derived redraw; source epoch/field are retained separately from draw and Present counters. A snapshot load clears interpolation history even when field numbers are consecutive.
