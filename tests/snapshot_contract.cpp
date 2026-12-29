// Fixture-free tests of the production snapshot envelope and room implementation.
// Compile together with runtime/core/room.cpp using the normal C++20 compat include.
// A private, synthetic WRAM replaces the machine; no game data, saves, or I/O.
#include "../third_party/saturn-recomp/runtime/src/machine/state_format.h"
#include "../third_party/saturn-recomp/runtime/src/machine/state.h"
#include "room.h"
#include "saturn/sh2.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

uint8_t g_wram_h[0x100000]{}, g_wram_l[0x100000]{};

[[noreturn]] void state_fail(const char* what) { throw std::runtime_error(what); }
uint32_t sh2_io_read(uint32_t, int) { throw std::runtime_error("unexpected synthetic I/O read"); }
void sh2_io_write(uint32_t, uint32_t, int) { throw std::runtime_error("unexpected synthetic I/O write"); }

static void require(bool b, const char* what) {
    if (!b) throw std::runtime_error(what);
}

template<class T> static void put(std::vector<uint8_t>& b, const T& v) {
    auto p = reinterpret_cast<const uint8_t*>(&v);
    b.insert(b.end(), p, p + sizeof(T));
}
static void part(std::vector<uint8_t>& b, const char* name, const std::vector<uint8_t>& payload) {
    b.push_back(static_cast<uint8_t>(std::strlen(name)));
    b.insert(b.end(), name, name + std::strlen(name));
    put(b, static_cast<uint64_t>(payload.size()));
    b.insert(b.end(), payload.begin(), payload.end());
}
static std::vector<uint8_t> envelope(uint32_t version, bool room) {
    std::vector<uint8_t> b;
    b.insert(b.end(), state_format::kMagic, state_format::kMagic + sizeof state_format::kMagic);
    put(b, version);
    part(b, "machine", {1, 2, 3});
    if (room) part(b, "room", {4, 5, 6});
    return b;
}
static void test_envelope() {
    using namespace state_format;
    Parts p;
    require(kVersion == 103 && kLegacyVersion == 102, "wrong writer/legacy version");
    const auto old = envelope(kLegacyVersion, false);
    require(take_apart(old, 0, p) == nullptr && !p.count("room"), "legacy non-room snapshot refused");
    const auto upstream = envelope(kLegacyVersion, true);
    require(take_apart(upstream, 0, p) == nullptr && p.at("room") == std::vector<uint8_t>({4, 5, 6}), "legacy optional room lost");
    const auto now = envelope(kVersion, true);
    require(take_apart(now, 0, p) == nullptr && p.at("room") == std::vector<uint8_t>({4, 5, 6}), "current room lost");
    uint32_t old_reader_version;
    std::memcpy(&old_reader_version, now.data() + sizeof kMagic, sizeof old_reader_version);
    require(old_reader_version != 102, "old 102-only comparison would accept new envelope");
    require(take_apart(envelope(kVersion, false), 0, p) != nullptr && p.count("room"), "missing room accepted/previous output changed");
    require(take_apart(envelope(101, false), 0, p) == kOther && take_apart(envelope(104, true), 0, p) == kOther,
            "unknown version accepted or wrong diagnostic");
    std::vector<uint8_t> quick(12, 0); // same offset as quick envelope, but not a full quick/CRC test
    quick.insert(quick.end(), now.begin(), now.end());
    require(take_apart(quick, 12, p) == nullptr && p.count("room"), "embedded envelope refused");
    auto bad = now; bad.pop_back();
    require(take_apart(bad, 0, p) != nullptr, "truncated part accepted");
    bad = now; part(bad, "room", {7});
    require(take_apart(bad, 0, p) != nullptr, "duplicate part accepted");
    bad = now; bad[0] = 0;
    require(take_apart(bad, 0, p) != nullptr && take_apart(bad, bad.size() + 1, p) != nullptr, "invalid header accepted");
}

// Table words are copied from room.cpp's supported-disc signatures, not from any game media.
struct Signature { uint32_t table, most, was[6]; };
static const Signature cases[] = {
    {0x0601F9E4, 0x060107B8, {0x060C8000, 0x060CC698, 0x060CCE98, 0x060E7628, 0x060F0C28, 0x060F1828}},
    {0x06021440, 0x06010520, {0x060CC000, 0x060D0698, 0x060D0E98, 0x060EB628, 0x060ED628, 0x060EE228}},
    {0x06021488, 0x06010150, {0x060CC000, 0x060D0698, 0x060D0E98, 0x060EB628, 0x060ED628, 0x060EE228}},
    {0x0602145C, 0x06010150, {0x060CC000, 0x060D0698, 0x060D0E98, 0x060EB628, 0x060ED628, 0x060EE228}}
};
static void seed_legacy(const Signature& c) {
    std::fill(std::begin(g_wram_h), std::end(g_wram_h), 0);
    std::fill(std::begin(g_wram_l), std::end(g_wram_l), 0);
    st16(c.most, 2400);
    st16(c.most + 2, 1500);
    st32(c.most + 4, 12 * 1506);
    st32(c.most + 8, 72 * 1506);
    for (uint32_t j = 0; j != 6; ++j) st32(c.table + j * 4, c.was[j]);
}
static bool no_order() {
    return std::all_of(g_room_from.begin(), g_room_from.end(), [](uint32_t i) { return i == kRoomOrderUnknown; });
}
static uint32_t target(uint32_t i) { return 0x05C00060u + i * 32; }
static void test_room() {
    require(no_order(), "uninitialized room provenance");
    require(g_room_first == 1506, "test requires default SF3_ROOM_FIRST");
    const uint32_t src = 0x06070000u;
    for (const Signature& c : cases) {
        seed_legacy(c);
        room_none();                         // a pre-room state just restored WRAM
        require(room_most() == 1500 && no_order() && !g_room_on, "legacy load did not preserve original capacity");
        require(!room_copy(c.was[0], target(0), src, 32) && g_room_from[0] == src % (36 * 1506),
                "legacy DMA must stay ordinary with freshly tracked order");
        require(!room_copy(c.was[0] + 12, target(1), src + 32, 32) && g_room_from[1] == (src + 32) % (36 * 1506),
                "legacy later entry provenance");
        require(!room_copy(c.was[0], target(0), src + 64, 32) && g_room_from[1] == kRoomOrderUnknown,
                "old list provenance survived a new copy");
        require(!room_copy(c.was[0] + 12, target(2), src, 32) && g_room_from[1] == kRoomOrderUnknown,
                "unrelated DMA recorded as command");
        st32(c.table + 4, c.was[1] + 4);
        require(!room_copy(c.was[0] + 24, target(2), src, 32) && g_room_from[2] == kRoomOrderUnknown,
                "unvalidated legacy table accepted");

        seed_legacy(c);
        room_start();                        // a fresh game program, not a snapshot reload
        require(room_most() == 2000 && no_order() && !g_room_on, "new start did not establish expanded capacity");
        require(!room_copy(kRoomAt, target(0), src, 32) && g_room_from[0] == src % (36 * 2006),
                "ordinary expanded-list entry not tracked");
        for (uint32_t i = 0; i < 32; ++i) st8(src + i, i + 1);
        const uint32_t i = g_room_first;
        require(room_copy(kRoomAt + 12 * i, target(i), src, 32) && g_room_on &&
            g_room_from[i] == src % (36 * 2006) && g_room_vdp1[0] == 1 && g_room_vdp1[31] == 32,
                "redirected room command or order lost");
        require(room_next(room_gap() - 32) == kRoomVdp1, "expanded commands not reachable");

        g_room_ram[10] = 123;
        State saved;
        room_state(saved);
        require(saved.data.size() == kRoomSize + kRoomCommands * 32 + sizeof(bool), "room payload layout changed");
        g_room_ram[10] = 0; g_room_vdp1[0] = 0; g_room_on = false;
        State restored;
        restored.loading = true; restored.data = saved.data;
        room_state(restored);
        require(restored.pos == restored.data.size() && g_room_on && g_room_ram[10] == 123 &&
            g_room_vdp1[0] == 1 && no_order() && room_most() == 2000, "room load lost payload or retained stale order");
        require(!room_copy(kRoomAt, target(0), src, 32) && g_room_from[0] != kRoomOrderUnknown && !g_room_on,
                "fresh post-load list did not restore provenance");
        room_none();
        require(no_order() && !g_room_on && g_room_ram[10] == 0 && g_room_vdp1[0] == 0, "legacy fallback retained old room data");
    }
}
int main() {
    try {
        test_envelope();
        test_room();
        std::cout << "snapshot envelope and room provenance synthetic PASS (four table signatures)\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
