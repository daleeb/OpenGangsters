// L47 (ui_book) pins: 299 setup ring frame + Objectives columns, tip
// measure, face arms, portrait banks, star table, populate rows.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/entity/person_class.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/book/book_paint.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace book = goc::game::ui::book;

namespace {

bool load_sections(const char* sub, const char* file, std::vector<goc::data::Section>& secs) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / sub / file, std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::parse_sections(goc::data::decompress(raw), secs);
    return !secs.empty();
}

bool load_scene1(goc::core::World& w) {
    std::vector<goc::data::Section> secs;
    return load_sections("Scenarios", "Scene1.dat", secs) && w.load(secs) && w.grid();
}

bool same_px(const goc::assets::Sprite& a, const goc::assets::Sprite& b) {
    if (a.w != b.w || a.h != b.h || a.pixels.size() != b.pixels.size()) return false;
    for (std::size_t i = 0; i < a.pixels.size(); ++i)
        if (a.pixels[i].r != b.pixels[i].r || a.pixels[i].g != b.pixels[i].g ||
            a.pixels[i].b != b.pixels[i].b || a.pixels[i].a != b.pixels[i].a)
            return false;
    return true;
}

}  // namespace

// A scenario start samples the loaded city as the ring's first frame (0x450F80
// @0x456AE3 `0x43B370`), replacing the file's row 0 (stock mgr200 = 1); the frame carries the
// six fields and a power share summing to 100.
GOC_TEST(w51_298_scenario_start_has_one_setup_frame) {
    goc::core::World w;
    if (!load_scene1(w)) { std::puts("  (skipped: no install)"); return; }
    EXPECT_EQ(w.history().size(), 1u);
    const auto& s = w.history().back();
    EXPECT(!s.gang_power.empty());
    long long sum = 0;
    for (std::size_t g = 0; g < s.gang_power.size(); ++g) {
        sum += s.gang_power[g];
        if (!w.gangs()[g].active) continue;
        EXPECT_EQ(s.gang_assets[g], static_cast<long long>(w.gang_wealth_rating(g)));
        EXPECT_EQ(s.gang_territory[g], w.grid()->claimed_blocks(static_cast<int>(g)));
    }
    EXPECT_EQ(sum, 100LL);
    EXPECT(w.history().back().gang_assets[0] != 9738);   // the file's row 0 sample
}

// A save (0x657D90) does not sample: the file's frames stand.
GOC_TEST(w51_298_save_dialect_has_no_setup_frame) {
    std::vector<goc::data::Section> secs;
    if (!load_sections("Tutorials", "Tutorial3.dat", secs)) { std::puts("  (skipped)"); return; }
    goc::core::World w;
    EXPECT(w.load(secs, /*save_dialect=*/true));
    if (!w.grid()) return;
    w.apply_retail_overlay();
    EXPECT_EQ(w.history().size(), 2u);
}

// 0x6A36C0 counts the empty line after a trailing newline; the width grows until the
// whole name fits one line (strictly).
GOC_TEST(w51_300_tip_trailing_newline_is_a_line) {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets a;
    if (!a.load(vfs) || !a.ui_font) { std::puts("  (skipped: no install)"); return; }
    const goc::game::SprFont& f = *a.ui_font;
    const std::string name = "Tony \"The Fish\" Bianchi";
    const book::TipLayout t = book::tip_measure(f, name + "\n");
    EXPECT_EQ(t.lines.size(), 2u);
    if (t.lines.size() == 2) {
        EXPECT_EQ(t.lines[0], name);
        EXPECT(t.lines[1].empty());
        EXPECT(f.text_width(name) < t.w);   // strictly: a line ending in a newline wraps on >=
    }
    // A set team name: two lines of text, no empty tail.
    const book::TipLayout u = book::tip_measure(f, name + "\nThe Crew");
    EXPECT_EQ(u.lines.size(), 2u);
    EXPECT_EQ(book::tip_measure(f, "").lines.size(), 0u);
}

// 0x53D690's outfit switch.
GOC_TEST(w51_302_outfit_arms_0x53D690) {
    goc::core::Entity e;
    e.id = 7;
    EXPECT_EQ(book::person_outfit_class(e, 28, nullptr, nullptr), 2);   // odd id -> 2
    e.id = 8;
    EXPECT_EQ(book::person_outfit_class(e, 29, nullptr, nullptr), 1);   // even id -> 1
    e.hoods_txt = true;
    EXPECT_EQ(book::person_outfit_class(e, 29, nullptr, nullptr), 3);   // bit 22 -> 3
    EXPECT_EQ(book::person_outfit_class(e, 30, nullptr, nullptr), 3);   // the command (class 30)
    EXPECT_EQ(book::person_outfit_class(e, 31, nullptr, nullptr), 0);   // a 0x284 lieutenant
    EXPECT_EQ(book::person_outfit_class(e, 0x0F, nullptr, nullptr), 6);   // no home cell
    // Context-free form: parity reversed against the earlier pin, id odd -> 2.
    EXPECT_EQ(book::person_outfit_class(static_cast<std::uint8_t>(0x1C), 7u), 2);
    EXPECT_EQ(book::person_outfit_class(static_cast<std::uint8_t>(0x1D), 8u), 1);
    // The command is class 30 whatever raw tag the recode spawned him under.
    goc::core::GangCommands cmds{};
    cmds[0] = 5;
    goc::core::Entity boss;
    boss.raw_tag = 31;
    boss.gang = 0;
    EXPECT_EQ(goc::core::person_class(boss, 5, &cmds), 30);
}

// The face is +0x24 whatever it holds; a type-3 home's Clothes byte; Hoods.txt men.
GOC_TEST(w51_302_scene1_faces_and_clothes) {
    goc::core::World w;
    if (!load_scene1(w)) { std::puts("  (skipped: no install)"); return; }
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets a;
    if (!a.load(vfs) || !a.heads_cat_640) { std::puts("  (skipped)"); return; }
    goc::core::Entity z;
    z.face_bits = 0;
    const auto ap = book::person_appearance(*a.heads_cat_640, z, 0);
    EXPECT_EQ(ap.head, 0u);
    EXPECT_EQ(ap.hair, 0u);
    EXPECT_EQ(ap.eyes, 0u);
    EXPECT_EQ(ap.nose, 0u);
    EXPECT_EQ(ap.mouth, 0u);
    // Hoods.txt men: Scene1's section-15 hood records carry the bit.
    int hoods = 0;
    for (const auto& e : w.entities().all())
        if (e.hoods_txt) ++hoods;
    EXPECT(hoods > 0);
    // Clothes parsed: every legal record's byte is a wardrobe class 0..10.
    const auto* es = w.econ_state();
    EXPECT(es != nullptr);
    if (!es) return;
    int nonzero = 0;
    for (const auto& r : es->records) {
        EXPECT(r.clothes >= 0 && r.clothes <= 10);
        if (r.clothes != 0) ++nonzero;
    }
    EXPECT(nonzero > 0);
    // A man whose home is a type-3 master reads that kind's Clothes byte.
    const goc::core::CityGrid& g = *w.grid();
    for (const auto& c : g.cells()) {
        if (c.type != 3 || c.biz_kind >= es->records.size()) continue;
        goc::core::Entity m;
        m.id = 2;
        m.home_col = static_cast<std::uint8_t>(c.fine_col);
        m.home_row = static_cast<std::uint8_t>(c.fine_row);
        if (c.fine_col > 255 || c.fine_row > 255) continue;
        EXPECT_EQ(book::person_outfit_class(m, 0x0F, &g, es), es->records[c.biz_kind].clothes);
        break;
    }
}

// The 640 rung composes the Interface\640 bank; the popup plate is that bank at 64
// whatever rung the book is on.
GOC_TEST(w51_303_book_640_uses_interface_640_faces) {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets a;
    if (!a.load(vfs) || !a.heads_cat_640 || !a.heads_cat) { std::puts("  (skipped)"); return; }
    goc::core::Entity e;
    e.id = 11;
    e.face_bits = 0x1A2;
    book::BookState st;
    st.face_hi = false;
    const auto* pt = book::person_portrait(st, a, e, 5);
    EXPECT(pt != nullptr);
    if (!pt) return;
    const goc::assets::Sprite want =
        a.heads_cat_640->compose(book::person_appearance(*a.heads_cat_640, e, 5), 64);
    EXPECT_EQ(pt->w, 64);
    EXPECT(same_px(*pt, want));
    // The same appearance on the Menu art (the front end's) is not the book's pixels.
    const goc::assets::Sprite menu =
        a.heads_cat->compose(book::person_appearance(*a.heads_cat, e, 5), 64);
    EXPECT(!same_px(menu, want));
    // The popup plate: 64 x 64 from the 640 bank even with the book on the hi rung.
    book::BookState hi_st;
    hi_st.face_hi = true;
    const auto* pp = book::popup_portrait(hi_st, a, e, 5);
    EXPECT(pp != nullptr);
    if (pp) {
        EXPECT_EQ(pp->w, 64);
        EXPECT(same_px(*pp, want));
    }
}

// The 16-entry table, then retail's stack frame (open path).
GOC_TEST(w51_305_star_index_and_frame_bytes) {
    using goc::game::ui::occ_half_stars;
    EXPECT_EQ(occ_half_stars(63, 63), 10);
    EXPECT_EQ(occ_half_stars(0, 0), 1);
    EXPECT_EQ(occ_half_stars(125, 96), 0);    // Scene10's man: index 27 = the top byte of 0x752F0B
    EXPECT_EQ(occ_half_stars(64, 64), 0x5C);  // sum 128 -> index 16 = the return address 0x6B095C
    EXPECT_EQ(occ_half_stars(79, 79), 0);     // sum 158 -> index 19
    EXPECT_EQ(occ_half_stars(108, 108), 0);   // sum 216 -> index 27
}

// The populate snapshot and its triggers; the rows after Security.
GOC_TEST(w51_306_status_market_rows) {
    goc::core::World w;
    if (!load_scene1(w)) { std::puts("  (skipped: no install)"); return; }
    goc::game::WorldQueries q(w, nullptr, nullptr);
    const goc::core::Economy* eco = w.economy();
    EXPECT(eco != nullptr);
    if (!eco) return;
    int checked = 0;
    for (const auto& c : w.grid()->cells()) {
        if (c.type != 3 || c.master_col != 0xFFFF || !q.biz_known(&c) || c.vacant) continue;
        const goc::game::BizSnap sn = q.biz_populate(&c);
        EXPECT(sn.valid && sn.market_row);
        EXPECT_EQ(sn.market_ratio, eco->demand_ratio(c.biz_kind));
        EXPECT_EQ(sn.setting_up, c.works_state == 4);
        EXPECT_EQ(sn.trading, (c.order_flags & 0x40) == 0);
        EXPECT(!q.biz_snap_stale(sn, &c));
        goc::game::BizSnap moved = sn;
        moved.works = static_cast<std::uint8_t>(sn.works + 1);
        EXPECT(q.biz_snap_stale(moved, &c));   // 0x6B3DE0: the works state differs
        goc::game::CellInfo info;
        info.is_business = true;
        info.type = 3;
        const auto body = q.biz_body_lines(info, &c, nullptr, 216, &sn);
        std::size_t st_row = body.size();
        for (std::size_t i = 0; i < body.size(); ++i)
            if (body[i].text == "Status:") st_row = i;
        if (st_row < body.size() && st_row >= 1) {
            EXPECT(body[st_row - 1].text.empty());   // the Security row's extra "\n"
            const std::string& v = body[st_row].value;
            EXPECT(v == "Setting up" || v == "Trading" || v == "Closed");
            EXPECT(st_row + 1 < body.size() && body[st_row + 1].text == "Market:");
            ++checked;
        }
        if (checked >= 3) break;
    }
    EXPECT(checked > 0);
}
