// Folders, names and files of any kind, B41, B76, B77, B91, B92; and rules of orders B22, B23, B28.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/orders/group_time.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/econ_state.h"
#include "data/xtx/token_file.h"
#include "game/app_assets.h"
#include "game/menu_catalog.h"
#include "game/mp/compat.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "util/path_text.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {
constexpr const char* kSkip = "  (skipped: no install)\n";

std::vector<goc::data::Section> sections() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    std::vector<goc::data::Section> out;
    if (!f) return out;
    const goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::parse_sections(goc::data::decompress(raw), out);
    return out;
}
std::unique_ptr<World> scene1() {
    const auto secs = sections();
    auto w = std::make_unique<World>();
    return !secs.empty() && w->load(secs) ? std::move(w) : nullptr;
}
std::size_t hood_of(const World& w, int gang, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() && all[i].gang == gang && all[i].raw_tag == tag) return i;
    return SIZE_MAX;
}
}  // namespace

// B76: Russian and Chinese letters in the way to the original's folder. No Windows has both in its older character set.
GOC_TEST(b76_a_game_folder_in_any_alphabet) {
    const fs::path game = fs::path(GOC_GAME_ROOT);
    if (!fs::exists(game / "Graphics")) { std::printf(kSkip); return; }
#ifdef _WIN32
    // Windows drops "x\.." from a path by itself, so nothing has to be made for it.
    const fs::path root = game.parent_path() / L"\u0438\u0433\u0440\u0430 \u6e38\u620f" / L".." / game.filename();
#else
    const fs::path dir = goctest::temp_fixture_dir("b76");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path root = dir / u8"игра 游戏";
    fs::create_directory_symlink(fs::absolute(game), root, ec);
    EXPECT(!ec);
#endif
    const goc::platform::Vfs vfs(root);
    goc::game::AppAssets a, plain;
    EXPECT(a.load(vfs));
    EXPECT(plain.load(goc::platform::Vfs(game)));
    // Every file that opens from the plain folder opens from this one.
    EXPECT(a.pal && a.people && a.tiles && a.templates && a.econ && a.combat && a.actions && a.names_dat && a.sound_dat);
    EXPECT(a.heads_cat.has_value() == plain.heads_cat.has_value());
    EXPECT(a.heads_cat_640.has_value() == plain.heads_cat_640.has_value());
    EXPECT(a.heads_cat_hi.has_value() == plain.heads_cat_hi.has_value());
    EXPECT(a.hatless_cat.has_value() == plain.hatless_cat.has_value());
    EXPECT(a.menu_bmp.has_value() == plain.menu_bmp.has_value());
    const auto x = goc::game::mp::local_compat(vfs), y = goc::game::mp::local_compat(goc::platform::Vfs(game));
    EXPECT(goc::game::mp::compat_problem(x, y).empty());
    const goc::game::MenuCatalog catalog(vfs, "Scene1");
    EXPECT(catalog.scen_entries.size() > 1);
#ifndef _WIN32
    fs::remove_all(dir, ec);
#endif
}

// B91, B92: saves whose names have accented, Russian or Chinese letters. They can be written, are listed and load again.
GOC_TEST(b91_a_save_name_in_any_alphabet) {
    const auto w = scene1();
    if (!w) { std::printf(kSkip); return; }
    const fs::path home = fs::current_path(), dir = goctest::temp_fixture_dir("b91");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "saves", ec);
    fs::current_path(dir, ec);
    EXPECT(!ec);
    const std::vector<std::u8string> names{u8"Zoë.03", u8"Неделя.04", u8"游戏.05", u8"Plain.06"};
    for (const auto& n : names) {
        const std::string file = goc::util::path_text(fs::path("saves") / fs::path(n));
        EXPECT(!file.empty());
        EXPECT(goc::core::save_world_state(*w, "Scene1", file));
        EXPECT(fs::exists(fs::path("saves") / fs::path(n)));
        const auto copy = scene1();
        EXPECT(copy && goc::core::load_world_state(*copy, "Scene1", file));
    }
    const goc::platform::Vfs vfs{fs::path(GOC_GAME_ROOT)};
    const goc::game::MenuCatalog catalog(vfs, "Scene1");
    int found = 0;
    for (const auto& s : catalog.load_slots) {
        std::printf("  slot %d native %d date %s\n", s.slot, s.native, s.date.c_str());
        found += s.native && s.slot >= 3 && s.slot <= 6;
    }
    EXPECT_EQ(found, 4);
    fs::current_path(home, ec);
    fs::remove_all(dir, ec);
}

// B77: a text file that ends in a single '#' ends there. (The original runs on until its stack is full.)
GOC_TEST(b77_a_table_that_ends_in_a_hash) {
    for (const std::string text : {"1 #", "1 # a note\r\n#", "1 #\r\n #"}) {
        goc::data::TokenFile f(text);
        int v = 0;
        EXPECT(f.read_int(v) && v == 1);
        EXPECT(!f.read_int(v) && v == 0);
        std::string s = "x";
        EXPECT(!f.read_string(s) && s.empty());
    }
}

// B33: a city file whose groups of businesses begin or end behind the list is refused as damaged.
GOC_TEST(b33_a_city_file_with_groups_outside_its_list) {
    const auto secs = sections();
    const auto one = std::find_if(secs.begin(), secs.end(), [](const goc::data::Section& s) { return s.id == 1; });
    if (one == secs.end()) { std::printf(kSkip); return; }
    EXPECT(goc::data::EconState::parse_section1(one->data, false).has_value());
    const auto with = [&](std::size_t at, std::int32_t v) {
        auto d = one->data;
        std::memcpy(d.data() + at, &v, 4);
        return goc::data::EconState::parse_section1(d, false).has_value();
    };
    std::int32_t n = 0;
    std::memcpy(&n, one->data.data(), 4);
    for (std::size_t group = 0; group < 8; ++group) {
        EXPECT(!with(4 + 4 * group, n + 1) && !with(4 + 4 * group, -1));     // how many
        EXPECT(!with(36 + 4 * group, n + 1) && !with(36 + 4 * group, -1));   // the first
    }
}

// B41: the cars' script is one of the files two PCs in a match must have alike.
GOC_TEST(b41_a_match_compares_the_cars_script) {
    const goc::platform::Vfs vfs{fs::path(GOC_GAME_ROOT)};
    const auto mine = goc::game::mp::local_compat(vfs);
    auto theirs = mine;
    const auto f = std::find_if(theirs.files.begin(), theirs.files.end(),
                                [](const auto& x) { return x.name.find("VehicleScript") != std::string::npos; });
    EXPECT(f != theirs.files.end());
    if (f == theirs.files.end()) return;
    EXPECT(goc::game::mp::compat_problem(mine, theirs).empty());
    ++f->hash;
    EXPECT(!goc::game::mp::compat_problem(mine, theirs).empty());
}

// B22: 0x4DA9D0 empties a freed man's goals, the wait that the arrest gave him too, whatever he is.
GOC_TEST(b22_a_rescued_man_does_not_wait_on) {
    const auto w = scene1();
    if (!w) { std::printf(kSkip); return; }
    w->advance(0.0);
    for (const int tag : {29, 28}) {
        const std::size_t man = hood_of(*w, 0, tag);
        EXPECT(man != SIZE_MAX);
        if (man == SIZE_MAX) return;
        w->orders().push_lead_stop(man, 5000);
        EXPECT(w->orders().lead_stop(man) != 0);
        w->entities_mutable().all_mutable()[man].arrested = true;
        w->orders().release_no_holder_4DCC30(man, w->movement(), w->entities_mutable());
        EXPECT_EQ(static_cast<int>(w->orders().lead_stop(man)), 0);
        EXPECT(!w->entities().all()[man].arrested);
    }
}

// B23: Cancel Order takes the meeting's wait away with the order (0x4DBF10 deletes it, 0x5691A0 takes the next).
GOC_TEST(b23_cancel_order_ends_the_wait_at_the_meeting) {
    const auto w = scene1();
    if (!w) { std::printf(kSkip); return; }
    w->advance(0.0);
    const std::size_t man = hood_of(*w, 0, 29);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    Order o;
    o.kind = OrderKind::GoTo;
    o.dest_col = w->entities().all()[man].fine_col;
    o.dest_row = w->entities().all()[man].fine_row;
    w->orders().assign(man, o);
    w->orders().push_lead_stop(man, 800, true);
    EXPECT(w->orders().lead_stop(man) != 0);
    EXPECT(w->orders().cancel_current(man));
    EXPECT_EQ(static_cast<int>(w->orders().lead_stop(man)), 0);
}

// B28: 0x5674D0's place of an order with an area is a street square in the middle of its blocks.
GOC_TEST(b28_who_waits_for_his_crew_waits_at_the_blocks) {
    const auto w = scene1();
    if (!w) { std::printf(kSkip); return; }
    goc::core::OrderTimeEnv env;
    env.grid = w->grid();
    env.entities = &w->entities();
    for (const OrderKind kind : {OrderKind::CollectProtection, OrderKind::Patrol, OrderKind::Ambush, OrderKind::Explore}) {
        Order o;
        o.kind = kind;
        o.area.resize(static_cast<std::uint16_t>(w->grid()->width()), static_cast<std::uint16_t>(w->grid()->height()));
        for (int y = 20; y <= 22; ++y)
            for (int x = 30; x <= 32; ++x) o.area.set(x, y);
        int col = -1, row = -1;
        EXPECT(goc::core::order_place(o, env, col, row));
        std::printf("  kind %d waits at %d,%d\n", static_cast<int>(kind), col, row);
        EXPECT(col >= 150 && col < 165 && row >= 100 && row < 115);
    }
}

// B56: the save names the accountants who evade tax; everybody else does not, whatever the scene underneath says.
GOC_TEST(b56_evade_tax_stays_off_after_a_load) {
    const auto w = scene1();
    if (!w) { std::printf(kSkip); return; }
    const std::string file = goctest::temp_fixture("b56");
    const auto people = [](const goc::core::World& of, bool evading) {
        int n = 0;
        for (const auto& e : of.entities().all())
            n += e.kind == goc::core::EntityKind::Person && e.evade_tax == evading;
        return n;
    };
    std::size_t man = 0;
    auto& all = w->entities_mutable().all_mutable();
    while (man < all.size() && all[man].kind != goc::core::EntityKind::Person) ++man;
    EXPECT(man < all.size());
    if (man >= all.size()) return;
    for (const bool on : {false, true}) {
        all[man].evade_tax = on;
        EXPECT(goc::core::save_world_state(*w, "Scene1", file));
        const auto copy = scene1();
        EXPECT(copy != nullptr);
        if (!copy) return;
        for (auto& e : copy->entities_mutable().all_mutable()) e.evade_tax = true;   // the original's file has it on
        EXPECT(goc::core::load_world_state(*copy, "Scene1", file));
        EXPECT_EQ(people(*copy, true), on ? 1 : 0);
        EXPECT_EQ(copy->entities().all()[man].evade_tax, on);
    }
    fs::remove(file);
}

// ---- B119: the message about the portraits names the file that is read -----------------
GOC_TEST(b119_a_damaged_portrait_file_is_named) {
    if (!fs::exists(fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal")) { std::printf(kSkip); return; }
    goc::platform::Vfs vfs(GOC_GAME_ROOT);
    goc::game::AppAssets a;
    EXPECT(a.load(vfs));
    EXPECT(a.first_missing_sim_table().empty());
    // A file of nothing but zeros reads as a list without faces.
    const fs::path dir = goctest::temp_fixture_dir("goc_b119");
    std::error_code ec;
    fs::create_directories(dir, ec);
    { std::ofstream(dir / "Heads.dat", std::ios::binary) << std::string(100, '\0'); }
    const goc::assets::Palette pal{};
    a.heads_cat = goc::assets::HeadsCatalog::load(dir / "Heads.dat", dir, pal, pal, dir);
    EXPECT(a.first_missing_sim_table() == "Graphics\\Menu\\Heads.dat");
    a.heads_cat.reset();   // none at all
    EXPECT(a.first_missing_sim_table() == "Graphics\\Menu\\Heads.dat");
    fs::remove_all(dir, ec);
}
