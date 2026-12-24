// L32 (pilot, audio / render): pins..527.
#include <cstdint>
#include <vector>

#include "core/map/city_grid.h"
#include "core/entity/entity.h"
#include "game/ui/view_words.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

using goc::present::Camera;
using goc::present::Framebuffer;
using goc::present::IsoView;

namespace {

goc::core::CityGrid w51_flat_grid(std::uint32_t bw, std::uint32_t bh) {
    std::vector<goc::core::Cell> cells;
    for (std::uint32_t blk = 0; blk < bw * bh; ++blk) {
        const std::uint32_t bc = blk % bw, br = blk / bw;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            goc::core::Cell c;
            c.type = 0;
            c.cls = goc::core::CellClass::EmptyLot;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            c.levels = {1};
            c.level_lifts = {0};
            cells.push_back(c);
        }
    }
    return goc::core::CityGrid::from_generated(bw, bh, std::move(cells), {}, {});
}

bool w51_same(const Framebuffer& a, const Framebuffer& b) {
    if (a.w != b.w || a.h != b.h) return false;
    for (std::size_t i = 0; i < a.px.size(); ++i)
        if (a.px[i].r != b.px[i].r || a.px[i].g != b.px[i].g || a.px[i].b != b.px[i].b)
            return false;
    return true;
}

Framebuffer w51_frame(IsoView& v, float zoom, bool flip) {
    Camera cam;
    cam.set_focus(3360.0f, -49.0f);
    cam.set_zoom(zoom);
    cam.set_flipped(flip);
    Framebuffer fb;
    fb.w = 640;
    fb.h = 480;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{10, 12, 18, 255});
    v.render(fb, cam);
    return fb;
}

}  // namespace

// / 0x7074E0: the street compose takes no layer word. A claimed
// block draws the same frame at every zoom / flip with or without entities (the
// territory and Land Value tints are gone from IsoView).
GOC_TEST(w51l32_street_view_draws_no_layer_tint_0x7074E0) {
    auto grid = w51_flat_grid(8, 8);
    (*grid.block_claims_mutable(3, 3))[0] = 200;
    goc::assets::TileBank empty;
    goc::assets::LocationsDat notpl;
    IsoView view(grid, empty, notpl);
    for (float z : {1.0f, 0.5f})
        for (int flip = 0; flip < 2; ++flip) {
            const Framebuffer f = w51_frame(view, z, flip != 0);
            for (std::size_t i = 0; i < f.px.size(); ++i) {
                EXPECT(f.px[i].r == 10 && f.px[i].g == 12 && f.px[i].b == 18);
                if (f.px[i].r != 10) return;
            }
        }
}

// / 0x7074E0: nothing is drawn for an entity after the compose; a tag-24
// Building anchor and a rival gang man leave the frame untouched (no 6id diamond,
// no flat colour square).
GOC_TEST(w51l32_entities_draw_nothing_without_banks_0x7074E0) {
    auto grid = w51_flat_grid(8, 8);
    goc::assets::TileBank empty;
    goc::assets::LocationsDat notpl;
    IsoView view(grid, empty, notpl);
    goc::core::EntityStore store;
    goc::core::Entity b;
    b.kind = goc::core::EntityKind::Building;
    b.fine_col = 20;
    b.fine_row = 20;
    store.add(b);
    goc::core::Entity p;
    p.kind = goc::core::EntityKind::Person;
    p.fine_col = 21;
    p.fine_row = 21;
    p.gang = 1;
    store.add(p);
    const Framebuffer without = w51_frame(view, 1.0f, false);
    view.set_entities(&store);
    const Framebuffer with = w51_frame(view, 1.0f, false);
    EXPECT(w51_same(with, without));
}

// / 0x70E7B0: the street window's +0x214 word survives a round trip
// Rooftop -> street -> Rooftop / City Plan, and a new session starts at 0.
GOC_TEST(w51l32_street_word_round_trip_0x70E7B0) {
    goc::game::ui::StreetWord w;
    int session_a = 0, session_b = 0;
    EXPECT_EQ(w.get(&session_a), 0u);
    w.set(&session_a, 0x810u);   // Rooftop Space (0x754E30)
    EXPECT_EQ(w.get(&session_a), 0x810u);
    w.set(&session_a, 0x30u);    // City Plan footprint (0x4EB730)
    EXPECT_EQ(w.get(&session_a), 0x30u);
    EXPECT_EQ(w.get(&session_b), 0u);   // a new street window (0x706E30)
    EXPECT_EQ(w.get(&session_a), 0u);
}

// ===================== audio pins (521 / 523) =====================
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/sim_commands.h"
#include "game/sound_events.h"
#include "game/world_queries.h"

namespace {
namespace fs = std::filesystem;
using goc::game::AudioEvent;
using goc::game::SoundEventService;
using goc::game::SoundListener;

struct W51Rig {
    std::unique_ptr<goc::core::World> w;
    SoundEventService svc;
    SoundListener lis;
    int hg = -1;
    std::size_t human = SIZE_MAX;   // a live human-gang person
    std::size_t rival = SIZE_MAX;   // a live person of another gang
    bool ok = false;

    std::vector<goc::core::Entity>& all() {
        return const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    }
    // One service update; returns the Bark events.
    std::vector<AudioEvent> step(double dt = 0.25) {
        std::vector<AudioEvent> r;
        for (const AudioEvent& e : svc.update(*w, lis, dt))
            if (e.type == AudioEvent::Type::Bark) r.push_back(e);
        return r;
    }
    // Finish the speech stream and the slots.
    void drain() {
        for (int i = 0; i < 12; ++i)
            for (const AudioEvent& e : step()) {
                (void)e;
                svc.on_bark_started(0.01);
            }
    }
};

bool w51_rig(W51Rig& r) {
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) return false;
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    r.w = std::make_unique<goc::core::World>();
    if (!r.w->load(secs)) return false;
    for (std::size_t g = 0; g < r.w->gangs().size(); ++g)
        if (r.w->gangs()[g].human) r.hg = static_cast<int>(g);
    auto& all = r.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || !e.on_map()) continue;
        if (e.gang == r.hg && r.human == SIZE_MAX) r.human = i;
        if (e.gang >= 0 && e.gang != r.hg && r.rival == SIZE_MAX) r.rival = i;
    }
    r.lis.speed_mult = 1;
    r.lis.paused = false;
    r.ok = r.hg >= 0 && r.human != SIZE_MAX && r.rival != SIZE_MAX;
    if (r.ok) {
        int ex = 0, ey = 0;
        SoundEventService::entity_iso_pos(all[r.human], ex, ey);
        r.lis.x = static_cast<float>(ex);
        r.lis.y = static_cast<float>(ey);
        (void)r.step();   // prime
        r.drain();
    }
    return r.ok;
}

goc::core::Cell* w51_racket_cell(W51Rig& r) {
    auto* grid = const_cast<goc::core::CityGrid*>(r.w->grid());
    for (auto& c : grid->cells_mutable()) {
        if (c.type != 3 || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || c.premises) continue;
        if (c.closed_weeks != 0 || c.racket_gang >= 0) continue;
        return &c;
    }
    return nullptr;
}

void w51_push(W51Rig& r, int id) {
    r.w->push_order_bark(static_cast<std::uint32_t>(r.human), static_cast<std::uint8_t>(id));
}

// Stage the listener on the racket cell (retail bark row bias: y - 37) and flip it for the human.
void w51_flip_racket(W51Rig& r, goc::core::Cell* b, int x_off) {
    int cx = 0, cy = 0;
    SoundEventService::cell_iso_pos(b->fine_col, b->fine_row, cx, cy);
    r.lis.x = static_cast<float>(cx + x_off);
    r.lis.y = static_cast<float>(cy - 37);
    b->racket_gang = static_cast<std::int8_t>(r.hg);
}
}  // namespace

// / 0x6DA6D0 @0x6DBAF5-@0x6DBB82: the ack is 8 (rand & 3 == 0) or 49..51; never 9.
GOC_TEST(w51l32_ack_pick_is_8_or_49_51_never_9) {
    W51Rig r;
    if (!w51_rig(r)) { std::printf("  (skipped: no install)\n"); return; }
    std::set<int> seen;
    for (int i = 0; i < 400; ++i) {
        r.w->push_order_bark(static_cast<std::uint32_t>(r.human),
                             goc::core::World::kBarkAckMarker);
        for (const AudioEvent& e : r.step()) {
            seen.insert(e.bark_id);
            r.svc.on_bark_started(0.01);
        }
        r.drain();
    }
    EXPECT(seen.count(8) == 1);
    EXPECT(seen.count(49) == 1 && seen.count(50) == 1 && seen.count(51) == 1);
    EXPECT(seen.count(9) == 0);
    for (int id : seen) EXPECT(id == 8 || (id >= 49 && id <= 51));
}

// In a match a man answers aloud on his own player's PC only.
GOC_TEST(mp15_03_only_my_own_men_are_heard) {
    W51Rig r;
    if (!w51_rig(r)) { std::printf("  (skipped: no install)\n"); return; }
    const int other = r.all()[r.rival].gang;
    EXPECT(r.w->set_human_gangs(static_cast<std::uint8_t>((1u << r.hg) | (1u << other))));
    const auto heard = [&](std::size_t man) {
        int x = 0, y = 0;
        SoundEventService::entity_iso_pos(r.all()[man], x, y);
        r.lis.x = static_cast<float>(x);
        r.lis.y = static_cast<float>(y);
        (void)r.step();
        r.drain();
        r.w->push_order_bark(static_cast<std::uint32_t>(man), 9);
        bool yes = false;
        for (const AudioEvent& e : r.step()) yes |= e.bark_id == 9;
        r.drain();
        return yes;
    };
    r.w->set_local_gang(r.hg);
    EXPECT(heard(r.human) && !heard(r.rival));
    r.w->set_local_gang(other);
    EXPECT(!heard(r.human) && heard(r.rival));
    // Everybody else is heard by both, as before.
    EXPECT(r.w->set_human_gangs(static_cast<std::uint8_t>(1u << r.hg)));
    r.w->set_local_gang(r.hg);
    EXPECT(heard(r.rival));
}

// The ack is once per head, local gang only, nothing while planning.
GOC_TEST(w51l32_street_ack_once_per_head_local_only) {
    W51Rig r;
    if (!w51_rig(r)) { std::printf("  (skipped: no install)\n"); return; }
    goc::game::SimCommands sc(*r.w);
    auto& all = r.all();
    std::vector<std::size_t> people;
    for (std::size_t i = 0; i < all.size() && people.size() < 2; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == r.hg && all[i].raw_tag == 29)
            people.push_back(i);
    if (people.size() < 2) { std::printf("  (skipped: no two crew men)\n"); return; }
    for (std::size_t p : people) {
        all[p].head_index1 = 0;   // each is his own head
        all[p].aboard = false;
    }
    const auto ack_count = [&](const std::vector<std::size_t>& men) {
        (void)r.w->take_raid_barks();
        sc.street_ack(static_cast<std::uint32_t>(r.hg), men, goc::core::OrderKind::GoTo);
        return r.w->take_raid_barks().size();
    };
    EXPECT_EQ(ack_count({people[0], people[0]}), std::size_t{1});   // one head, once
    EXPECT_EQ(ack_count({people[0], people[1]}), std::size_t{2});   // two heads, two acks
    // A rival gang index is not the local gang: no ack.
    (void)r.w->take_raid_barks();
    sc.street_ack(static_cast<std::uint32_t>(r.hg + 1), {people[0]}, goc::core::OrderKind::GoTo);
    EXPECT_EQ(r.w->take_raid_barks().size(), std::size_t{0});
}

// A rival man's order leaving plays no complete bark; the local gang's does.
GOC_TEST(w51l32_rival_order_barks_silent) {
    W51Rig r;
    if (!w51_rig(r)) { std::printf("  (skipped: no install)\n"); return; }
    for (const std::size_t who : {r.rival, r.human}) {
        r.w->orders().clear(who);
        r.drain();
        goc::core::Order o;
        o.kind = goc::core::OrderKind::GuardLocation;
        o.dest_col = r.all()[who].fine_col;
        o.dest_row = r.all()[who].fine_row;
        r.w->orders().assign(who, o);
        (void)r.step();
        r.w->orders().clear(who);
        bool guard = false;
        for (const AudioEvent& e : r.step()) guard = guard || e.bark_id == 24;
        if (who == r.rival)
            EXPECT(!guard);
        else
            EXPECT(guard);
        r.drain();
    }
}

// The racket-flip sweep barks Extort + OkWeak for the human gang only.
GOC_TEST(w51l32_rival_racket_flip_silent) {
    W51Rig r;
    if (!w51_rig(r)) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::Cell* a = w51_racket_cell(r);
    EXPECT(a != nullptr);
    if (!a) return;
    a->racket_gang = static_cast<std::int8_t>(r.all()[r.rival].gang);
    EXPECT(r.step().empty());   // a rival's flip
    r.drain();
    goc::core::Cell* b = w51_racket_cell(r);
    EXPECT(b != nullptr);
    if (!b) return;
    w51_flip_racket(r, b, 0);
    const auto ev = r.step();
    EXPECT_EQ(ev.size(), std::size_t{1});
    if (!ev.empty()) EXPECT(ev[0].bark_id >= 25 && ev[0].bark_id <= 28);
}

// / 0x4D9FB0: the arrest flip itself queues no coin-flip 64 / 48 (the core
// pushes them at the reaction, local gang only).
GOC_TEST(w51l32_arrest_flip_has_no_coin_flip_bark) {
    W51Rig r;
    if (!w51_rig(r)) { std::printf("  (skipped: no install)\n"); return; }
    for (const std::size_t who : {r.rival, r.human}) {
        r.all()[who].arrested = false;
        (void)r.step();
        r.all()[who].arrested = true;
        for (const AudioEvent& e : r.step()) EXPECT(e.bark_id != 64 && e.bark_id != 48);
        r.all()[who].arrested = false;
        (void)r.step();
        r.drain();
    }
}

// / 0x6ABEA0 L18: while a bark streams every new call is dropped.
GOC_TEST(w51l32_speech_drops_calls_while_streaming) {
    W51Rig r;
    if (!w51_rig(r)) { std::printf("  (skipped: no install)\n"); return; }
    w51_push(r, 25);
    EXPECT_EQ(r.step().size(), std::size_t{1});
    r.svc.on_bark_started(2.0);
    EXPECT(r.svc.speech_streaming());
    w51_push(r, 29);   // refused: the handle is busy
    EXPECT(r.step().empty());
    EXPECT_EQ(r.svc.queued_speech(), std::size_t{1});   // only the playing slot 0
    for (int i = 0; i < 12; ++i) EXPECT(r.step().empty());   // 29 never plays
}

// / 0x6ABEA0: slot 0 keeps the first call; a second call before the pump
// cannot replace it. The sample is flat (0x403995 flags 0).
GOC_TEST(w51l32_speech_first_call_keeps_slot0_and_is_flat) {
    W51Rig r;
    if (!w51_rig(r)) { std::printf("  (skipped: no install)\n"); return; }
    w51_push(r, 25);
    w51_push(r, 29);   // slot 0 is taken: dropped
    const auto ev = r.step();
    EXPECT_EQ(ev.size(), std::size_t{1});
    if (!ev.empty()) {
        EXPECT_EQ(ev[0].bark_id, 25);
        EXPECT(ev[0].left == 1.0f && ev[0].right == 1.0f);
    }
    r.svc.on_bark_started(0.01);
    r.drain();
}

// / 0x6AC400: one call = two samples; the second plays one pump after the
// first ends with NO distance test (the camera may have left).
GOC_TEST(w51l32_speech_one_call_two_samples_second_has_no_distance_gate) {
    W51Rig r;
    if (!w51_rig(r)) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::Cell* b = w51_racket_cell(r);
    EXPECT(b != nullptr);
    if (!b) return;
    w51_flip_racket(r, b, 0);
    auto ev = r.step();
    EXPECT_EQ(ev.size(), std::size_t{1});
    if (ev.empty()) return;
    EXPECT(ev[0].bark_id >= 25 && ev[0].bark_id <= 28);
    r.svc.on_bark_started(0.4);
    r.lis.x += 5000.0f;                 // the camera leaves
    EXPECT(r.step().empty());           // still streaming (0.15 left)
    EXPECT(r.step().empty());           // done: slot 0 is freed on this pump
    ev = r.step();                      // the next pump starts slot 1
    EXPECT_EQ(ev.size(), std::size_t{1});
    if (!ev.empty()) EXPECT(ev[0].bark_id >= 52 && ev[0].bark_id <= 55);
}

// / 0x6AC400 L60: slot 0 at d = 535 plays nothing and deletes all three
// slots; at d = 534 it plays.
GOC_TEST(w51l32_speech_far_first_sample_drops_the_exchange) {
    for (const int off : {535, 534}) {
        W51Rig r;
        if (!w51_rig(r)) { std::printf("  (skipped: no install)\n"); return; }
        goc::core::Cell* b = w51_racket_cell(r);
        EXPECT(b != nullptr);
        if (!b) return;
        w51_flip_racket(r, b, off);
        const auto ev = r.step();
        if (off == 535) {
            EXPECT(ev.empty());
            EXPECT_EQ(r.svc.queued_speech(), std::size_t{0});
        } else {
            EXPECT_EQ(ev.size(), std::size_t{1});
        }
    }
}

// Stop-all keeps the speech; a speed change only refuses NEW calls; pausing holds
// the pump.
GOC_TEST(w51l32_speech_survives_speed_pause_and_stop_all) {
    W51Rig r;
    if (!w51_rig(r)) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::Cell* b = w51_racket_cell(r);
    EXPECT(b != nullptr);
    if (!b) return;
    w51_flip_racket(r, b, 0);
    auto ev = r.step();
    EXPECT_EQ(ev.size(), std::size_t{1});
    r.svc.on_bark_started(0.3);
    r.svc.stop_all();   // 0x6ABA70 never touches +0x2804..+0x281E
    EXPECT(r.svc.speech_streaming());
    EXPECT_EQ(r.svc.queued_speech(), std::size_t{2});
    r.lis.speed_mult = 10;   // fast-forward: only NEW calls are refused
    w51_push(r, 29);
    r.lis.paused = true;     // 0x709380 runs the stop-all, not the pump
    for (int i = 0; i < 6; ++i) EXPECT(r.step().empty());
    r.lis.paused = false;
    EXPECT(r.step().empty());   // 0.05 s left
    EXPECT(r.step().empty());   // done: slot 0 freed
    ev = r.step();
    EXPECT_EQ(ev.size(), std::size_t{1});   // the second sample still plays at speed 10
    if (!ev.empty()) EXPECT(ev[0].bark_id >= 52 && ev[0].bark_id <= 55);
}

// (row fixes): Tail is silent (0x4D4460 has no 0x401F32 site); Run Business and Set
// Up carry no completion bark (one core push at the arrival); Raid's line is Raid1 only
// (0x4D2250 L113 passes the literal 11); Kidnap says OkKidnap 62 at the success beat, not at
// the assignment (0x4D45B0 L765); no kind carries the generic 8 / 9 issue line any more.
GOC_TEST(w51l32_order_bark_rows_match_the_call_sites) {
    using goc::game::order_barks;
    const auto* tail = order_barks(0x1D);
    EXPECT(tail != nullptr && !tail->issue.valid() && !tail->complete.valid());
    EXPECT(!order_barks(0x02)->complete.valid());
    EXPECT(!order_barks(0x09)->complete.valid());
    EXPECT_EQ(static_cast<int>(order_barks(0x15)->complete.count), 1);
    EXPECT_EQ(static_cast<int>(order_barks(0x15)->complete.base), 11);
    EXPECT(!order_barks(0x14)->issue.valid());
    EXPECT_EQ(static_cast<int>(order_barks(0x14)->complete.base), 62);
    for (int k = 0; k < 0x24; ++k) {
        const auto* row = order_barks(static_cast<std::uint8_t>(k));
        if (row == nullptr) continue;
        EXPECT(!(row->issue.base == 8 && row->issue.count == 2));   // the ack is the street's
    }
}

// A car holds the nodes of its three slots at once (0x6A83D0). Every fill
// level of the list, so each growth step is crossed: the later touches leave the first in place.
GOC_TEST(sound_board_make_room_keeps_held_nodes_in_place) {
    goc::game::SoundBoard b;
    using Kind = goc::game::SoundNode::Kind;
    for (std::uint32_t owner = 0; owner < 200; ++owner) {
        if (owner % 3 == 1) (void)b.touch(Kind::Cell, owner, 0, 0, 0);
        b.make_room(3);
        goc::game::SoundNode* nd[3];
        for (std::uint8_t k = 0; k < 3; ++k) nd[k] = &b.touch(Kind::Owner, owner, k, 0, 0);
        for (std::uint8_t k = 0; k < 3; ++k) EXPECT(nd[k] == b.find(Kind::Owner, owner, k));
    }
}
