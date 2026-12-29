// Compile only this translation unit. See test_media.py for the command.
// Use the runtime's private Image reader to keep both discs open without
// buffering an image in memory or writing any sectors to disk.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../third_party/saturn-recomp/runtime/src/machine/cdrom.cpp"
#include "../third_party/saturn-recomp/runtime/src/machine/cdblock.cpp"
#include "../runtime/native/imported.h"
#include <array>
#include <charconv>
#include <iterator>

SaturnConfig g_cfg;
static uint64_t now_ns;
uint64_t sat_now() { return now_ns; }
void sat_trace(const char*, ...) {}
void sat_note(const char*, ...) {}
[[noreturn]] void sat_fatal(const char*, ...) { std::abort(); }
[[noreturn]] void state_fail(const char*) { std::abort(); }

static bool waiting;
static std::vector<std::array<uint32_t, 3>> arrived;
int sf3_disc() { return 1; }
bool sf3_disc_waits() { return waiting; }
void sh2_arrived(uint32_t fad, const uint8_t* data, uint32_t bytes) {
    arrived.push_back({fad, bytes, data[0]});
}

// Substitute a tiny synthetic model file for the game's six files. Like
// blood_disc(), reserve the same space even when there are no extra models.
static bool give_room, alternate;
static std::vector<uint8_t> model;
void blood_disc() {
    if (give_room) cdrom_give_room("/ATEST.BIN", 6144, model, [] { return alternate; });
}

static uint32_t overlay_fad;
void lang_sector(uint32_t fad, uint8_t* data) {
    if (fad == overlay_fad) data[123] ^= 0x5a;
}

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d, FAD %u: %s\n", __LINE__, fad, #x); return 1; } } while (0)

// The live probe restores only the four CD controller parts, using the same
// serialization and virtual clock as a trusted v102/v103 machine dump. No PCM is
// injected: the runtime itself reads the requested track after restoration.
struct CdPart { const char* name; void (*state)(State&); };
static constexpr CdPart cd_parts[] = {{"cdblock", cdblock_state}, {"cddrive", cddrive_state},
                                      {"cdpos", cdpos_state}, {"cdfs", cdfs_state}};
using CdParts = std::array<std::vector<uint8_t>, 4>;

static bool load_cd_parts(const CdParts& parts) {
    for (size_t i = 0; i < parts.size(); ++i) {
        State s;
        s.data = parts[i]; s.loading = true;
        cd_parts[i].state(s);
        if (s.pos != s.data.size()) return false;
    }
    return true;
}

static CdParts save_cd_parts() {
    CdParts parts;
    for (size_t i = 0; i < parts.size(); ++i) {
        State s; cd_parts[i].state(s); parts[i] = std::move(s.data);
    }
    return parts;
}

static bool prepare_track_two(uint32_t& start, uint32_t& end) {
    CdTrack tracks[99];
    const int count = cdrom_tracks(tracks, 99);
    if (count < 2 || g_audio_play || !g_cdda.empty()) return false;
    start = tracks[1].fad;
    end = count > 2 ? tracks[2].fad : cdrom_leadout();
    if (end <= start || !cdrom_is_audio(start)) return false;
    // CR4 triggers command() immediately, so the guest cannot overwrite CR1-3
    // between preparation and execution. End at track 2, even on a three-track disc.
    cd_write(0x90018, 0x1000, 2);
    cd_write(0x9001c, 0x0200, 2);
    cd_write(0x90020, 0x0100, 2);
    cd_write(0x90024, 0x0200, 2);
    return g_status == ST_PLAY && g_play_start == start && g_play_end == end &&
           g_repeat_left == 1 && g_audio_play && g_cdda.empty();
}

static int prepare_cdda(int argc, char** argv) {
    auto fail = [](const char* why) { std::fprintf(stderr, "prepare-cdda: %s\n", why); return 1; };
    if (argc != 6) return fail("expected MEDIA GAME SCENARIO CLOCK_NS");
    int scenario;
    auto complete = [](const char* text, auto& value) {
        auto end = text + std::strlen(text);
        auto r = std::from_chars(text, end, value);
        return r.ec == std::errc{} && r.ptr == end;
    };
    if (!complete(argv[4], scenario) || !complete(argv[5], now_ns) ||
        !cdrom_validate_media(argv[2], argv[3], scenario) || !cdrom_open_media(argv[2], scenario))
        return fail("invalid media / game / scenario or clock");
    cd_init();
    CdParts parts;
    for (size_t i = 0; i < parts.size(); ++i) {
        std::ifstream in(std::string(cd_parts[i].name) + ".in", std::ios::binary);
        if (!in) return fail("missing controller part");
        parts[i].assign(std::istreambuf_iterator<char>(in), {});
        if (in.bad()) return fail("controller part read failed");
    }
    uint32_t start, end;
    if (!load_cd_parts(parts) || !prepare_track_two(start, end))
        return fail("need an idle CDDA queue and a valid track 2");
    CdParts prepared = save_cd_parts();
    for (size_t i = 0; i < parts.size(); ++i) {
        if (prepared[i].size() != parts[i].size()) return fail("controller part length changed");
        std::ofstream out(std::string(cd_parts[i].name) + ".out", std::ios::binary);
        out.write(reinterpret_cast<const char*>(prepared[i].data()), prepared[i].size());
        out.close();
        if (!out) return fail("controller part write failed");
    }
    std::printf("prepared track 2, FAD %u-%u, repeat 1, empty queue\n", start, end);
    return 0;
}

static int controller_test(const std::string& cue, const std::string& manifest) {
    uint32_t fad = 0, size = 0;
    uint8_t raw[2352];
    give_room = true;
    CHECK(cdrom_open_media(manifest, 2));
    cdrom_keep();
    CHECK(!cdrom_kept() && g_kept.empty());
    const uint32_t room = cdrom_leadout() + 150;
    CHECK(cdrom_find("ATEST.BIN", &fad, &size) && fad == room && size == 6144);
    CHECK(cdrom_read_disc(room, raw) && raw[16] == 98);
    CHECK(cdrom_read_disc(room + 1, raw) && raw[16] == 0);
    CHECK(!cdrom_read_disc(room + 3, raw));
    model.assign(2049, 0x5A);
    CHECK(cdrom_open_media(manifest, 2));
    alternate = true;
    CHECK(cdrom_find("ATEST.BIN", &fad, &size) && fad == room && size == 6144);
    CHECK(cdrom_read_disc(room + 1, raw) && raw[16] == 0x5A && raw[17] == 0);
    CHECK(read_image(g_disc, 248, raw) && raw[16] == 98); // unchanged Data
    std::string error;
    CHECK(cdrom_borrow(cue, "ZTEST.BIN=SUB/INNER.BIN", "", error));
    CHECK(cdrom_find("ZTEST.BIN", &fad, &size) && fad == room + 3 && size == 37);
    CHECK(cdrom_read_disc(fad, raw) && raw[16] == 99);
    CHECK(cdrom_find("ATEST.BIN", &fad, &size) && fad == room && size == 6144);
    CHECK(cdrom_read_disc(room, raw) && raw[16] == 0x5A);
    CHECK(!cdrom_borrow(cue, "ZTEST.BIN,NO-SUCH-FILE", "", error));
    CHECK(cdrom_find("ZTEST.BIN", &fad, &size) && fad == 172);
    CHECK(cdrom_find("ATEST.BIN", &fad, &size) && fad == room);
    CHECK(cdrom_open(cue));
    CHECK(cdrom_find("ATEST.BIN", &fad, &size) && fad == room && size == 6144);
    alternate = false;
    CHECK(cdrom_read_disc(room, raw) && raw[16] == 98);
    give_room = false;
    CHECK(cdrom_open_media(manifest, 2));
    CHECK(!cdrom_read_disc(room, raw));

    // Full regular buffer: a short file still arrives, a movie still waits.
    cd_init();
    g_fad = 172;
    for (int i = 0; i < kBlocks; ++i) CHECK(deliver_sector());
    g_play_start = g_fad;
    g_play_end = g_fad + kBlocks + 1;
    CHECK(!deliver_sector() && g_more.size() == kMore);
    --g_play_end;
    g_fad = 173;
    CHECK(deliver_sector() && g_more.size() == kMore - 1);
    auto parts = save_cd_parts();
    State extra;
    cdmore_state(extra);
    CHECK(extra.data.size() == sizeof(Block));
    cd_init();
    CHECK(load_cd_parts(parts));
    extra.loading = true;
    cdmore_state(extra);
    CHECK(g_more.size() == kMore - 1 && g_part[0].size() == kBlocks + 1);
    auto issue = [](uint16_t cmd, uint16_t offset = 0, uint16_t count = 0) {
        cd_write(0x90018, cmd, 2);
        cd_write(0x9001c, offset, 2);
        cd_write(0x90020, 0, 2);
        cd_write(0x90024, count, 2);
    };
    waiting = true;
    issue(0x5100);
    CHECK(cd_read(0x90024, 2) == 0);
    waiting = false;
    issue(0x5100);
    CHECK(cd_read(0x90024, 2) == kBlocks + 1);
    issue(0x6300, kBlocks - 1, 2);
    for (int i = 0; i < 1025; ++i) cd_read(0x18000, 2);
    issue(0x0600);
    CHECK(arrived.size() == 2);
    CHECK(arrived[0][0] == 172 && arrived[0][1] == 2048 && arrived[0][2] == 22);
    CHECK(arrived[1][0] == 173 && arrived[1][1] == 2 && arrived[1][2] == 23);
    CHECK(g_free.size() == 1 && g_more.size() == kMore);
    std::puts("SC2 virtual room, diagnostic borrow, buffer, waits and arrivals OK");
    return 0;
}

int main(int argc, char** argv) {
    uint32_t fad = 0;
    if (argc > 1 && std::string(argv[1]) == "--prepare-cdda") return prepare_cdda(argc, argv);
    CHECK(argc >= 4 && argc <= 7);
    std::string cue = argv[1], local = argv[2], game = argv[3];
    if (cue == "--controller") return controller_test(local, game);
    if (cue == "--recompile") {
        CHECK(argc == 5);
        return cdrom_validate_recompile(local, game, std::atoi(argv[4])) ? 0 : 2;
    }
    CHECK(!imported::accepts(0, "GS-9188"));
    CHECK(!imported::accepts(0, ""));
    CHECK(imported::accepts(0, "GS-9175"));
    CHECK(!imported::accepts(1, "GS-9175"));
    CHECK(imported::accepts(1, "GS-9188"));
    CHECK(imported::migrated(2) && imported::migrated(3) && !imported::migrated(4));
    CHECK(imported::accepts(2, "GS-9203") && !imported::accepts(2, "6106979"));
    CHECK(imported::accepts(3, "6106979") && !imported::accepts(3, "GS-9203"));
    if (cue == "--publish" || cue == "--current" || cue == "--migrate" || cue == "--recover" ||
        cue == "--pair-test" || cue == "--publish-held" || cue == "--migrate-held" || cue == "--rollback-test") {
        CHECK(argc == 5 || (cue == "--publish" && argc == 6));
        int selected = std::atoi(argv[4]);
        if (cue == "--publish") return imported::publish(local, selected, game, argc == 6 && std::string(argv[5]) == "replace") ? 0 : 2;
        if (cue == "--migrate") return imported::migrate(local, selected) ? 0 : 2;
        if (cue == "--recover") return imported::recover(local, selected) ? 0 : 2;
        if (cue == "--publish-held" || cue == "--migrate-held") {
            auto dir = imported::current(local, selected);
            CHECK(!dir.empty()); dir.pop_back();
            imported::DirectoryHold held;
            CHECK(held.open(imported::path(dir)));
            CHECK(!(cue == "--publish-held" ? imported::publish(local, selected, game, true) :
                                             imported::migrate(local, selected)));
            CHECK(imported::current(local, selected) == dir + "/");
            return 0;
        }
        if (cue == "--pair-test") {
            {
                imported::DirectoryHold held;
                CHECK(held.open(imported::path(imported::root(local, selected))));
                CHECK(!imported::recompile(local, selected, game));
            }
            CHECK(cdrom_validate_recompile(imported::root(local, selected), imported::stage(local, selected, game), selected+1));
            for (int fail = 1; fail <= 4; ++fail) {
                int moves = 0;
                auto move = [&](const auto& a, const auto& b) {
                    return ++moves != fail && MoveFileW(imported::path(a).c_str(), imported::path(b).c_str());
                };
                CHECK(!imported::recompile_with_move(local, selected, game, move));
                CHECK(moves >= fail);
                CHECK(!imported::current(local, selected).empty());
            }
            CHECK(imported::recompile(local, selected, game));
            return 0;
        }
        if (cue == "--rollback-test") {
            int moves = 0;
            auto fail_second = [&](const std::string& a, const std::string& b) {
                return ++moves != 2 && imported::move_directory(a,b);
            };
            CHECK(!imported::publish_with_move(local, selected, game, true, fail_second));
            CHECK(moves == 3);
            return 0;
        }
        CHECK(imported::current(local, selected) == game);
        return 0;
    }
    if (cue == "--choose") {
        // Real resolver, injectable yes/no confirmation (no UI or game).
        CHECK(argc == 7);
        const int selected = std::atoi(argv[3]), running = std::atoi(argv[4]);
        const std::string action = argv[5];
        int called = 0;
        bool hidden = false;
        const auto dir = imported::current(local, selected);
        const auto manifest = dir + "Media.txt", temp = dir + "Media-test-hidden.txt";
        auto result = imported::choose_switch(local, running, selected, [&] {
            ++called;
            if (action == "invalidate") {
                hidden = imported::absent(temp) &&
                    MoveFileExW(imported::path(manifest).c_str(), imported::path(temp).c_str(), 0);
            }
            return action != "no";
        });
        if (hidden) CHECK(MoveFileExW(imported::path(temp).c_str(), imported::path(manifest).c_str(), 0));
        CHECK(int(result) == std::atoi(argv[6]));
        CHECK(called == (action == "skip" ? 0 : 1));
        if (action == "invalidate") CHECK(hidden);
        if (result == imported::SwitchDecision::selected) {
            auto args = imported::start_args(local, selected);
            CHECK(args == "--game \"" + imported::program(dir, selected) + "\" --media \"" + manifest + "\"");
        }
        return 0;
    }
    if (cue == "--reject") {
        CHECK(!cdrom_validate_media(local, game, argc == 5 ? std::atoi(argv[4]) : 0));
        return 0;
    }
    CHECK(cdrom_open(cue));
    auto first = cdrom_first_file();
    CHECK(!first.empty());
    uint32_t boot, size, at, n;
    CHECK(cdrom_find(first.c_str(), &boot, &size));
    CdTrack old[99], now[99];
    int count = cdrom_tracks(old, 99);
    CHECK(count >= 2);
    Image source = std::move(g_disc);
    g_disc = Image{};
    CHECK(argc == 5);
    const int scenario = std::atoi(argv[4]);
    const auto* title = cdrom_validate_media(local, game, scenario);
    CHECK(title && title->scenario == scenario);
    const int other_scenario = scenario == 1 ? 2 : 1;
    CHECK(!cdrom_validate_media(local, game, other_scenario));
    CHECK(!cdrom_open(local));
    CHECK(!cdrom_open_media(cue, scenario));
    CHECK(!cdrom_open_media(local, other_scenario));
    CHECK(cdrom_open_media(local, scenario));
    CHECK(cdrom_leadout() == source.leadout);
    CHECK(cdrom_tracks(now, 99) == count);
    for (int i = 0; i < count; ++i)
        CHECK(old[i].fad == now[i].fad && old[i].ctrladr == now[i].ctrladr);
    CHECK(cdrom_first_file() == first);
    CHECK(cdrom_find(first.c_str(), &at, &n) && at == boot && n == size);
    Rec original_audio_ref;
    Reader own = [&](uint32_t f, uint8_t* raw) { return read_image(source, f, raw); };
    if (find_rec("CDDA2", original_audio_ref, own))
        CHECK(cdrom_find("CDDA2", &at, &n) && at == 150 + original_audio_ref.lba && n == original_audio_ref.size);
    if (first == "ZTEST.BIN") {
        CHECK(cdrom_find("/SUB/INNER.BIN", &at, &n) && at == 249 && n == 37);
        CHECK(!cdrom_find("MISSING", &at, &n));
    }
    uint8_t a[2352], b[2352];
    unsigned holes = 0, audio = 0;
    for (fad = 149; fad <= source.leadout; ++fad) {
        uint32_t end;
        auto t = track_at(source, fad, end);
        CHECK(cdrom_is_audio(fad) == (t && t->audio));
        bool ok = read_image(source, fad, a);
        CHECK(cdrom_read_disc(fad, b) == ok);
        if (!ok) {
            if (fad >= 150 && fad < source.leadout) ++holes;
            continue;
        }
        if (cdrom_is_audio(fad)) ++audio;
        // All four CD block views, including PCM and the raw tail.
        for (int len : {2048, 2336, 2340, 2352}) {
            int offset = len == 2048 ? (a[15] == 2 ? 24 : 16) : 2352 - len;
            CHECK(std::memcmp(a + offset, b + offset, len) == 0);
        }
    }
    CHECK(audio > 0);
    // Let the CD block play each track twice at 75 sectors/second. Compare
    // the samples delivered to the SCSP with the CUE, including both channels.
    cd_init();
    const auto idle_parts = save_cd_parts();
    CHECK(load_cd_parts(idle_parts));
    uint32_t probe_start, probe_end;
    CHECK(prepare_track_two(probe_start, probe_end));
    CHECK(probe_start == old[1].fad && probe_end == (count > 2 ? old[2].fad : source.leadout));
    const auto probe_parts = save_cd_parts();
    CHECK(!prepare_track_two(probe_start, probe_end)); // already playing
    cd_init();
    CHECK(load_cd_parts(probe_parts) && g_audio_play && g_repeat_left == 1 && g_cdda.empty());
    CHECK(g_play_start == old[1].fad && g_play_end == (count > 2 ? old[2].fad : source.leadout));
    CHECK(load_cd_parts(idle_parts));
    CHECK(!g_audio_play && g_cdda.empty());
    std::printf("CD-DA: serialized controlled track 2 (%d-track disc) OK\n", count);

    cd_init();
    for (int i = 1; i < count; ++i) {
        uint32_t start = old[i].fad, end = i + 1 < count ? old[i + 1].fad : source.leadout;
        start_play((i + 1) << 8, (i + 1) << 8, 1);
        CHECK(g_audio_play && g_play_end == end);
        for (int pass = 0; pass < 2; ++pass) {
            uint64_t epoch = now_ns;
            CHECK(g_status == ST_PLAY && g_fad == start);
            for (fad = start; fad <= end; ++fad) {
                now_ns = epoch + ((fad - start + 1) * 1000000000ull + 74) / 75;
                cd_tick();
                if (fad == end || !read_image(source, fad, a)) {
                    CHECK(g_cdda.empty());
                    continue;
                }
                CHECK(g_cdda.size() == 1176);
                for (int j = 0; j < 2352; j += 4) {
                    int16_t lr[2];
                    cd_audio_sample(lr);
                    CHECK(!std::memcmp(lr, a + j, 4));
                }
            }
        }
        CHECK(g_status == ST_PAUSE && g_fad == end);
    }
    std::printf("CD-DA: two passes per track OK\n");
    fad = overlay_fad = boot;
    CHECK(read_image(source, fad, a));
    CHECK(cdrom_read(fad, b));
    b[16 + 123] ^= 0x5a;
    CHECK(!std::memcmp(a, b, sizeof a));
    CHECK(cdrom_read_disc(fad, b) && !std::memcmp(a, b, sizeof a));
    overlay_fad = 0;
    uint32_t changed = size % 2048 ? size + 1 : size - 1;
    CHECK(!cdrom_set_size(first.c_str(), size + 2048));
    CHECK(cdrom_set_size(first.c_str(), changed));
    CHECK(cdrom_find(first.c_str(), &at, &n) && at == boot && n == changed);
    CHECK(cdrom_set_size(first.c_str(), size));
    std::printf("%d tracks, %u sectors, %u holes, %u audio sectors\n", count, source.leadout - 150, holes, audio);
}
