// pins: the newspaper photos compose from
// the rung's Hatless Heads.dat (0x5FDF90 dword_7AFA04; every
// 0x53F4E0 photo call loads ecx from 0x7AFA04; PT6).
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "assets/heads/heads.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/newspaper.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "sha256.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace book = goc::game::ui::book;

namespace {

// (the oracle): both rung files are
// byte-identical, as are both rung Heads.dat.
constexpr const char* kHatlessSha =
    "32cf9071c64d19478b81cae89ec544e067d9be4578e9d4ec8d718412ab5d1446";
constexpr const char* kHeadsSha =
    "2a52e161f83c1394120a6216541e829b01ef4e4bc10547ece40fcb5c5a57cea0";

std::vector<std::uint8_t> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

// Re-serialise a parsed catalog in the on-disk order the loader reads (the
// oracle's serialise()): the names are stored with their one trailing NUL.
struct Out {
    std::vector<std::uint8_t> b;
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    void u16(std::uint16_t v) {
        b.push_back(static_cast<std::uint8_t>(v));
        b.push_back(static_cast<std::uint8_t>(v >> 8));
    }
    void str(const std::string& s) {
        u32(static_cast<std::uint32_t>(s.size() + 1));
        b.insert(b.end(), s.begin(), s.end());
        b.push_back(0);
    }
    void lst(const std::vector<std::uint32_t>& v) {
        for (std::uint32_t x : v) u32(x);
    }
    void lists(const std::vector<std::vector<std::uint32_t>>& frames,
               const std::vector<std::vector<std::uint32_t>>& files) {
        u32(static_cast<std::uint32_t>(frames.size()));
        for (const auto& f : frames) u32(static_cast<std::uint32_t>(f.size()));
        for (const auto& f : frames) lst(f);
        for (const auto& f : files) lst(f);
    }
};

std::vector<std::uint8_t> serialise(const goc::assets::HeadsCatalog& c) {
    Out o;
    o.u32(static_cast<std::uint32_t>(c.files().size()));
    for (const auto& s : c.files()) o.str(s);
    o.u32(static_cast<std::uint32_t>(c.assemblies().size()));
    for (const auto& a : c.assemblies()) {
        o.lists(a.frame_a, a.file_a);
        o.lists(a.frame_b, a.file_b);
    }
    o.u32(static_cast<std::uint32_t>(c.wardrobes().size()));
    for (const auto& w : c.wardrobes()) {
        o.u32(static_cast<std::uint32_t>(w.classes.size()));
        for (const auto& cls : w.classes) {
            o.u32(static_cast<std::uint32_t>(cls.size()));
            o.lst(cls);
        }
    }
    o.u32(static_cast<std::uint32_t>(c.categories().size()));
    for (const auto& g : c.categories()) {
        o.u32(static_cast<std::uint32_t>(g.male_heads.size()));
        o.lst(g.male_heads);
        o.u32(static_cast<std::uint32_t>(g.female_heads.size()));
        o.lst(g.female_heads);
    }
    o.u32(static_cast<std::uint32_t>(c.heads().size()));
    for (const auto& h : c.heads()) {
        o.str(h.faces_file);
        o.u32(h.wardrobe);
        o.u32(static_cast<std::uint32_t>(h.base_frame.size()));
        o.lst(h.base_frame);
        o.lst(h.feat_count);
        o.u16(h.pool);
    }
    return o.b;
}

// One Newspaper over Scene1 (the rig, trimmed).
struct PaperRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    bool assets_ok = false;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::WorldQueries> wq;

    PaperRig() {
        assets_ok = assets.load(vfs);
        const fs::path ini = fs::path(
            goctest::temp_fixture_dir("goc_lane_pt6_rig").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, cmd});
        wq = std::make_unique<goc::game::WorldQueries>(
            world, assets.names_dat ? &*assets.names_dat : nullptr,
            assets.econ ? &*assets.econ : nullptr);
    }
};

bool pt6_load_scene1(goc::core::World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

bool same_rgb(const goc::assets::Sprite& a, const goc::assets::Sprite& b) {
    if (a.w != b.w || a.h != b.h || a.pixels.size() != b.pixels.size())
        return false;
    for (std::size_t i = 0; i < a.pixels.size(); ++i)
        if (a.pixels[i].r != b.pixels[i].r || a.pixels[i].g != b.pixels[i].g ||
            a.pixels[i].b != b.pixels[i].b)
            return false;
    return true;
}

}  // namespace

// The format: Hatless Heads.dat is read by the same loader 0x53FD80 as
// Heads.dat. The C++ parse of both rung files re-serialises to the file's
// own bytes (the oracle's SHA-256), and the catalog differs from Heads.dat
// only in the assemblies: 13 of 21 drop exactly one slot from all four lists
// (the hat's under / over pair), the file table, wardrobes, categories and
// the 62 heads equal.
GOC_TEST(lane_pt6_hatless_catalog_parses_byte_exact) {
    const fs::path iface = fs::path(GOC_GAME_ROOT) / "Graphics" / "Interface";
    if (!fs::exists(iface / "640" / "Hatless Heads.dat")) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const goc::assets::Palette pal{};
    for (const char* rung : {"640", "800"}) {
        const fs::path hp = iface / rung / "Hatless Heads.dat";
        const fs::path dp = iface / rung / "Heads.dat";
        const auto hraw = read_file(hp);
        const auto draw = read_file(dp);
        EXPECT(goctest::sha256_hex(hraw) == kHatlessSha);
        EXPECT(goctest::sha256_hex(draw) == kHeadsSha);
        const auto hat = goc::assets::HeadsCatalog::load(
            hp.string(), (iface / rung / "Faces").string(), pal, pal);
        const auto heads = goc::assets::HeadsCatalog::load(
            dp.string(), (iface / rung / "Faces").string(), pal, pal);
        EXPECT(hat.has_value() && heads.has_value());
        if (!hat || !heads) return;
        EXPECT(goctest::sha256_hex(serialise(*hat)) == kHatlessSha);
        EXPECT(goctest::sha256_hex(serialise(*heads)) == kHeadsSha);
        EXPECT(hat->files() == heads->files());
        EXPECT_EQ(hat->heads().size(), std::size_t{62});
        EXPECT_EQ(hat->heads().size(), heads->heads().size());
        EXPECT_EQ(hat->categories().size(), heads->categories().size());
        EXPECT_EQ(hat->wardrobes().size(), heads->wardrobes().size());
        EXPECT_EQ(hat->assemblies().size(), std::size_t{21});
        EXPECT_EQ(hat->assemblies().size(), heads->assemblies().size());
        // (assembly, dropped slot) - the oracle's table.
        const std::vector<std::pair<std::size_t, std::size_t>> want = {
            {0, 1}, {1, 1}, {3, 1}, {4, 2}, {6, 0}, {7, 0}, {9, 1},
            {12, 2}, {13, 2}, {14, 2}, {15, 2}, {17, 2}, {18, 3}};
        std::vector<std::pair<std::size_t, std::size_t>> got;
        bool shape_ok = true;
        for (std::size_t i = 0;
             i < hat->assemblies().size() && i < heads->assemblies().size(); ++i) {
            const auto& h = heads->assemblies()[i];
            const auto& x = hat->assemblies()[i];
            if (h.frame_a == x.frame_a && h.file_a == x.file_a &&
                h.frame_b == x.frame_b && h.file_b == x.file_b)
                continue;
            bool found = false;
            for (std::size_t k = 0; k < h.frame_a.size() && !found; ++k) {
                auto cut = [k](std::vector<std::vector<std::uint32_t>> v) {
                    if (k < v.size()) v.erase(v.begin() + static_cast<std::ptrdiff_t>(k));
                    return v;
                };
                if (cut(h.frame_a) == x.frame_a && cut(h.file_a) == x.file_a &&
                    cut(h.frame_b) == x.frame_b && cut(h.file_b) == x.file_b) {
                    got.emplace_back(i, k);
                    found = true;
                }
            }
            shape_ok = shape_ok && found;
        }
        EXPECT(shape_ok);
        EXPECT(got == want);
    }
}

// The app loads both rung twins (0x5FDF90 loads both managers at boot).
GOC_TEST(lane_pt6_app_assets_load_both_hatless_rungs) {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets a;
    if (!a.load(vfs) || !a.heads_cat) {
        std::puts("  [skip] no GOG install");
        return;
    }
    EXPECT(a.hatless_cat.has_value());
    EXPECT(a.hatless_cat_hi.has_value());
    if (a.hatless_cat) {
        EXPECT_EQ(a.hatless_cat->heads().size(), a.heads_cat->heads().size());
        EXPECT_EQ(a.hatless_cat->assemblies().size(), std::size_t{21});
    }
}

// The paper's photo of a person is his face composed on the HATLESS catalog
// (64 px at 640, 80 px on the 800 rung), at least one Scene1 gangster's photo
// loses the hat his Heads.dat compose wears, and with the Hatless catalog
// missing the paper falls back to the Heads.dat one.
GOC_TEST(lane_pt6_news_photos_compose_from_the_hatless_catalog) {
    PaperRig r;
    if (!r.assets_ok || !r.assets.heads_cat || !r.assets.hatless_cat ||
        !pt6_load_scene1(r.world)) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::uint32_t bias = book::face_seed_bias(r.world);
    const auto& hat = *r.assets.heads_cat;
    const auto& bare = *r.assets.hatless_cat;
    int people = 0, differ = 0;
    bool all_match = true;
    {
        goc::game::ui::Newspaper paper(*r.ctx, *r.wq);
        for (const auto& e : r.world.entities().all()) {
            if (e.kind != goc::core::EntityKind::Person || e.gang < 0 ||
                e.raw_tag < 26 || e.face_bits == 0)
                continue;
            if (++people > 20) break;
            const goc::assets::Sprite want =
                bare.compose(book::person_appearance(bare, e, bias), 64, true);
            const goc::assets::Sprite hatted =
                hat.compose(book::person_appearance(hat, e, bias), 64, true);
            const goc::assets::Sprite* got = paper.photo(e.id + 1);
            all_match = all_match && got != nullptr && same_rgb(*got, want);
            if (!same_rgb(want, hatted)) ++differ;
        }
        EXPECT(people > 0);
        EXPECT(all_match);
        EXPECT(differ > 0);
    }
    const goc::core::Entity* who = nullptr;
    for (const auto& e : r.world.entities().all())
        if (e.kind == goc::core::EntityKind::Person && e.gang >= 0 &&
            e.raw_tag >= 26 && e.face_bits != 0) {
            const goc::assets::Sprite a =
                bare.compose(book::person_appearance(bare, e, bias), 64, true);
            const goc::assets::Sprite b =
                hat.compose(book::person_appearance(hat, e, bias), 64, true);
            if (!same_rgb(a, b)) {
                who = &e;
                break;
            }
        }
    EXPECT(who != nullptr);
    if (who == nullptr) return;
    if (r.assets.hatless_cat_hi) {
        goc::game::ui::Newspaper paper(*r.ctx, *r.wq);
        const auto& bare_hi = *r.assets.hatless_cat_hi;
        const goc::assets::Sprite want = bare_hi.compose(
            book::person_appearance(bare_hi, *who, bias), 80, true);
        const goc::assets::Sprite* got = paper.photo(who->id + 1, true);
        EXPECT(got != nullptr && got->w == 80 && got->h == 80);
        EXPECT(got != nullptr && same_rgb(*got, want));
    }
    // Fallback: no Hatless file -> the rung's Heads.dat catalog.
    r.assets.hatless_cat.reset();
    goc::game::ui::Newspaper paper(*r.ctx, *r.wq);
    const goc::assets::Sprite want =
        hat.compose(book::person_appearance(hat, *who, bias), 64, true);
    const goc::assets::Sprite* got = paper.photo(who->id + 1);
    EXPECT(got != nullptr && same_rgb(*got, want));
}
