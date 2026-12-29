// Pages and windows, B74, B75, B93 .. B96, B103, B104, B107, B108, B109, B111, B112, B113, B129, B133, B144.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "game/ui/street_overlays.h"
#include "game/ui/watch_windows.h"
#include "present/views/iso_view.h"
#include "platform/vfs/vfs.h"
#include "game/app_assets.h"
#include "assets/sound_dat.h"
#include "core/orders/orders.h"
#include "core/sim/block_overlays.h"
#include "core/sim/business_rows.h"
#include "core/sim/telegrams.h"
#include "core/sim/world.h"
#include "custom_rig.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/data_file.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx_tables.h"
#include "game/frame_context.h"
#include "game/input_router.h"
#include "game/setup_cover.h"
#include "game/sound_events.h"
#include "game/target_gate.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/map_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/layout_file.h"
#include "game/ui/match_panel.h"
#include "game/ui/msg_reader.h"
#include "game/ui/plan_overlays.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_screen.h"
#include "game/ui/ui_cues.h"
#include "game/ui/verb_picker.h"
#include "game/world_queries.h"
#include "hire_helper.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace book = goc::game::ui::book;
namespace fs = std::filesystem;
namespace ui = goc::game::ui;
using goc::core::OrderKind;
using goc::data::Bytes;
using goctest::CustomRig;
using rev3::BookRig;
using rev3::press;

namespace {
constexpr const char* kSkip = "  (skipped: no install)\n";

std::string swapped(std::string t, const std::string& from, const std::string& to) {
    for (std::size_t at = 0; (at = t.find(from, at)) != std::string::npos; at += to.size()) {
        const bool first = at == 0 || t[at - 1] == '\n';
        if (first) t.replace(at, from.size(), to);
    }
    return t;
}

const ui::PageSpace PS = ui::page_space(640, 480);
struct Shot {
    goc::present::Framebuffer fb; goc::present::Camera cam; goc::game::Selection sel; goc::game::FrameContext fc;
    Shot() : fc{fb, cam, 1, sel} { fb.w = 640; fb.h = 480; fb.px.assign(640u * 480u, goc::assets::Rgba{1, 2, 3, 255}); }
};
void draw(BookRig& r, Shot& s) {
    r.st.map_dirty = true;
    r.screen->map.draw(book::BookPaint{s.fb, PS, r.assets}, -1.0f, -1.0f);
}
bool stage_crew(BookRig& r) {
    const std::size_t row = r.roster_row_with_tag(28);
    if (row == SIZE_MAX) return false;
    const std::size_t lead = r.st.roster[row];
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == r.human() && all[i].raw_tag == 29 && i != lead) {
            r.ent(i).crew_leader_index1 = static_cast<std::uint32_t>(lead) + 1;
            r.st.roster_sel = static_cast<int>(row);
            return true;
        }
    return false;
}
bool arm(BookRig& r, OrderKind kind) {
    for (int cat = 0; cat < 4; ++cat)
        for (int i = 0; i < ui::kVerbCats[cat].count; ++i)
            if (ui::kVerbCats[cat].verbs[i].kind == static_cast<std::uint8_t>(kind)) {
                r.st.book_open = true;
                r.st.book_cat = cat;
                press(r.screen->gang, PS, book::kVerbSlotId0 + i);
                return r.st.order_pending == static_cast<int>(kind);
            }
    return false;
}
// press cell (fc, fr) where the map now stands
bool click(BookRig& r, Shot& s, int fc, int fr) {
    draw(r, s);
    const ui::WidgetRect wr = book::book_map_wrect(r.st, PS);
    const ui::BookMapProj pj = book::book_map_proj(r.st, PS, r.world.grid());
    const float x = static_cast<float>(wr.x) + pj.px_x(ui::book_cell_world(fc)), y = static_cast<float>(wr.y) + pj.px_y(ui::book_cell_world(fr));
    if (x < wr.x + 1 || y < wr.y + 1 || x > wr.x + wr.w - 1 || y > wr.y + wr.h - 1) return false;
    const bool took = r.screen->click(s.fc, x, y);
    r.screen->map.band_step(PS, x, y, x, y, false, false, false);
    return took;
}

// Blocks whose colour in the city plan's two layers is not what the city says now.
int stale_blocks(BookRig& r) {
    const auto& g = *r.world.grid();
    const int h = r.human();
    int wrong = 0;
    for (std::size_t b = 0; b < static_cast<std::size_t>(g.width()) * g.height(); ++b)
        wrong += g.block_security(b) != goc::core::block_security_value(g, b, h, &r.world.entities().all()) ||
                 g.block_hostility(b) != goc::core::block_hostility_value(g, b, h, &r.world.entities().all(), &r.world.gangs());
    return wrong;
}

struct Cues final : ui::UiCues {
    int click = 0;
    void play(ui::UiCue c) override { click += c == ui::UiCue::Click; }
};

struct Ctx {
    goc::core::World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

// Heap-allocated: the World holds raw pointers INTO this struct's table
// members, so Ctx must never move after set_*_table.
std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return nullptr;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

std::size_t find_gangster(goc::core::World& w, std::size_t skip = SIZE_MAX) {
    // Prefer a FIELD unit standing on a walkable cell: the authored sections
    // 6-9 rosters now spawn at scenario start (scenario/victory lane), so the
    // store also carries HQ-interior members whose long walk out of the
    // building would distort these order-executor timings.
    auto& mv = w.movement();
    const auto& all = w.entities().all();
    for (int outdoor = 1; outdoor >= 0; --outdoor) {
        for (int tag : {29, 28, 27, 26, 31}) {
            for (std::size_t i = 0; i < all.size(); ++i) {
                if (i == skip) continue;
                if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive)
                    continue;
                if (all[i].raw_tag != tag) continue;
                if (outdoor && !mv.walkable(all[i].fine_col, all[i].fine_row))
                    continue;
                // Stage this field man with an employer. The gang number alone
                // does not put a Scene1 extra on the 0x663EF0 walk.
                if (!goctest::link_test_man(w, i)) continue;
                return i;
            }
        }
    }
    return SIZE_MAX;
}

}  // namespace

// B74, B75: the group number of a row says what it is, and any first field that is no number is a business.
GOC_TEST(b74_a_translated_business_table) {
    CustomRig rig("b74");
    if (!rig.ok || !rig.city(5)) { std::printf(kSkip); return; }
    const std::string text = goc::data::read_data_file(GOC_GAME_ROOT, "Data\\economics.txt").text;
    std::string german = text;
    german = swapped(german, "Empty Land\t", "Leeres Grundstueck\t");
    german = swapped(german, "Warehouse\t", "Lagerhaus\t");
    german = swapped(german, "Soup kitchen\t", "Suppenkueche\t");
    german = swapped(german, "Residential\t", "Wohnhaus\t");
    german = swapped(german, "Tenement block\t", "Mietskaserne\t");
    german = swapped(german, "City Hall\t", "Rathaus\t");
    // every letter of a row's first field becomes a letter of the Russian code page
    std::string russian;
    for (std::size_t i = 0; i < text.size();) {
        std::size_t e = text.find('\n', i);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(i, e - i);
        if (!line.empty() && line[0] != '#' && line.find("bref") == std::string::npos)
            for (char& c : line) {
                if (c == '\t') break;
                if (c >= 'a' && c <= 'z') c = static_cast<char>(0xE0 + (c - 'a'));
                else if (c >= 'A' && c <= 'Z') c = static_cast<char>(0xC0 + (c - 'A'));
            }
        russian += line + (e < text.size() ? "\n" : "");
        i = e + 1;
    }
    const auto one = goc::data::EconomicsTable::parse(text), two = goc::data::EconomicsTable::parse(german),
               three = goc::data::EconomicsTable::parse(russian);
    EXPECT(one && two && three);
    if (!one || !two || !three) return;
    EXPECT_EQ(two->size(), one->size());
    EXPECT_EQ(three->size(), one->size());
    for (const auto* t : {&*one, &*two, &*three}) {
        rig.world.set_economics_table(t);
        const auto rows = goc::core::BusinessRows::of(*t);
        int lots = 0, rowless = 0, nameless = 0;
        for (const auto& c : rig.world.grid()->cells()) {
            if (c.type < 1 || c.type > 10 || c.type == 5 || c.master_col != 0xFFFF) continue;
            ++lots;
            rowless += rows.row_of(*rig.world.grid(), c) < 0;
            nameless += rig.world.news_cell_name(c.fine_col, c.fine_row, 2).empty();
        }
        std::printf("  %d lots, %d without a row, %d without a name\n", lots, rowless, nameless);
        EXPECT(lots > 0 && rowless == 0);
        EXPECT_EQ(nameless, 0);
    }
    rig.world.set_economics_table(&*one);
}

// B93, B94, B96: the city plan's layers and the book's map start afresh with a new game, whatever the last one left.
GOC_TEST(b93_the_plans_layers_follow_the_game) {
    BookRig r("b93");
    if (!r.load()) { std::printf(kSkip); return; }
    Shot s;
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    r.st.map_zoom = ui::kBookMapPlanLevel;
    r.st.map_layers = 0x80;
    draw(r, s);
    EXPECT_EQ(stale_blocks(r), 0);
    r.st.map_cx = 10807.0f;
    r.st.map_cy = 888.0f;
    EXPECT(r.session->load_scene("Scene5"));
    book::reset_session(r.st);
    book::rebuild_roster(r.st, r.world);
    EXPECT(r.st.map_cx != 10807.0f || r.st.map_cy != 888.0f);
    draw(r, s);
    EXPECT_EQ(stale_blocks(r), 0);
    const int h = static_cast<int>(r.world.grid()->height());
    ui::PlanRowClock::row() = h + 5;   // a taller city's
    draw(r, s);
    EXPECT(ui::PlanRowClock::row() < h);
}

// B95: the press on the chosen man's house after the City Plan took him out of the selection takes him again.
GOC_TEST(b95_the_first_press_on_his_house_takes_him) {
    BookRig r("s27p");
    if (!r.load()) { std::printf(kSkip); return; }
    Shot s;
    EXPECT(stage_crew(r));
    r.st.left_mode = ui::BookLeft::Gang; r.st.right_mode = ui::BookRight::Map;
    // a player who knows many people of the city
    for (auto& e : r.world.entities_mutable().all_mutable()) e.identity_known_mask |= static_cast<std::uint8_t>(1u << r.human());
    r.st.strip_cover = {};
    int found = 0;
    for (const OrderKind kind : {OrderKind::KillPerson, OrderKind::AssaultPerson, OrderKind::BribePerson, OrderKind::Kidnap}) {
        if (!arm(r, kind)) { EXPECT(false); continue; }
        r.st.strip_cover.refresh(r.world);
        const auto* plane = goc::game::target_page_plane(r.st.strip_cover.sites, r.st.order_pending);
        if (!plane) { EXPECT(false); continue; }
        const auto& g = *r.world.grid();
        int done = 0;
        for (int y = 6; y < static_cast<int>(g.fine_height()) - 6 && !done; ++y)
            for (int x = 6; x < static_cast<int>(g.fine_width()) - 6 && !done; ++x) {
                if (!plane->test(x, y)) continue;
                r.st.target_staged = false; r.st.sel_cleared = false; r.st.area_sel.clear();
                r.st.map_zoom = ui::kBookMapRoofLevel;
                r.st.map_cx = ui::book_cell_world(x); r.st.map_cy = ui::book_cell_world(y);
                if (!click(r, s, x, y) || !r.st.target_staged) continue;
                const int tc = r.st.target_fc, tr = r.st.target_fr;
                // back on the City Plan: press the same block
                r.st.map_zoom = ui::kBookMapPlanLevel;
                r.st.map_cx = ui::book_cell_world(x); r.st.map_cy = ui::book_cell_world(y);
                click(r, s, x, y);
                if (r.st.map_zoom != ui::kBookMapRoofLevel || !r.st.sel_cleared) continue;   // the selection is empty
                click(r, s, tc, tr);   // now on the Rooftop: press his house
                EXPECT(r.st.target_staged);
                done = 1;
            }
        found += done;
        r.st.map_zoom = ui::kBookMapPlanLevel;
        press(r.screen->gang, PS, book::kTrayCancelId);
        r.st.order_pending = -1;
    }
    EXPECT(found > 0);
}

// B103: with eight gangs the lower half of each gang button is the switch of gangs five to eight.
GOC_TEST(b103_the_switches_of_gangs_five_to_eight) {
    CustomRig rig("b103");
    if (!rig.ok) { std::printf(kSkip); return; }
    const auto rules = goctest::rules_with({{goc::core::Rule::Gangs, 8}, {goc::core::Rule::People, 500}});
    EXPECT(rig.city(105, &rules));
    Cues cues;
    ui::MsgReader reader(*rig.ctx, cues);
    goc::present::Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(1024u * 768u, goc::assets::Rgba{0, 0, 0, 255});
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    reader.open_on_category(0);
    reader.layout(fc);
    if (reader.inbox.x < 0) {
        reader.draw(fc);
        reader.layout(fc);
    }
    const auto& mutes = rig.world.telegram_feed().gen_mute();
    const auto count = [&] { return std::count(mutes.begin(), mutes.end(), true); };
    for (int c = 0; c < 4; ++c)
        for (const float half : {0.25f, 0.75f}) {
            const auto w = ui::reader_control_rect(ui::kRdGenMuteId0 + c, 1, reader.inbox.body_h);
            const float x = reader.inbox.x + w.x + w.w / 2.0f, y = reader.inbox.y + w.y + w.h * half;
            const auto before = count();
            EXPECT_EQ(reader.help_id_at(fc, x, y), 540 + c);
            EXPECT(reader.click(fc, x, y));
            EXPECT_EQ(count(), before + 1);
        }
}

// B104: 0x72BA90 -> 0x706E30: a new game's street window has nobody selected.
GOC_TEST(b104_nobody_is_selected_in_a_new_game) {
    CustomRig rig("b104");
    if (!rig.ok) { std::printf(kSkip); return; }
    goc::game::WorldQueries wq(rig.world, rig.assets.names_dat ? &*rig.assets.names_dat : nullptr,
                               rig.assets.econ ? &*rig.assets.econ : nullptr);
    ui::RooftopWindow roof{rig.assets};
    ui::CityPlanWindow plan{rig.assets};
    ui::StreetScreen street{rig.world, wq, rig.assets, roof, plan};
    EXPECT(rig.city(105));
    const auto& all = rig.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].gang == 0 && (all[i].raw_tag == 28 || all[i].raw_tag == 29)) street.debug_select(i);
    EXPECT(!street.street_selection_list().empty());
    EXPECT(rig.city(777));
    street.reset();
    EXPECT(street.street_selection_list().empty());
}

// B109: a press that a window took is not the map's, for as long as the button is down.
GOC_TEST(b109_the_mouse_stays_out_of_the_map_under_a_window) {
    BookRig r("b109");
    if (!r.load() || !r.world.grid()) { std::printf(kSkip); return; }
    const auto& grid = *r.world.grid();
    ui::RooftopWindow rooftop{r.assets};
    ui::CityPlanWindow plan{r.assets};
    ui::StreetScreen street{r.world, *r.wq, r.assets, rooftop, plan};
    goc::present::Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(1024u * 768u, goc::assets::Rgba{0, 0, 0, 255});
    goc::present::Camera cam;
    goc::game::Selection sel;
    const auto frame = [&](float x, float y, bool left, bool right) {
        goc::platform::InputFrame in;
        in.mouse_x = in.click_x = x;
        in.mouse_y = in.click_y = y;
        in.lmb_down = left;
        in.rmb_down = right;
        goc::game::FrameContext fc{fb, cam, 1, sel};
        street.view_input(fc, goc::game::ActionFrame::route(in), in, false, true, true, 0.016, false, true);
    };
    plan.open(grid, 48 * static_cast<int>(grid.fine_width()), 48 * static_cast<int>(grid.fine_height()), fb.w, fb.h, 1, 1);
    frame(500, 400, false, false);
    frame(500, 400, true, false);
    EXPECT(plan.label().empty());
    const int cx = plan.cam_x(), cy = plan.cam_y();
    frame(500, 400, false, false);
    for (const float d : {0.0f, 40.0f, 80.0f}) frame(500 - d, 400 - d / 2, false, true);
    EXPECT(plan.cam_x() == cx && plan.cam_y() == cy);
}

// B111 (recode-only): a private line whose reader has left is sent to nobody.
GOC_TEST(b111_a_private_line_waits_for_another_reader) {
    ui::ChatBox chat;
    goc::platform::InputFrame in;
    in.keys = {goc::platform::Key::F10};
    in.text = "Bo is weak";
    (void)chat.input(in, 0b0110);
    EXPECT_EQ(chat.to(), 2);
    const auto enter = [&] {
        goc::platform::InputFrame go;   // the box takes the key out of the frame
        go.enter = true;
        return chat.input(go, 0b0010);
    };
    EXPECT(enter().empty());
    EXPECT(chat.text() == "Bo is weak" && chat.to() == 2);
    goc::platform::InputFrame all;
    all.keys = {goc::platform::Key::F12};
    (void)chat.input(all, 0b0010);
    EXPECT(enter() == "Bo is weak");
    EXPECT_EQ(chat.to(), -1);
}

// B113: the volume pages divide by the two travels.
GOC_TEST(b113_a_layout_file_cannot_take_the_knobs_travel_away) {
    for (const char* line : {"kOptKnobTravel6 = 0\n", "kOptKnobTravel8 = 0\n"}) {
        const auto r = ui::apply_layout_text(line);
        EXPECT(r.applied == 0 && r.errors.size() == 1);
    }
}

// B129: 0x6A5E40 is a policeman's: a kidnapper neither shouts "Freeze!" nor has a siren.
GOC_TEST(b129_a_kidnapper_is_no_policeman) {
    auto ctx = scene1();
    if (!ctx) { std::printf(kSkip); return; }
    auto& w = ctx->w;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const std::size_t thug = find_gangster(w);
    std::size_t vict = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && vict == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].raw_tag == 16) vict = i;
    EXPECT(thug != SIZE_MAX && vict != SIZE_MAX);
    if (thug == SIZE_MAX || vict == SIZE_MAX) return;
    all[vict].gang = (all[thug].gang + 1) % 4;
    all[vict].raw_tag = 26;
    all[vict].type_index = 26;
    bool placed = false;
    for (int dy = -2; dy <= 2 && !placed; ++dy)
        for (int dx = -2; dx <= 2 && !placed; ++dx)
            if ((dx || dy) && w.movement().walkable(all[thug].fine_col + dx, all[thug].fine_row + dy)) {
                all[vict].fine_col = static_cast<std::uint16_t>(all[thug].fine_col + dx);
                all[vict].fine_row = static_cast<std::uint16_t>(all[thug].fine_row + dy);
                placed = true;
            }
    auto dat = goc::assets::SoundDat::load((fs::path(GOC_GAME_ROOT) / "Sound" / "Sound.dat").string());
    goc::game::SoundEventService svc;
    svc.set_pan_curve(goc::game::PanCurve::synthetic());
    svc.set_sound_dat(dat ? &*dat : nullptr);
    goc::game::SoundListener lis;
    const auto at = [&] {
        int x = 0, y = 0;
        goc::game::SoundEventService::entity_iso_pos(all[thug], x, y);
        lis.x = static_cast<float>(x);
        lis.y = static_cast<float>(y);
    };
    at();
    (void)svc.update(w, lis, 0.05);
    goc::core::Order o;
    o.kind = OrderKind::Kidnap;
    o.target_index1 = static_cast<std::uint32_t>(vict) + 1;
    w.orders().clear(thug);
    w.orders().assign(thug, o);
    int held = 0, freeze = 0, siren = 0;
    for (int t = 0; t < 6000; ++t) {
        w.debug_run_ticks(1);
        at();
        for (const auto& ev : svc.update(w, lis, 0.03))
            if (ev.type == goc::game::AudioEvent::Type::Bark) {
                freeze += ev.bark_id == 10;
                svc.on_bark_started(1.0);
            }
        held += all[vict].arrested;
        for (const auto& lw : svc.loops()) siren += lw.sample == goc::game::kSampleSirenPrecinct && lw.entity == static_cast<std::uint32_t>(thug);
        const auto* q = w.orders().queue(thug);
        if (!q || !q->current() || q->current()->kind != OrderKind::Kidnap) break;
    }
    std::printf("  the victim was led for %d ticks\n", held);
    EXPECT(held > 0);
    EXPECT(freeze == 0 && siren == 0);
}

// B133: a reset leaves no line waiting for the next game.
GOC_TEST(b133_no_voice_line_from_the_last_game) {
    auto ctx = scene1();
    if (!ctx) { std::printf(kSkip); return; }
    auto& w = ctx->w;
    goc::game::SoundEventService svc;
    svc.set_pan_curve(goc::game::PanCurve::synthetic());
    goc::game::SoundListener lis;
    (void)svc.update(w, lis, 0.05);
    for (auto& c : const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!c.is_business() || c.racket_gang >= 0) continue;
        int x = 0, y = 0;
        goc::game::SoundEventService::cell_iso_pos(c.fine_col, c.fine_row, x, y);
        lis.x = static_cast<float>(x);
        lis.y = static_cast<float>(y);
        c.racket_gang = static_cast<std::int8_t>(w.local_gang());
        break;
    }
    for (int t = 0; t < 3; ++t)
        for (const auto& ev : svc.update(w, lis, 0.05))
            if (ev.type == goc::game::AudioEvent::Type::Bark) svc.on_bark_started(1.5);
    EXPECT(svc.queued_speech() > 0 || svc.speech_streaming());
    svc.reset();
    EXPECT(svc.queued_speech() == 0 && !svc.speech_streaming());
}

// B131: 0x68E120: who waits for the rest of his team says so, on the way to the meeting point and there.
GOC_TEST(b131_a_man_who_waits_for_his_team_says_so) {
    BookRig r("b131");
    if (!r.load()) { std::printf("  (skipped: no install)\n"); return; }
    const auto& all = r.world.entities().all();
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lt == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == r.human() && all[i].raw_tag == 28) lt = i;
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    for (const OrderKind kind : {OrderKind::GoTo, OrderKind::GuardPosition}) {
        goc::core::Order o;
        o.kind = kind;
        o.dest_col = all[lt].fine_col;
        o.dest_row = all[lt].fine_row;
        o.flags = goc::core::kOrderReport | goc::core::kOrderCopy80 | goc::core::kOrderHandedBack;
        r.world.orders().clear(lt);
        r.world.orders().assign(lt, o);
        EXPECT(r.wq->order_band_text(lt) == "Waiting for hoods");
    }
}

// B108, B112: a chat line or a question that is too long goes on in another row; nothing of it is lost.
GOC_TEST(b108_long_lines_go_on_in_the_next_row) {
    const goc::platform::Vfs vfs{std::filesystem::path(GOC_GAME_ROOT)};
    goc::game::AppAssets a;
    if (!a.load(vfs) || !a.ui_font) { std::printf("  (skipped: no install)\n"); return; }
    const auto& font = *a.ui_font;
    const std::string line = "Salvatore Castellano (to you): Let us make peace this week and hit the Westside gang together, they have only nine hoods left there";
    for (const std::string& text : {line, std::string("Anna Smith, Bo Jones, Carl Brown did not come back."), std::string(80, 'W'), std::string("short"), std::string()})
        for (const int width : {252, 288, 600}) {
            const auto rows = goc::game::ui::break_rows(font, text, width, 1.0f);
            EXPECT(!rows.empty());
            std::string all, plain;
            for (const auto& r : rows) {
                EXPECT(font.text_width(r, 1.0f) <= width);
                all += r;
            }
            std::erase(all, ' ');
            plain = text;
            std::erase(plain, ' ');
            EXPECT_EQ(all, plain);
        }
    EXPECT(goc::game::ui::break_rows(font, line, 288, 1.0f).size() >= 3);
    EXPECT_EQ(goc::game::ui::break_rows(font, "short", 288, 1.0f).size(), std::size_t{1});
}

// B44: Clear Tagged Windows closes each window as its own box does (0x4A8C90), so every man loses his mark.
GOC_TEST(b44_all_windows_closed_all_marks_gone) {
    BookRig r("b44");
    if (!r.load() || !r.world.grid()) { std::printf(kSkip); return; }
    ui::WatchWindows windows{r.world, r.assets, *r.wq, r.session->view};
    std::vector<std::size_t> marked;
    windows.scatter_mark = [&](std::size_t who, bool on) {
        if (on) marked.push_back(who);
        else std::erase(marked, who);
    };
    const auto& all = r.world.entities().all();
    int opened = 0;
    for (std::size_t i = 0; i < all.size() && opened < 3; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].on_map() && all[i].gang >= 0)
            opened += windows.open(static_cast<std::uint32_t>(i) + 1, 1024, 768, 1);
    EXPECT_EQ(opened, 3);
    EXPECT_EQ(marked.size(), std::size_t{3});
    windows.close_all();
    EXPECT(windows.wins.empty());
    EXPECT(marked.empty());
}

// B107: a "Week has ended" box that was moved stays inside the picture when the program's window gets smaller.
GOC_TEST(b107_a_moved_box_stays_in_a_smaller_picture) {
    BookRig r("b107");
    if (!r.load()) { std::printf(kSkip); return; }
    ui::WeekEndWindow box{r.assets};
    box.state.active = true;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    const auto size = [&](int w, int h) {
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(w) * h, goc::assets::Rgba{0, 0, 0, 255});
    };
    int x = 0, y = 0, cw = 0, ch = 0;
    size(1280, 1024);
    box.origin(fb, 1, x, y);
    box.client_size(cw, ch);
    goc::platform::InputFrame in;
    in.lmb_down = in.clicked = true;   // by its title to the lower right corner
    in.mouse_x = in.click_x = static_cast<float>(x + 60);
    in.mouse_y = in.click_y = static_cast<float>(y + 10);
    (void)box.update(fc, in, false);
    in.clicked = false;
    in.mouse_x = 1270;
    in.mouse_y = 1000;
    (void)box.update(fc, in, false);
    in.lmb_down = false;
    (void)box.update(fc, in, false);
    box.origin(fb, 1, x, y);
    EXPECT(x > 640 && y > 480);
    size(640, 480);
    (void)box.update(fc, in, false);
    box.origin(fb, 1, x, y);
    std::printf("  now at %d,%d, %d x %d\n", x, y, cw, ch);
    EXPECT(x >= 0 && x + cw <= 640);
    EXPECT(y >= 0 && y + ch <= 480);
}

// B144: the front end draws Menu\\Faces, heads and clothes, on its pages' one colour table (0x53F770 copies bytes). The
// clothes of a boss were made over for that table with the heads (all of 10 August 1998), so he looks as in the game.
GOC_TEST(b144_a_boss_wears_the_same_suit_in_the_menu_as_in_the_game) {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets a;
    if (!a.load(vfs) || !a.heads_cat || !a.heads_cat_640) { std::puts("  (skipped)"); return; }
    double worst = 0;
    for (std::uint32_t head = 0; head < 60; ++head) {
        if (head == 19 || head == 31 || head == 49 || head == 58) continue;   // another hair colour in Menu\\Faces
        for (std::uint32_t seed = 0; seed < 24; ++seed) {
            goc::assets::Appearance ap;
            ap.head = head;
            ap.outfit_class = 3;
            ap.seed = seed;
            const goc::assets::Sprite m = a.heads_cat->compose(ap, 64), g = a.heads_cat_640->compose(ap, 64);
            EXPECT(m.pixels.size() == 64u * 64u && g.pixels.size() == m.pixels.size());
            if (g.pixels.size() != m.pixels.size()) return;
            double sum = 0;
            std::size_t n = 1;
            for (std::size_t i = 0; i < m.pixels.size(); ++i) {
                const auto &p = m.pixels[i], &q = g.pixels[i];
                if (p.a == 0 || q.a == 0) continue;
                sum += std::abs(p.r - q.r) + std::abs(p.g - q.g) + std::abs(p.b - q.b);
                n += 3;
            }
            worst = std::max(worst, sum / static_cast<double>(n));   // the mean distance of a colour channel
        }
    }
    std::printf("  farthest apart: %.1f\n", worst);
    EXPECT(worst < 13.0);
}
