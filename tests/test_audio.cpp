// Numerical regression tests; no sound device, disc, WAV, or game program.
// From the project root in the x64 developer prompt:
// cl /nologo /std:c++20 /EHsc /O2 /utf-8 /Iruntime/include /Ithird_party/saturn-recomp/runtime/src/machine /Ithird_party/saturn-recomp/runtime/src/sound /FIcompat.h /Fobuild/ /Febuild/test_audio.exe tests/test_audio.cpp third_party/saturn-recomp/runtime/src/sound/scsp.cpp
// Run each case in its own process (the SCSP mix tails are not machine state).
// build/test_audio.exe limiter|reverse|release|rekey|pending|exts
#include "limiter.h"
#include "sound.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Only the absent machine's interrupt and trace sinks are stubbed.
void sound_irq_changed() {}
void sound_main_irq() {}
void sat_trace(const char*, ...) {}
[[noreturn]] void state_fail(const char*) { std::abort(); }

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); return false; } } while (0)

static bool near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

static bool limiter(float top) {
    Limiter quiet(top), loud(top);
    float l = .25f, r = -.125f;
    for (int i = 0; i < 220; ++i) {
        quiet.run(l, r);
        CHECK(l == 0 && r == 0);
        l = r = 0;
    }
    quiet.run(l, r);
    CHECK(near(l, .25f) && near(r, -.125f) && quiet.least() == 1);

    l = 2.4f; r = -1.2f;
    for (int i = 0; i < 220; ++i) {
        loud.run(l, r);
        CHECK(l == 0 && r == 0);
        l = r = 0;
    }
    loud.run(l, r);
    CHECK(near(l, top) && near(r, -top / 2));
    CHECK(near(loud.least(), top / 2.4f));
    for (int i = 0; i < 44100; ++i) {
        l = r = 0;
        loud.run(l, r);
        CHECK(l == 0 && r == 0);
    }
    l = .25f; r = -.125f;
    for (int i = 0; i < 220; ++i) {
        loud.run(l, r);
        CHECK(l == 0 && r == 0);
        l = r = 0;
    }
    loud.run(l, r);
    CHECK(l > .24f && l <= .25f && near(r, -l / 2));
    std::printf("limiter %.2f: quiet delay, stereo overload and gain recovery OK\n", top);
    return true;
}

static void reg(unsigned off, uint16_t n) { scsp_write(off, n, 2); }
static void marker(unsigned offset, int16_t n) {
    uint16_t u = static_cast<uint16_t>(n);
    g_sound_ram[offset] = static_cast<uint8_t>(u >> 8);
    g_sound_ram[offset + 1] = static_cast<uint8_t>(u);
}
static float mix_scale(float n) { return n * (27.f / 32 / 32768); }

static bool reverse() {
    // A reverse loop at half a sample per tick. At position 4.5, the two
    // bracketing markers must be 7001 and 11000, regardless of direction.
    scsp_reset();
    reg(0x400, 15);                             // master volume at full scale
    const int16_t values[] = {0, 1000, 2000, 3000, 7001, 11000, 0};
    for (unsigned i = 0; i < 7; ++i) marker(2 * i, values[i]);
    reg(4, 2); reg(6, 5);                       // LSA/LEA
    reg(12, 0x100); reg(16, 0x7800);             // SDIR, OCT=-1
    reg(22, 0xe000); reg(0, 0x1840);             // direct level 7, reverse loop, key on
    float out[2];
    for (int i = 0; i < 6; ++i) scsp_sample(0, 0, out);
    CHECK(near(out[0], mix_scale(9000.5f)) && near(out[1], out[0]));
    CHECK(scsp_read(0x640, 2) == 18000);          // integer FM stack (9000 * 2)
    std::puts("SCSP: reverse half-step and integer FM stack OK");
    return true;
}

static void loop(bool direct) {
    scsp_reset();
    reg(0x400, 15);
    marker(0, 12000); marker(2, 12000);
    reg(6, 1); reg(10, 1);                       // LEA, slow release
    reg(12, direct ? 0x100 : 0); reg(22, 0xe000);
    reg(0, 0x1820);                             // loop and key on
}

static bool release() {
    loop(false);                               // let go during the linear attack
    float before[2], after[2];
    scsp_sample(0, 0, before);
    CHECK(before[0] > 0 && near(before[0], before[1]));
    reg(0, 0x1020);                             // key off (leave attack)
    scsp_sample(0, 0, after);
    CHECK((scsp_read(0x408, 2) >> 5 & 3) == 3); // release state
    CHECK(after[0] > before[0] * .98f && after[0] < before[0] * 1.02f);
    CHECK(near(after[0], after[1]));
    std::printf("SCSP: attack/release continuity, %.5f -> %.5f OK\n", before[0], after[0]);
    return true;
}

static bool tail(bool rekey) {
    loop(true);
    // Replace the released slot's address. When it waits for a new key,
    // the new markers must not be audible in the mix before that key.
    marker(32, rekey ? 0 : -3000); marker(34, rekey ? 0 : -3000);
    float before[2], out[2];
    scsp_sample(0, 0, before);
    reg(0, 0x1020); reg(2, 32);
    if (rekey) reg(0, 0x1820);                  // steal it for a silent slot
    scsp_sample(0, 0, out);
    CHECK(near(out[0], before[0]) && near(out[1], before[1]));
    float old = out[0];
    scsp_sample(0, 0, out);
    CHECK(out[0] > 0 && out[0] < old && near(out[0], out[1]));
    for (int i = 0; i < 200; ++i) scsp_sample(0, 0, out);
    CHECK(std::fabs(out[0]) < before[0] * .01f && near(out[0], out[1]));
    std::printf("SCSP: %s slot tail fades instead of cutting OK\n", rekey ? "rekeyed" : "pending");
    return true;
}

static bool exts() {
    scsp_reset();
    reg(0x400, 15);
    float out[2];
    scsp_sample(1234, -4567, out);                // external mixer initially off
    CHECK(out[0] == 0 && out[1] == 0);
    reg(16 * 32 + 22, 0x00ff);                   // effect level 7, left only
    reg(17 * 32 + 22, 0x00ef);                   // effect level 7, right only
    scsp_sample(1234, -4567, out);
    CHECK(near(out[0], mix_scale(1234)) && near(out[1], mix_scale(-4567)));
    CHECK(scsp_read(0xee0, 2) == 1234 && scsp_read(0xee2, 2) == static_cast<uint16_t>(-4567));
    scsp_sample(0, 0, out);
    CHECK(out[0] == 0 && out[1] == 0);
    std::puts("SCSP: PCM16 EXTS stereo routing and mixer-off silence OK");
    return true;
}

int main(int argc, char** argv) {
    if (argc == 2) {
        if (!std::strcmp(argv[1], "limiter")) return limiter(.94f) && limiter(.98f) ? 0 : 1;
        if (!std::strcmp(argv[1], "reverse")) return reverse() ? 0 : 1;
        if (!std::strcmp(argv[1], "release")) return release() ? 0 : 1;
        if (!std::strcmp(argv[1], "rekey")) return tail(true) ? 0 : 1;
        if (!std::strcmp(argv[1], "pending")) return tail(false) ? 0 : 1;
        if (!std::strcmp(argv[1], "exts")) return exts() ? 0 : 1;
    }
    std::fputs("usage: test_audio limiter|reverse|release|rekey|pending|exts\n", stderr);
    return 2;
}
