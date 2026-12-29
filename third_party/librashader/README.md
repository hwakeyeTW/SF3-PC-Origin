# Fixed optional Slang C API runtime (developer provenance)

- upstream https://github.com/SnowflakePowered/librashader tag librashader-v0.12.1 / 07ac790cdb9826f37cf8e1daf5011f03e3c4daa7
- C header from upstream include/librashader.h, MIT notice embedded. Runtime DLL chosen MPL-2.0 (license text included). D3D11 x64 only, ABI2/API5.
- approved #26 build DLL 7,806,464 bytes SHA256 2989939b157683b1e578ead3753bb59ddc11b626a59be1b0176b888effea715d. Binary staged in separate local QA package, not checked into source tree. System32 d3dcompiler_47 and MSVC runtime required; no new global installation. Full third-party source/notice and VC redistributable deployment verification is an independent release gate. This local source does not authorize distribution.
- Preset CRT-Lottes pinned from libretro/slang-shaders; exact source and author notice plus provenance manifest under shaders/screen/crt-lottes. No arbitrary import or third-party DLL selection.

See SOURCE.txt for the player-facing corresponding source, exact build command and notice index. BUILD-INVENTORY.json is a conservative actual-build inventory, not a linked SBOM; unresolved notice provenance must be independently closed before release.
