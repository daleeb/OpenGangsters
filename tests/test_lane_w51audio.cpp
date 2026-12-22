// AUDIO: the voice layer (slot map / node list / 5-voice cap, cell
// sounds, per-def instances). Pins on a hand-built Sound.dat so they run without the install,
// plus install-gated checks of the shipped file's header and tiers.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

#include "assets/sound_dat.h"
#include "core/map/city_grid.h"
#include "core/rng/rng.h"
#include "game/sound_board.h"
#include "game/sound_events.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::assets::SoundDat;
using goc::game::SoundBoard;
using goc::game::SoundNode;

namespace {

struct DefSpec {
    std::uint8_t prio = 8;
    std::uint8_t extra = 0;   // +13: instances - 1
    std::uint8_t loop = 0;    // +14
    std::int32_t period = 0;
    std::uint32_t len = 4410;   // bytes (0.1 s)
};

void put32(std::vector<std::uint8_t>& b, std::size_t off, std::uint32_t v) {
    std::memcpy(b.data() + off, &v, 4);
}

// A Sound.dat with `defs` clips (36-byte records, all with max 1070 / min 535 / vol 2000) and two
// ambient configs, header words as the shipped file (window 20 x 20, jump 2, cap 5).
SoundDat make_dat(const std::vector<DefSpec>& defs) {
    const std::size_t n = defs.size();
    const std::size_t pos_base = 0x34 + 36 * n;
    const std::size_t data_start = pos_base + 60 * 2;
    std::size_t total = 0;
    for (const DefSpec& d : defs) total += d.len;
    std::vector<std::uint8_t> b(data_start + total, 0);
    put32(b, 0x00, 20);
    put32(b, 0x04, 20);
    put32(b, 0x08, 2);
    put32(b, 0x0C, 30000000);
    put32(b, 0x10, 524288);
    put32(b, 0x14, 62914560);
    put32(b, 0x18, 2097152);
    put32(b, 0x1C, 4194304);
    put32(b, 0x20, static_cast<std::uint32_t>(n));
    put32(b, 0x24, 5);
    put32(b, 0x28, 4);
    put32(b, 0x2C, 3);
    put32(b, 0x30, 2);
    std::size_t off = data_start;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t rec = 0x34 + 36 * i;
        put32(b, rec + 0, static_cast<std::uint32_t>(off));
        put32(b, rec + 4, defs[i].len);
        put32(b, rec + 8, static_cast<std::uint32_t>(i));
        put32(b, rec + 12, defs[i].prio | (defs[i].extra << 8) | (defs[i].loop << 16));
        put32(b, rec + 16, 2000);
        put32(b, rec + 20, 1070);
        put32(b, rec + 24, 535);
        put32(b, rec + 28, 0);
        put32(b, rec + 32, static_cast<std::uint32_t>(defs[i].period));
        off += defs[i].len;
    }
    auto dat = SoundDat::parse(b);
    return dat ? std::move(*dat) : SoundDat{};
}

// One owner request that is audible, at a given volume (louder = nearer).
SoundNode& ask(SoundBoard& bd, std::uint32_t owner, int def, int vol, bool audible = true,
               std::uint32_t roll = 0, std::uint8_t slot = 0) {
    SoundNode& n = bd.touch(SoundNode::Kind::Owner, owner, slot, 0, 0);
    n.vol = vol;
    bd.request(n, def, audible, roll);
    return n;
}

}  // namespace

GOC_TEST(w51_556_slot_counts_0x6A83D0) {
    // 0x6A83D0: classes 1-3 -> 0; 8, 9 -> 2; 0xA, 0xC -> 1; 0xD -> 3; 0x10..0x22 -> 1;
    // everything else (4-7, 0xB, 0xE, 0xF, 0x23 up) -> 0.
    for (int c = 0; c < 64; ++c) {
        int want = 0;
        if (c == 8 || c == 9) want = 2;
        else if (c == 10 || c == 12) want = 1;
        else if (c == 13) want = 3;
        else if (c >= 16 && c <= 34) want = 1;
        EXPECT_EQ(goc::game::sound_slot_count(c), want);
    }
}

GOC_TEST(w51_556_voice_cap_5_by_priority) {
    // Seven audible requests of mixed priorities: the five lowest priority bytes start, ties go to
    // the louder; a node past the cap stays pending (0x6A86A0 L38).
    SoundDat dat = make_dat({{5, 6}, {7, 6}, {8, 6}, {8, 6}, {10, 6}, {12, 6}, {7, 6}});
    SoundBoard bd;
    bd.set_dat(&dat);
    EXPECT_EQ(bd.voice_cap(), 5);
    bd.begin(0.0);
    const int vols[7] = {100, 300, 200, 900, 500, 600, 400};
    for (int i = 0; i < 7; ++i) ask(bd, static_cast<std::uint32_t>(i), i, vols[i]);
    bd.resolve();
    // prios: d0=5, d1=7, d6=7 (tie: d1 louder 300 vs d6 400 -> d6 first), d2=8 (200) vs d3=8 (900)
    // order: d0, d6, d1, d3, d2 | d4 (10), d5 (12) wait.
    auto playing = [&](std::uint32_t o) { return bd.find(SoundNode::Kind::Owner, o, 0)->playing(); };
    EXPECT(playing(0) && playing(6) && playing(1) && playing(3) && playing(2));
    EXPECT(!playing(4) && !playing(5));
    EXPECT(bd.find(SoundNode::Kind::Owner, 4, 0)->flags & SoundNode::kPending);
    EXPECT_EQ(static_cast<int>(bd.playing_count()), 5);
}

GOC_TEST(w51_556_cap_stops_loops_and_releases_one_shots) {
    // A request that outranks the whole list pushes the lowest playing node past the cap
    // (0x6A86A0): a playing loop is stopped, a playing one-shot is released.
    {
        SoundDat dat = make_dat({{9, 0, 1}, {3, 0}});
        SoundBoard bd;
        bd.set_dat(&dat);
        bd.set_voice_cap(1);
        bd.begin(0.0);
        SoundNode& loop = ask(bd, 1, 0, 100);
        bd.resolve();
        EXPECT(loop.playing() && loop.loops());
        EXPECT_EQ(bd.in_use(0), 1);
        bd.begin(0.01);
        bd.touch(SoundNode::Kind::Owner, 1, 0, 0, 0);
        ask(bd, 2, 1, 100);   // priority 3 outranks the loop's 9
        bd.resolve();
        const SoundNode* l2 = bd.find(SoundNode::Kind::Owner, 1, 0);
        EXPECT(!l2->playing());        // StopVoice
        EXPECT_EQ(bd.in_use(0), 0);
        EXPECT(bd.find(SoundNode::Kind::Owner, 2, 0)->playing());
    }
    {
        SoundDat dat = make_dat({{9, 0, 0, 0, 44100}, {3, 0}});
        SoundBoard bd;
        bd.set_dat(&dat);
        bd.set_voice_cap(1);
        bd.begin(0.0);
        SoundNode& shot = ask(bd, 1, 0, 100);
        bd.resolve();
        EXPECT(shot.playing());
        bd.begin(0.1);
        bd.touch(SoundNode::Kind::Owner, 1, 0, 0, 0);
        ask(bd, 2, 1, 100);
        bd.resolve();
        const SoundNode* s2 = bd.find(SoundNode::Kind::Owner, 1, 0);
        EXPECT(!s2->playing());        // released: the buffer plays out, the node no longer counts
        EXPECT_EQ(bd.in_use(0), 0);    // and its instance is free again
    }
}

GOC_TEST(w51_556_slot_refuses_while_playing) {
    SoundDat dat = make_dat({{8, 2}, {8, 2}, {8, 2}});
    SoundBoard bd;
    bd.set_dat(&dat);
    bd.begin(0.0);
    SoundNode& n = ask(bd, 1, 0, 100);
    bd.resolve();
    EXPECT(n.playing());
    EXPECT_EQ(n.def, 0);
    // 0x6AB330: the slot plays -> return 0, nothing changes.
    bd.begin(0.05);
    SoundNode& m = bd.touch(SoundNode::Kind::Owner, 1, 0, 0, 0);
    EXPECT(!bd.request(m, 1, true, 0));
    EXPECT_EQ(m.def, 0);
    EXPECT(m.playing());
    // After the voice ends (0.1 s clip) it accepts a def again.
    bd.begin(0.2);
    SoundNode& k = bd.touch(SoundNode::Kind::Owner, 1, 0, 0, 0);
    EXPECT(!k.playing());
    EXPECT(bd.request(k, 1, true, 0));
    EXPECT_EQ(k.def, 1);
}

GOC_TEST(w51_556_later_request_wins_in_one_update) {
    SoundDat dat = make_dat({{8, 2}, {8, 2}});
    SoundBoard bd;
    bd.set_dat(&dat);
    bd.begin(0.0);
    SoundNode& n = bd.touch(SoundNode::Kind::Owner, 3, 0, 0, 0);
    n.vol = 100;
    EXPECT(bd.request(n, 0, true, 0));
    EXPECT(bd.request(n, 1, true, 0));   // only bit 2 is set: +52 is overwritten
    EXPECT_EQ(n.def, 1);
    bd.resolve();
    EXPECT(n.playing());
    EXPECT_EQ(n.def, 1);
}

GOC_TEST(w51_556_period_gate_shared_roll) {
    // 0x6AB330: def +32 non-zero and roll % period -> node+8 = 0xFF, refused.
    SoundDat dat = make_dat({{8, 2, 0, 120}});
    SoundBoard bd;
    bd.set_dat(&dat);
    bd.begin(0.0);
    SoundNode& n = bd.touch(SoundNode::Kind::Owner, 1, 0, 0, 0);
    EXPECT(!bd.request(n, 0, true, 121));
    EXPECT_EQ(static_cast<int>(n.prio), 0xFF);
    EXPECT(bd.request(n, 0, true, 240));
    EXPECT_EQ(static_cast<int>(n.prio), 8);
}

GOC_TEST(w51_556_commands_compete) {
    // A combat one-shot command (priority 7) loses to a siren (def priority 5) when five are full;
    // it waits pending and starts when a voice frees.
    SoundDat dat = make_dat({{5, 0}, {5, 0}, {5, 0}, {5, 0}, {5, 0}, {7, 6}});
    SoundBoard bd;
    bd.set_dat(&dat);
    bd.begin(0.0);
    for (int i = 0; i < 5; ++i) ask(bd, static_cast<std::uint32_t>(i), i, 100);
    SoundNode& cmd = bd.add_command(1, 5, 7, 0, 0);
    cmd.vol = 5000;
    bd.resolve();
    EXPECT_EQ(static_cast<int>(bd.playing_count()), 5);
    EXPECT(!cmd.playing());
    EXPECT(cmd.flags & SoundNode::kPending);
    // The 0.1 s sirens end; the command starts.
    bd.begin(0.5);
    for (int i = 0; i < 5; ++i) bd.touch(SoundNode::Kind::Owner, static_cast<std::uint32_t>(i), 0, 0, 0);
    bd.resolve();
    EXPECT(bd.find(SoundNode::Kind::Command, 1, 0)->playing());
}

GOC_TEST(w51_558_instance_cap_per_def) {
    // 0x6AA760 opens each def with +13 + 1 buffers; AllocVoice (0x6AA940) takes the lowest clear bit
    // and refuses with all in use: def 14-like (1 instance), def 1-like (2), def 51-like (3).
    SoundDat dat = make_dat({{8, 0}, {8, 1}, {8, 2}});
    SoundBoard bd;
    bd.set_dat(&dat);
    for (int def = 0; def < 3; ++def) {
        bd.clear();
        bd.begin(0.0);
        const int inst = def + 1;
        for (int o = 0; o < 4; ++o) ask(bd, static_cast<std::uint32_t>(o), def, 100 - o);
        bd.resolve();
        EXPECT_EQ(static_cast<int>(bd.playing_count()), inst);
        EXPECT_EQ(bd.in_use(def), inst);
        // the lowest free bit: the first started owns instance 0
        EXPECT_EQ(bd.find(SoundNode::Kind::Owner, 0, 0)->inst, 0);
        // a refused node stays pending and starts the update after one ends
        bd.begin(0.5);
        for (int o = 0; o < 4; ++o) bd.touch(SoundNode::Kind::Owner, static_cast<std::uint32_t>(o), 0, 0, 0);
        bd.resolve();
        EXPECT_EQ(static_cast<int>(bd.playing_count()), std::min(inst, 4 - inst));   // the waiters took them
    }
}

GOC_TEST(w51_558_released_one_shot_plays_out) {
    // A one-shot pushed past the cap keeps sounding in retail (the bit is freed, the buffer is not
    // stopped) and its instance is reusable at once (0x6A86A0).
    SoundDat dat = make_dat({{9, 0, 0, 0, 44100}, {2, 0}});
    SoundBoard bd;
    bd.set_dat(&dat);
    bd.set_voice_cap(1);
    bd.begin(0.0);
    SoundNode& a = ask(bd, 1, 0, 100);
    bd.resolve();
    EXPECT(a.playing());
    EXPECT_EQ(bd.in_use(0), 1);
    bd.begin(0.1);
    bd.touch(SoundNode::Kind::Owner, 1, 0, 0, 0);
    ask(bd, 2, 1, 100);   // priority 2 outranks it
    bd.resolve();
    const SoundNode* a2 = bd.find(SoundNode::Kind::Owner, 1, 0);
    EXPECT(!a2->playing());          // released, no longer counted
    EXPECT_EQ(bd.in_use(0), 0);      // the instance is reusable at once
    EXPECT(!(a2->flags & SoundNode::kLoop));
}

GOC_TEST(w51_558_budget_holds_whole_bank) {
    // 0x6A57B0 0x6AA630: the top tier 4,194,304 holds all 75 defs (4,075,024 bytes).
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Sound" / "Sound.dat";
    std::error_code ec;
    if (!fs::exists(p, ec)) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto dat = SoundDat::load(p.string());
    EXPECT(dat.has_value());
    if (!dat) return;
    const goc::assets::SoundHeader& h = dat->header();
    EXPECT_EQ(h.window_cols, 20u);
    EXPECT_EQ(h.window_rows, 20u);
    EXPECT_EQ(h.camera_jump, 2u);
    EXPECT_EQ(h.voice_cap, 5u);
    EXPECT_EQ(h.ambient_count, 2u);
    EXPECT_EQ(h.budget_high, 4194304u);
    EXPECT_EQ(h.def_count, 75u);
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < dat->size(); ++i) sum += dat->clip(i).length_bytes();
    EXPECT_EQ(sum, 4075024ull);
    EXPECT(sum <= h.budget_high);
    // the shipped instance counts (byte read): 4, 5, 6, 14-18 have 1; 1, 7-13, 19-37, 70-73 have 2;
    // 0, 2, 3, 39-69, 74 have 3.
    for (int d : {4, 5, 6, 14, 15, 16, 17, 18}) EXPECT_EQ(dat->clip(static_cast<std::size_t>(d)).instances(), 1);
    for (int d : {1, 7, 13, 19, 37, 70, 73}) EXPECT_EQ(dat->clip(static_cast<std::size_t>(d)).instances(), 2);
    for (int d : {0, 2, 3, 39, 69, 74}) EXPECT_EQ(dat->clip(static_cast<std::size_t>(d)).instances(), 3);
}

GOC_TEST(w51_556_window_20x20) {
    // Header +0 x +4 = 20 x 20 fine cells around the camera block: an owner 11 cells from the
    // block has no node; one 9 cells away has.
    SoundDat dat = make_dat({{8, 0}});
    goc::game::SoundEventService svc;
    svc.set_sound_dat(&dat);
    goc::game::SoundListener lis;
    int cx = 0, cy = 0;
    goc::game::SoundEventService::cell_iso_pos(40, 40, cx, cy);
    lis.x = static_cast<float>(cx);
    lis.y = static_cast<float>(cy);
    EXPECT(svc.in_window(40, 40, lis));
    EXPECT(svc.in_window(49, 40, lis));
    EXPECT(svc.in_window(40, 31, lis));
    EXPECT(!svc.in_window(51, 40, lis));
    EXPECT(!svc.in_window(40, 51, lis));
    EXPECT(!svc.in_window(29, 40, lis));
}

// ---- the cell-sound driver ------------------------------------------------------------
namespace {
goc::core::CityGrid make_grid() {
    std::vector<goc::core::Cell> cells;
    for (std::uint32_t by = 0; by < 2; ++by)
        for (std::uint32_t bx = 0; bx < 2; ++bx)
            for (std::uint32_t s = 0; s < 25; ++s) {
                goc::core::Cell c;
                c.fine_col = static_cast<std::uint16_t>(bx * 5 + s % 5);
                c.fine_row = static_cast<std::uint16_t>(by * 5 + s / 5);
                cells.push_back(std::move(c));
            }
    return goc::core::CityGrid::from_generated(2, 2, std::move(cells), {0, 0, 0, 0},
                                               {0, 0, 0, 0});
}
goc::core::Cell* at(goc::core::CityGrid& g, int c, int r) {
    return g.at_mutable(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
}
}  // namespace

GOC_TEST(w51_557_cell_sound_count_0x6A8070) {
    using goc::game::cell_sound_nodes;
    goc::core::CityGrid g = make_grid();
    // type 0: shape 41 on the 4 x 4 lattice
    goc::core::Cell* c = at(g, 4, 4);
    c->type = 0;
    c->shape = 41;
    EXPECT_EQ(cell_sound_nodes(g, *c), 1);
    c = at(g, 5, 4);
    c->type = 0;
    c->shape = 41;
    EXPECT_EQ(cell_sound_nodes(g, *c), 0);
    c = at(g, 0, 0);
    c->type = 0;
    c->shape = 40;
    EXPECT_EQ(cell_sound_nodes(g, *c), 0);
    // type 2: +0x54 in {1, 2, 4, 6, 7, 8, 9, 0xB, 0xC, 0xE}
    c = at(g, 1, 1);
    c->type = 2;
    c->premises = goc::core::CellPremises{};
    for (int k = 0; k < 16; ++k) {
        c->premises->ill_type = static_cast<std::uint8_t>(k);
        const bool in = k == 1 || k == 2 || k == 4 || k == 6 || k == 7 || k == 8 || k == 9 ||
                        k == 0xB || k == 0xC || k == 0xE;
        EXPECT_EQ(cell_sound_nodes(g, *c), in ? 1 : 0);
    }
    // type 3: the master with kind {0, 7, 0x11, 0x8B, 0x8E}; a part has no node
    c = at(g, 6, 1);
    c->type = 3;
    for (int k : {0, 7, 0x11, 0x8B, 0x8E, 1, 5, 0x80}) {
        c->biz_kind = static_cast<std::uint8_t>(k);
        const bool in = k == 0 || k == 7 || k == 0x11 || k == 0x8B || k == 0x8E;
        EXPECT_EQ(cell_sound_nodes(g, *c), in ? 1 : 0);
    }
    c->biz_kind = 0;
    c->master_col = 5;
    c->master_row = 1;
    EXPECT_EQ(cell_sound_nodes(g, *c), 0);
    for (int t : {4, 5, 6}) {
        c = at(g, 7, 7);
        c->type = static_cast<std::uint8_t>(t);
        EXPECT_EQ(cell_sound_nodes(g, *c), 0);
    }
    // type 7: a church (civic 1) at col % 5 == 2, row % 5 == 2
    c = at(g, 2, 2);
    c->type = 7;
    c->civic_kind = 1;
    EXPECT_EQ(cell_sound_nodes(g, *c), 1);
    c->civic_kind = 0;   // the soup kitchen
    EXPECT_EQ(cell_sound_nodes(g, *c), 0);
    c = at(g, 3, 2);
    c->type = 7;
    c->civic_kind = 1;
    EXPECT_EQ(cell_sound_nodes(g, *c), 0);
    // type 8: sub-kind {1, 5, 0xB} at col % 5 == 2, row % 5 == 3
    c = at(g, 7, 8);
    c->type = 8;
    for (int k : {0, 1, 2, 5, 0xB, 0xC}) {
        c->civic_kind = static_cast<std::uint8_t>(k);
        EXPECT_EQ(cell_sound_nodes(g, *c), (k == 1 || k == 5 || k == 0xB) ? 1 : 0);
    }
    c = at(g, 7, 7);
    c->type = 8;
    c->civic_kind = 5;
    EXPECT_EQ(cell_sound_nodes(g, *c), 0);
}

GOC_TEST(w51_557_cell_def_picks_0x6A9BD0) {
    using goc::game::cell_sound_def;
    goc::core::CityGrid g = make_grid();
    goc::core::Msvc1998Rng rng(1234u);
    goc::core::Cell c;
    // type 2 (premises kind -> def)
    c.type = 2;
    c.premises = goc::core::CellPremises{};
    const struct { int kind, def; } t2[] = {{1, 22}, {2, 25}, {4, 72}, {9, 72}, {6, 29}, {7, 71},
                                            {0xB, 33}, {0xC, 37}, {0xE, 70}};
    for (const auto& r : t2) {
        c.premises->ill_type = static_cast<std::uint8_t>(r.kind);
        EXPECT_EQ(cell_sound_def(g, c, 0, rng, false), r.def);
    }
    c.premises->ill_type = 8;   // (roll & 1) == 0 ? 31 : 30
    EXPECT_EQ(cell_sound_def(g, c, 2, rng, false), 31);
    EXPECT_EQ(cell_sound_def(g, c, 3, rng, false), 30);
    // type 3 (economics kind)
    c = goc::core::Cell{};
    c.type = 3;
    const struct { int kind, def; } t3[] = {{0, 12}, {0x11, 12}, {7, 13}, {0x8B, 32}, {0x8E, 34}};
    for (const auto& r : t3) {
        c.biz_kind = static_cast<std::uint8_t>(r.kind);
        EXPECT_EQ(cell_sound_def(g, c, 0, rng, false), r.def);
    }
    // type 7 church: (roll & 1) == 0 ? 24 : 23; type 8: 26, 28, (roll & 1) == 0 ? 36 : 35
    c = goc::core::Cell{};
    c.type = 7;
    EXPECT_EQ(cell_sound_def(g, c, 4, rng, false), 24);
    EXPECT_EQ(cell_sound_def(g, c, 5, rng, false), 23);
    c.type = 8;
    c.civic_kind = 1;
    EXPECT_EQ(cell_sound_def(g, c, 0, rng, false), 26);
    c.civic_kind = 5;
    EXPECT_EQ(cell_sound_def(g, c, 0, rng, false), 28);
    c.civic_kind = 0xB;
    EXPECT_EQ(cell_sound_def(g, c, 6, rng, false), 36);
    EXPECT_EQ(cell_sound_def(g, c, 7, rng, false), 35);
    // type 0: only when not playing; rand() & 7: 0-2 -> 7, 3 -> 8, 4 -> 9, 5 -> 10, 6-7 -> 11
    c = goc::core::Cell{};
    c.type = 0;
    EXPECT_EQ(cell_sound_def(g, c, 0, rng, true), -1);
    int seen[12] = {};
    for (int i = 0; i < 400; ++i) {
        const int d = cell_sound_def(g, c, 0, rng, false);
        EXPECT(d >= 7 && d <= 11);
        if (d >= 7 && d <= 11) ++seen[d];
    }
    for (int d = 7; d <= 11; ++d) EXPECT(seen[d] > 0);
    EXPECT(seen[7] > seen[8] && seen[11] > seen[9]);   // 3/8 and 2/8 against 1/8
}

GOC_TEST(w51_557_cell_request_does_not_restart) {
    // 0x6AB3E0: a playing cell node is left alone; a later pick changes nothing.
    SoundDat dat = make_dat({{8, 1, 1}, {8, 1, 1}});
    SoundBoard bd;
    bd.set_dat(&dat);
    bd.begin(0.0);
    SoundNode& n = bd.touch(SoundNode::Kind::Cell, 5, 0, 0, 0);
    n.vol = 100;
    EXPECT(bd.request(n, 0, true, 0));
    bd.resolve();
    EXPECT(n.playing());
    bd.begin(0.1);
    SoundNode& m = bd.touch(SoundNode::Kind::Cell, 5, 0, 0, 0);
    EXPECT(!bd.request(m, 1, true, 0));
    EXPECT_EQ(m.def, 0);
    EXPECT_EQ(m.inst, 0);
}
