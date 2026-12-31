#pragma once

// Stable 2D material selector IDs. Do not reorder saved/diagnostic values.
// This is not the independent 3D model or whole-screen selector.
namespace material_filter {
enum Mode : int { Original=0, Scale2x=1, Mmpx=2, Easu=3,
                  RcasWeak=4, RcasMedium=5, RcasStrong=6, Count=7 };
constexpr bool active(int mode) { return mode>Original && mode<Count; }
constexpr bool uses_rcas(int mode) { return mode>=RcasWeak && mode<Count; }
constexpr float rcas_stop(int mode) {
    return mode==RcasStrong ? 0.2f : mode==RcasMedium ? 0.5f : 1.0f;
}
// stage_factor refers to the total enlargement AFTER this EASU pass.
// A 4x material has stages 2 and 4, but only the final one sharpens.
constexpr bool sharpen_stage(int mode,int factor,int stage_factor) {
    return uses_rcas(mode) && (factor==2 || factor==4) && stage_factor==factor;
}
}
