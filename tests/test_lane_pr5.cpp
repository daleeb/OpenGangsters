// (player report 2026-12-05): the Clipboard's Officials > police chief row was
// empty. Retail 0x502830 (called from 0x4FE990 L732) puts the police force's embedded person
// (city+0x29C + 0x48, class 33) alone on list 1 and first on list 7 (the force walk after him),
// his vt+0x3C 0x5A3C10 tick on each; list 8 is the local command's lawyer's payroll and list 9
// the force men with 0x51B550 (+0x90 bit 4+g). The chief's identity is 0x56D040's opening
// (0x5D1FB0, the man bit, the male names, 0x666CC0), re-rolled by 0x56CE80 at a replacement, and
// rides the save (GOCS v191).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/police/payroll.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/ui/book/clipboard_panel.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {

using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;
namespace book = goc::game::ui::book;

constexpr const char* kSkip = "  (no install - skip)\n";

bool same_identity(const World::OfficialPerson& a, const World::OfficialPerson& b) {
    return a.ethnic == b.ethnic && a.first == b.first && a.second == b.second &&
           a.female == b.female && a.face_bits == b.face_bits && a.sprite_row == b.sprite_row;
}

void print_identity(const char* what, const World& w) {
    const World::OfficialPerson p = w.official_person(World::kOfficialPoliceChief);
    std::string f, s;
    const bool named = w.official_name(World::kOfficialPoliceChief, f, s);
    std::printf("  %s: ethnic %u first %u second %u female %u face 0x%X row %u -> %s\n", what,
                p.ethnic, p.first, p.second, p.female, p.face_bits, p.sprite_row,
                named ? (f + " " + s).c_str() : "(no name)");
}

int chief_rows(const std::vector<goc::game::ui::book::ClipRow>& rows) {
    int n = 0;
    for (const auto& r : rows)
        if (r.official == book::kClipOfficialChief && r.ent == SIZE_MAX) ++n;
    return n;
}

const goc::game::ui::book::ClipRow* chief_row(const std::vector<goc::game::ui::book::ClipRow>& rows) {
    for (const auto& r : rows)
        if (r.official == book::kClipOfficialChief && r.ent == SIZE_MAX) return &r;
    return nullptr;
}

bool generate(rev3::BookRig& r) {
    if (!r.assets_ok || !r.assets.names_dat) return false;
    if (!r.session->generate_scene(7, 1, 1, "L. Test")) return false;
    r.st.open = true;
    return true;
}

}  // namespace

// A generated city: the chief is rolled the 0x56D040 way (a man, his names from his group's male
// pool, his face one of his group's male heads) and is list 1 alone and on list 7 with the force.
GOC_TEST(pr5_chief_alone_on_list1_and_on_list7_generated) {
    rev3::BookRig r("pr5_gen");
    if (!generate(r)) {
        std::printf(kSkip);
        return;
    }
    const World& w = r.world;
    print_identity("generated chief", w);
    const World::OfficialPerson p = w.official_person(World::kOfficialPoliceChief);
    std::string first, sur;
    EXPECT(w.official_name(World::kOfficialPoliceChief, first, sur));
    EXPECT(!first.empty() && !sur.empty());
    EXPECT_EQ(static_cast<int>(p.female), 0);   // 0x56D040 @0x56D06C: +0x28 &= ~1
    const goc::data::NamesDat& names = *r.assets.names_dat;
    for (const int post : {World::kOfficialMayor, World::kOfficialFbiHead}) {
        const auto who = w.official_person(post);
        EXPECT_EQ(who.female, 0);
        EXPECT(who.ethnic < names.groups().size());
        if (who.ethnic >= names.groups().size()) continue;
        const auto& group = names.groups()[who.ethnic];
        EXPECT(who.first < group.male.size());
        EXPECT(who.second < group.surname.size());
    }
    EXPECT(p.ethnic < names.groups().size());
    if (p.ethnic < names.groups().size()) {
        const auto& g = names.groups()[p.ethnic];
        EXPECT(p.first < g.male.size());
        EXPECT(p.second < g.surname.size());
    }
    const goc::core::PersonLookTables& looks = w.appearance_tables();
    if (looks.ready() && p.ethnic < looks.categories.size()) {
        bool in_group = false;
        for (const std::uint32_t f : looks.categories[p.ethnic].male)
            if ((f & 0x3Fu) == (p.face_bits & 0x3Fu)) in_group = true;
        EXPECT(in_group);
        EXPECT(p.sprite_row != 0);
    }

    const auto l1 = book::clipboard_people(r.bx(), 1);
    EXPECT_EQ(l1.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(chief_rows(l1), 1);
    if (!l1.empty()) {
        EXPECT_EQ(l1[0].first, first);
        EXPECT_EQ(l1[0].sur, sur);
        EXPECT(!l1[0].tick);
    }
    const auto l7 = book::clipboard_people(r.bx(), 7);
    EXPECT_EQ(chief_rows(l7), 1);
    int force = 0;
    for (const auto& row : l7)
        if (row.ent != SIZE_MAX) {
            const Entity& e = w.entities().all()[row.ent];
            EXPECT(e.raw_tag == 17 || e.raw_tag == 18);
            ++force;
        }
    std::printf("  list 7: the chief + %d force men\n", force);
    EXPECT(force > 0);
    // The 0x6FE000 sort (@0x4FFF45, pre-count 0x573720 = 1 + the force) files him by surname.
    for (std::size_t i = 1; i < l7.size(); ++i) {
        const int c = l7[i - 1].sur.compare(l7[i].sur);
        EXPECT(c < 0 || (c == 0 && l7[i - 1].first.compare(l7[i].first) <= 0));
    }
}

// Scene1: the chief is the authored police head (section 10's head walk, M base +0x3C / +0x3D,
// +0x28, +0x24, +0x0C) and the Officials row reads him.
GOC_TEST(pr5_stock_chief_is_the_authored_police_head) {
    rev3::BookRig r("pr5_stock");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const World& w = r.world;
    const auto& force = w.scenario_extras().force;
    if (!force.ok || !force.police_present) {
        std::printf("  (no police head record - skip)\n");
        return;
    }
    print_identity("Scene1 chief", w);
    const World::OfficialPerson p = w.official_person(World::kOfficialPoliceChief);
    EXPECT_EQ(static_cast<int>(p.ethnic), static_cast<int>(force.police_head.ethnic));
    EXPECT_EQ(static_cast<int>(p.first), static_cast<int>(force.police_head.first_name));
    EXPECT_EQ(static_cast<int>(p.second), static_cast<int>(force.police_head.second_name));
    EXPECT_EQ(p.face_bits, force.police_head.face_bits);
    const auto l1 = book::clipboard_people(r.bx(), 1);
    EXPECT_EQ(l1.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(chief_rows(l1), 1);
    EXPECT_EQ(chief_rows(book::clipboard_people(r.bx(), 7)), 1);
}

// The kind-41 bribe's answer (0x75F940, vt+0x34 0x5A3B50 = PoliceChief::bribed) is the bit the
// chief's rows tick (vt+0x3C 0x5A3C10): list 1, list 7 and their bribed copies 33 / 38.
GOC_TEST(pr5_bribe_shows_on_the_chief_row) {
    rev3::BookRig r("pr5_bribe");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    World& w = r.world;
    const int h = r.human();
    EXPECT(h >= 0);
    if (h < 0) return;
    EXPECT(book::clipboard_people(r.bx(), 33).empty());
    // A lawyer of the human gang who wins any answer: the chief's resistance at 0.
    auto& all = w.entities_mutable().all_mutable();
    std::size_t lawyer = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lawyer == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h) lawyer = i;
    EXPECT(lawyer != SIZE_MAX);
    if (lawyer == SIZE_MAX) return;
    all[lawyer].intelligence = 255;
    w.police_chief().a[static_cast<std::size_t>(h)] = 0;
    w.police_chief().b[static_cast<std::size_t>(h)] = 255;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::BribeOfficial;
    o.bkind = 0x21;   // the chief's class byte
    int outcome = 0;
    EXPECT(w.official_bribe_answer(lawyer, o, &outcome));
    EXPECT((w.police_chief().bribed & (1u << h)) != 0);
    const auto l1 = book::clipboard_people(r.bx(), 1);
    const auto* c1 = chief_row(l1);
    EXPECT(c1 != nullptr);
    if (c1) EXPECT(c1->tick);
    const auto l7 = book::clipboard_people(r.bx(), 7);
    const auto* c7 = chief_row(l7);
    EXPECT(c7 != nullptr);
    if (c7) EXPECT(c7->tick);
    EXPECT_EQ(chief_rows(book::clipboard_people(r.bx(), 33)), 1);
    EXPECT_EQ(chief_rows(book::clipboard_people(r.bx(), 38)), 1);
}

// Lists 8 and 9 per 0x502830: the human lawyer's payroll nodes (+0xCC) and the force men holding
// the viewer's 0x51B550 bit (+0x90 bit 4+g).
GOC_TEST(pr5_list8_is_the_lawyers_payroll_and_list9_the_investigators) {
    rev3::BookRig r("pr5_l89");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    World& w = r.world;
    const int h = r.human();
    EXPECT(h >= 0);
    if (h < 0) return;
    auto& all = w.entities_mutable().all_mutable();
    std::vector<std::size_t> cops;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            (all[i].raw_tag == 17 || all[i].raw_tag == 18))
            cops.push_back(i);
    EXPECT(cops.size() >= 3);
    if (cops.size() < 3) return;
    for (const std::size_t i : cops) all[i].payroll_flags = 0;
    EXPECT(book::clipboard_people(r.bx(), 9).empty());
    all[cops[1]].payroll_flags = static_cast<std::uint8_t>(0x10u << h);
    const auto l9 = book::clipboard_people(r.bx(), 9);
    EXPECT_EQ(l9.size(), static_cast<std::size_t>(1));
    if (!l9.empty()) EXPECT_EQ(l9[0].ent, cops[1]);
    EXPECT(book::clipboard_people(r.bx(), 40).empty());   // not on the payroll: no tick

    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    std::size_t lawyer = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lawyer == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h) lawyer = i;
    EXPECT(lawyer != SIZE_MAX);
    if (lawyer == SIZE_MAX) return;
    gangs[static_cast<std::size_t>(h)].attorney_index1 = static_cast<std::uint32_t>(lawyer) + 1;
    all[lawyer].payroll.clear();
    EXPECT(book::clipboard_people(r.bx(), 8).empty());
    EXPECT(goc::core::payroll_enlist(all[lawyer], cops[2], w.entities_mutable()));
    const auto l8 = book::clipboard_people(r.bx(), 8);
    EXPECT_EQ(l8.size(), static_cast<std::size_t>(1));
    if (!l8.empty()) {
        EXPECT_EQ(l8[0].ent, cops[2]);
        EXPECT(l8[0].tick);
    }
}

// The identity rides the save (GOCS v191): a replaced chief (0x56CE80's re-roll on the main
// stream) comes back as saved, not as the city's first one.
GOC_TEST(pr5_chief_identity_survives_save_load) {
    rev3::BookRig r("pr5_save");
    if (!generate(r)) {
        std::printf(kSkip);
        return;
    }
    const World::OfficialPerson seeded = r.world.official_person(World::kOfficialPoliceChief);
    r.world.replace_chief(0);
    const World::OfficialPerson fresh = r.world.official_person(World::kOfficialPoliceChief);
    print_identity("replaced chief", r.world);
    EXPECT_EQ(static_cast<int>(fresh.female), 0);
    std::printf("  replacement differs from the first chief: %s\n",
                same_identity(seeded, fresh) ? "no" : "yes");
    const std::string tmp = goctest::temp_fixture("goc_pr5_save");
    EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, tmp));
    {
        rev3::BookRig r2("pr5_save2");
        const goc::game::Session::StartResult res = r2.session->start_save(tmp, 1, 1, "L. Test");
        EXPECT(res.started);
        const World::OfficialPerson back = r2.world.official_person(World::kOfficialPoliceChief);
        EXPECT(same_identity(back, fresh));
        r2.st.open = true;
        EXPECT_EQ(chief_rows(book::clipboard_people(r2.bx(), 1)), 1);
    }
    std::remove(tmp.c_str());
}

// A v190 file (no v191 tail) loads with the rebuilt city's chief, rolled the 0x56D040 way: named,
// never blank.
GOC_TEST(pr5_old_save_loads_with_a_chief) {
    rev3::BookRig r0("pr5_old0");
    if (!generate(r0)) {
        std::printf(kSkip);
        return;
    }
    // merge-127 suite re-pin: a real v190 file was written on the city of its day, so the fixture
    // is too: seed 7 generated from a v190 identity (every regen_pre_vNNN generator above v190,
    // v259 included, whose keepers change the record count). A v259+ city
    // stamped v190 meets a different city on load and is refused.
    goc::core::SaveGenIdentity gi0;
    {
        const std::string tmp0 = goctest::temp_fixture("goc_pr5_old0");
        EXPECT(goc::core::save_world_state(r0.world, r0.session->scene_name, tmp0));
        EXPECT(goc::core::peek_generation_identity(tmp0, &gi0));
        std::remove(tmp0.c_str());
    }
    gi0.version = 190;
    rev3::BookRig r("pr5_old");
    EXPECT(r.session->generate_scene(7, 1, 1, "L. Test", &gi0));
    r.st.open = true;
    const World::OfficialPerson seeded = r.world.official_person(World::kOfficialPoliceChief);
    r.world.replace_chief(0);   // what the file would carry if it had the tail
    const std::string tmp = goctest::temp_fixture("goc_pr5_old");
    EXPECT(goc::core::save_world_state(r.world, r.session->scene_name, tmp));
    std::vector<char> bytes;
    {
        std::ifstream f(tmp, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    std::uint32_t ver = 0;
    if (bytes.size() >= 8) std::memcpy(&ver, bytes.data() + 4, 4);
    EXPECT_EQ(ver, goc::core::current_save_version());
    // Cut everything after the v190 mark (the v191 chief tail and any later tails) and lower the stamp.
    std::size_t img = 0, e190 = 0;
    for (const auto& [name, end] : goc::core::debug_save_section_ends(r.world, &img))
        if (name == "v190") e190 = end;
    EXPECT(e190 > 0 && img > e190 && bytes.size() >= img - e190);
    if (e190 == 0 || img <= e190 || bytes.size() < img - e190) return;
    bytes.resize(bytes.size() - (img - e190));
    EXPECT(goctest::downgrade_gocs_image(bytes, 190u));
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    {
        rev3::BookRig r2("pr5_old2");
        const goc::game::Session::StartResult res = r2.session->start_save(tmp, 1, 1, "L. Test");
        EXPECT(res.started);
        if (!res.started) std::printf("  load refused: %s\n", res.load_fail_detail.c_str());
        print_identity("v190 load", r2.world);
        const World::OfficialPerson back = r2.world.official_person(World::kOfficialPoliceChief);
        // gapcity re-pin (was same_identity(back, seeded)): a v190 stamp regenerates on the
        // pre-v204 generator (GOCS v204, core::regen_pre_v204), whose park / civic builders move
        // the decor stream before the chief roll; `seeded` is the v204 generator's chief. A real
        // v190 file was written on the pre-v204 city, so the chief to meet is that city's: seed 7
        // regenerated from the file's own identity.
        goc::core::SaveGenIdentity gi;
        EXPECT(goc::core::peek_generation_identity(tmp, &gi));
        EXPECT(goc::core::regen_pre_v204(gi));
        rev3::BookRig r3("pr5_old3");
        EXPECT(r3.session->generate_scene(7, 1, 1, "L. Test", &gi));
        const World::OfficialPerson rebuilt =
            r3.world.official_person(World::kOfficialPoliceChief);
        print_identity("pre-v204 regeneration", r3.world);
        EXPECT(same_identity(back, rebuilt));
        (void)seeded;
        std::string f, s;
        EXPECT(r2.world.official_name(World::kOfficialPoliceChief, f, s));
        EXPECT(!f.empty() && !s.empty());
        r2.st.open = true;
        EXPECT_EQ(chief_rows(book::clipboard_people(r2.bx(), 1)), 1);
    }
    std::remove(tmp.c_str());
}
