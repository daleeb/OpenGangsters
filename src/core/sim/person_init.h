// / (L21B, people_ai): the run-time person init chains, one
// helper per retail routine, each drawing exactly the retail stream in the retail order (every
// draw is taken even where a later store overwrites it; each `rand(tag)` is one IRng draw).
//
//   mobile_init2_5A2CD0   Mobile_init2 (05A/005A2CD0.txt f.47-f.188): +0x44 look tick, the OWNER
//                         pairs, the id (city+0x16F4++), gender, ethnic, names, the face.
//   civ_init2_5D1FB0      the civilian init (05D/005D1FB0.txt): Mobile_init2 (via 0x4A4380), the
//                         pose, pick #1, home pick(9), position pick, the CIV pairs.
//   person_init2_460640   the AO2 person init (046/00460640.txt): 0x5D1FB0, then gender 10 %,
//                         pick #2, the ILL pairs, the names re-roll, the nick, loyalty, Int.
//   hood_init2_6F1BE0     the hood init (06F/006F1BE0.txt): 0x460640, pick #3, the Character
//                         Generation fill 0x4F2730, the pose, the HOOD pairs, vt+0x9C (+0x20).
//   judge_init2_4870E0 / da_init2_4FBDC0
//                         the officials (048/004870E0.txt, 04F/004FBDC0.txt).
//
// The class's vt+0x78 (the +0x20 channel baseline) is picked by Entity::raw_tag: 29 hood
// 0x6F9720 (C[69] + h - f + 20 off turf), 26 / 27 0x462A80 (C[67] + h - f + 20 off turf), 21 judge 0x4871C0 (C[81] + h - f), 22 D.A. 0x4FBEC0
// (C[79] + h - f), else the civilian 0x5DD730 (h - f + 20 off turf - 76), all as a byte.
//
// Placement and the id counter belong to the World, so the chain takes them as callbacks. A
// callback left empty (a fixture world without the tables / grid) skips its stage and draws
// nothing for it; that is a fixture CHOICE, retail always has all of them.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>

#include "core/entity/appearance.h"
#include "core/entity/entity.h"
#include "core/entity/weapon_pose.h"
#include "core/rng/rng.h"
#include "core/sim/name_roll.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"

namespace goc::core {

// The Constants words the chains read (stock values as defaults; indices in the comments).
struct PersonInitConsts {
    int owner_host_range = 130, owner_host_base = 20;     // 36 / 37
    int owner_fear_range = 100, owner_fear_base = -20;    // 10 / 11
    int civ_host_range = 130, civ_host_base = 20;         // 38 / 39
    int civ_fear_range = 100, civ_fear_base = -20;        // 12 / 13
    int ill_host_range = 256, ill_host_base = 0;          // 40 / 41
    int ill_fear_range = 128, ill_fear_base = 0;          // 14 / 15
    int loyalty_range = 192, loyalty_base = 64;           // 88 / 89
    int hood_host_range = 256, hood_host_base = 0;        // 42 / 43
    int hood_fear_range = 128, hood_fear_base = 0;        // 16 / 17
    int hood_squeal = 100;                                // 69 (byte_9028B8, HOOD_SQUEAL_BASE)
    int illegal_squeal = 100;                             // 67 (byte_9028DC, 0x462A80: classes 26 / 27)
    int judge_host_range = 128, judge_host_base = 128;    // 54 / 55
    int judge_fear_range = 128, judge_fear_base = 0;      // 28 / 29
    int judge_squeal = 200;                               // 81
    int da_host_range = 128, da_host_base = 128;          // 52 / 53
    int da_fear_range = 128, da_fear_base = 0;            // 26 / 27
    int da_squeal = 200;                                  // 79
    int reporter_squeal = 200;                            // 85 (byte_902800, REPORTER_SQUEAL_BASE)
    int religious_squeal = 200;                           // 87 (byte_9027EC, RELIGIOUS_LEADER_SQUEAL_BASE)

    static PersonInitConsts from(const data::GameConstants* c) {
        using G = data::GameConstants;
        PersonInitConsts k;
        const auto at = [&](std::size_t i, int stock) {
            return static_cast<int>(data::constant_or(c, i, stock));
        };
        k.owner_host_range = at(36, k.owner_host_range);
        k.owner_host_base = at(37, k.owner_host_base);
        k.owner_fear_range = at(G::kOwnerFearRange, k.owner_fear_range);
        k.owner_fear_base = at(G::kOwnerFearBase, k.owner_fear_base);
        k.civ_host_range = at(G::kCivilianHostilityRange, k.civ_host_range);
        k.civ_host_base = at(G::kCivilianHostilityBase, k.civ_host_base);
        k.civ_fear_range = at(G::kCivilianFearRange, k.civ_fear_range);
        k.civ_fear_base = at(G::kCivilianFearBase, k.civ_fear_base);
        k.ill_host_range = at(G::kIllHostilityRange, k.ill_host_range);
        k.ill_host_base = at(G::kIllHostilityBase, k.ill_host_base);
        k.ill_fear_range = at(G::kIllFearRange, k.ill_fear_range);
        k.ill_fear_base = at(G::kIllFearBase, k.ill_fear_base);
        k.loyalty_range = at(G::kLoyaltyRange, k.loyalty_range);
        k.loyalty_base = at(G::kLoyaltyBase, k.loyalty_base);
        k.hood_host_range = at(G::kHoodHostilityRange, k.hood_host_range);
        k.hood_host_base = at(G::kHoodHostilityBase, k.hood_host_base);
        k.hood_fear_range = at(G::kHoodFearRange, k.hood_fear_range);
        k.hood_fear_base = at(G::kHoodFearBase, k.hood_fear_base);
        k.hood_squeal = at(G::kHoodSquealBase, k.hood_squeal);
        k.illegal_squeal = at(G::kIllegalSquealBase, k.illegal_squeal);
        k.judge_host_range = at(G::kJudgeHostilityRange, k.judge_host_range);
        k.judge_host_base = at(G::kJudgeHostilityBase, k.judge_host_base);
        k.judge_fear_range = at(G::kJudgeFearRange, k.judge_fear_range);
        k.judge_fear_base = at(G::kJudgeFearBase, k.judge_fear_base);
        k.judge_squeal = at(G::kJudgeSquealBase, k.judge_squeal);
        k.da_host_range = at(G::kAttorneyHostilityRange, k.da_host_range);
        k.da_host_base = at(G::kAttorneyHostilityBase, k.da_host_base);
        k.da_fear_range = at(G::kAttorneyFearRange, k.da_fear_range);
        k.da_fear_base = at(G::kAttorneyFearBase, k.da_fear_base);
        k.da_squeal = at(G::kAttorneySquealBase, k.da_squeal);
        k.reporter_squeal = at(85, k.reporter_squeal);   // the 13 squeal pairs from 62: reporter 84 / 85
        k.religious_squeal = at(G::kReligiousSquealBase, k.religious_squeal);   // 87
        return k;
    }
};

// The Courthouse POI (city+9218, a Pos6): fine x / y and the sub-cell offsets.
struct CourtPos6 {
    int col = -1, row = -1;
    std::uint8_t sub_x = 48, sub_y = 48;
};

struct PersonInitCtx {
    IRng& rng;
    PersonInitConsts k;
    const PersonLookTables* looks = nullptr;
    NameRoller* names = nullptr;
    const data::CharGenTable* chargen = nullptr;
    // city+0x16F4++ (the shared unique-id counter, Mobile_init2 f.71-f.73).
    std::function<std::uint32_t()> next_id;
    // 0x606FF0(9) then home := Pos (0x5D1FB0 f.32-f.35): sets home_col/row, has_home and the Pos.
    std::function<void(Entity&)> place_home;
    // 0x606DC0 then vt+4 SetPos (0x5D1FB0 f.36-f.37): sets the Pos.
    std::function<void(Entity&)> place_pos;
    // 0x6096B0: gang k exists and its turf holds the block of the cell (col, row).
    std::function<bool(std::uint32_t col, std::uint32_t row, int k)> turf;
};

namespace person_init_detail {

inline std::uint8_t clamp255(int v) {
    return static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

inline std::uint32_t draw_mod(PersonInitCtx& c, int range) {
    return c.rng.next_u32() % static_cast<std::uint32_t>(std::max(1, range));
}

// vt+0x78 of the person's class, as the byte every caller keeps (0x5A43B0 clamps an already
// byte-valued input; Mobile_init2's plain store keeps the low byte: the same).
inline std::uint8_t baseline(const PersonInitCtx& c, const Entity& e, int k, std::uint32_t col,
                             std::uint32_t row) {
    const auto K = static_cast<std::size_t>(k);
    const int h = e.attitude_hostility[K], f = e.attitude_fear[K];
    const int off = (c.turf && c.turf(col, row, k)) ? 0 : 20;   // 0x6096B0 == 0 ? 0x14 : 0
    switch (e.raw_tag) {
        case 29: return static_cast<std::uint8_t>(c.k.hood_squeal + h + off - f);
        case 26: case 27: return static_cast<std::uint8_t>(c.k.illegal_squeal + h + off - f);   // 0x462A80
        case 21: return static_cast<std::uint8_t>(c.k.judge_squeal + h - f);
        case 22: return static_cast<std::uint8_t>(c.k.da_squeal + h - f);
        // Lane GAPMISC r2: the class-25 press walker / class-35 org, vt+0x78 = 0x7029B0:
        // byte_902800 (C[85]) + 0x5A2AB0(g) - 0x5A42B0(g) + (0x6096B0(g) ? 0 : 0x14).
        case 25: case 35: return static_cast<std::uint8_t>(c.k.reporter_squeal + h + off - f);
        // The class-24 keeper, vt+0x78 = 0x468E30 (thunk 0x405FF1):
        // byte_9027EC (C[87]) + 0x5A2AB0(g) + (0x6096B0(g) ? 0 : 0x14) - 0x5A42B0(g); 0 for g >= 4.
        case 24: return static_cast<std::uint8_t>(c.k.religious_squeal + h + off - f);
        default: return static_cast<std::uint8_t>(h + off - f - 76);
    }
}

inline void set_pair(Entity& e, int k, int hostility, int fear) {
    const auto K = static_cast<std::size_t>(k);
    e.attitude_hostility[K] = static_cast<std::uint8_t>(hostility);   // 0x5A2C50: a byte store
    e.attitude_fear[K] = clamp255(fear);                              // 0x5A42E0: saturates
}

inline std::uint32_t at_cell_col(const Entity& e) { return e.fine_col; }
inline std::uint32_t at_cell_row(const Entity& e) { return e.fine_row; }

}  // namespace person_init_detail

// Mobile_init2 0x5A2CD0: 18 draws (1 + 8 + gender + ethnic + 2 names + 5 face).
inline void mobile_init2_5A2CD0(Entity& e, PersonInitCtx& c) {
    using namespace person_init_detail;
    e.look_tick = static_cast<std::uint8_t>(c.rng.next_u32() & 0xFFu);   // rand(0x1B9) -> +0x44
    for (int k = 0; k < 4; ++k) {
        const int h = c.k.owner_host_base + static_cast<int>(draw_mod(c, c.k.owner_host_range));
        e.attitude_hostility[static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(h);
        const int f = c.k.owner_fear_base + static_cast<int>(draw_mod(c, c.k.owner_fear_range)) +
                      e.attitude_hostility[static_cast<std::size_t>(k)];
        e.attitude_fear[static_cast<std::size_t>(k)] = clamp255(f);
        // +0x20 = (u8)vt+0x78(k): a plain store, at the ctor's Pos (-1, -1) = block (0, 0).
        e.attitude_crime[static_cast<std::size_t>(k)] = baseline(c, e, k, 0, 0);
    }
    if (c.next_id) e.id = c.next_id();   // +0x40 := city+0x16F4++
    const bool female = c.rng.next_u32() % 2u == 0;   // rand(0x1BC)
    e.gender = female ? 2 : 1;
    e.ethnic = NameRoller::roll_ethnic(c.rng);   // rand(0x1BD) % 29
    if (c.names) (void)c.names->roll(e.ethnic, female, c.rng, e.first_name, e.second_name);
    if (c.looks) (void)roll_mobile_face(e, *c.looks, c.rng);   // rand(0x1BE/0x1BF, 0x1C0-0x1C3)
}

// 0x5D1FB0: the civilian init (the base of 0x460640 and the officials').
inline void civ_init2_5D1FB0(Entity& e, PersonInitCtx& c) {
    using namespace person_init_detail;
    mobile_init2_5A2CD0(e, c);
    const auto pose = static_cast<std::uint8_t>(c.rng.next_u32() % 4u);   // rand(0x1C6) -> +0x60
    if (c.looks) (void)pick_appearance(e, *c.looks, c.rng);                // 0x666CC0 pick #1
    set_pose_variant(e, pose);                                             // +0x0C := (w - w % 4) + +0x60
    if (c.place_home) c.place_home(e);   // 0x606FF0(9), home := Pos
    if (c.place_pos) c.place_pos(e);     // 0x606DC0, vt+4
    for (int k = 0; k < 4; ++k) {
        const int h = c.k.civ_host_base + static_cast<int>(draw_mod(c, c.k.civ_host_range));
        e.attitude_hostility[static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(h);
        const int f = c.k.civ_fear_base + e.attitude_hostility[static_cast<std::size_t>(k)] +
                      static_cast<int>(draw_mod(c, c.k.civ_fear_range));
        e.attitude_fear[static_cast<std::size_t>(k)] = clamp255(f);
        e.attitude_crime[static_cast<std::size_t>(k)] =
            baseline(c, e, k, at_cell_col(e), at_cell_row(e));   // 0x5A43B0 at the placed Pos
    }
}

// 0x460640: the AO2 person init. 0x5D1FB0, then the 10 % gender roll, pick #2, the ILL pairs,
// the names re-roll, the nick, loyalty (+0x9C) and Intelligence (+0x80).
inline void person_init2_460640(Entity& e, PersonInitCtx& c) {
    using namespace person_init_detail;
    civ_init2_5D1FB0(e, c);
    const bool female = c.rng.next_u32() % 10u < 1u;   // rand(0x18C)
    e.gender = female ? 2 : 1;
    if (c.looks) (void)pick_appearance(e, *c.looks, c.rng);   // pick #2
    for (int k = 0; k < 4; ++k) {
        const int h = c.k.ill_host_base + static_cast<int>(draw_mod(c, c.k.ill_host_range));
        const int f = static_cast<int>(draw_mod(c, c.k.ill_fear_range)) + c.k.ill_fear_base;
        set_pair(e, k, h, f);
        e.attitude_crime[static_cast<std::size_t>(k)] =
            baseline(c, e, k, at_cell_col(e), at_cell_row(e));
    }
    if (c.names) (void)c.names->roll(e.ethnic, female, c.rng, e.first_name, e.second_name);
    if (c.names) (void)c.names->roll_nick(c.rng, e.nick_name);   // rand(0x1B4) -> +0x70
    e.suspicion = 0;                                              // +0x7C
    e.wanted = false;                                             // +0x84 &= ~0x40, ~0x80, ~0xF00
    e.arrested = false;
    e.loyalty = static_cast<std::uint8_t>(c.k.loyalty_base +
                                          static_cast<int>(draw_mod(c, c.k.loyalty_range)));   // 0x191
    e.intelligence = static_cast<std::uint8_t>(c.rng.next_u32() & 0xFFu);                        // 0x192
}

// 0x516240 f.28-f.37, the identity half of the constable's vt+0x0C: 0x5D1FB0 in full while +0x0A
// is still the base ctor's 16 (so its pick #1 reads pool A), then +0x0A := 17, the man bit, the
// names re-rolled for a man and 0x666CC0 again (tag 17: pool B, 7 draws), +0x60 := 0. The stat
// quartet, the weapon and the POLICE pairs that follow are core/police/police_roll.h's.
inline void constable_init_516240_identity(Entity& e, PersonInitCtx& c) {
    const auto tag = e.raw_tag;
    e.raw_tag = 16;
    civ_init2_5D1FB0(e, c);
    e.raw_tag = tag;
    e.gender = 1;   // +0x28 &= ~1
    if (c.names) (void)c.names->roll(e.ethnic, false, c.rng, e.first_name, e.second_name);
    if (c.looks) (void)pick_appearance(e, *c.looks, c.rng);   // pick #2: raw_tag 17 -> pool B
    set_pose_variant(e, 0);                                     // +0x60 := 0 (+0x0C % 4 = 0)
}

// 0x4F2730(this, -1) for the hood class (class 29): rand(0x185) archetype, rand(0x186) Int,
// ten rand(0x187) skills (file column i -> +0xAC + i).
inline void hood_chargen_fill(Entity& e, PersonInitCtx& c, int archetype = -1) {
    if (!c.chargen || c.chargen->size() == 0) return;
    // 0x4F2730: a fixed archetype skips the 0x185 pick.
    const auto row = archetype >= 0 && static_cast<std::size_t>(archetype) < c.chargen->size()
                         ? static_cast<std::size_t>(archetype)
                         : c.chargen->pick_archetype(c.rng.next_u32());
    const data::CharGenRecord& rec = c.chargen->record(row);
    const auto draw = [&](int mn, int rg) {
        return person_init_detail::clamp255(mn + static_cast<int>(person_init_detail::draw_mod(c, rg)));
    };
    e.intelligence = draw(rec.int_min, rec.int_range);
    std::array<std::uint8_t, 10> col{};
    for (std::size_t i = 0; i < col.size(); ++i) col[i] = draw(rec.skill_min[i], rec.skill_range[i]);
    e.set_hood_skills(col);
}

// The identity half of the police chief's init, the person the force embeds at
// city+0x29C + 0x48 (vtable 0x77E4C4, class 33). The new-game builder's vt+0xC 0x56D040 f.48-f.53
// (@0x56D060-@0x56D0B6) and the replacement department's 0x56CE80 f.23-f.30 run the same opening:
// 0x5D1FB0 in full (thunk 0x407ACC), +0x0A := 33, the man bit (+0x28 &= ~1), the names re-rolled
// for a man on the session object city+0x1210 (0x58DD20, thunk 0x405DF8) and 0x666CC0 again
// (thunk 0x402E28; class 33: pool A, 7 draws), then +0x0E := +0x0F := 0. The rand(0x1EE) force
// byte, the post SetPos(city+9200) and the attitude pairs that follow are the callers'.
inline void chief_init_56D040_identity(Entity& e, PersonInitCtx& c) {
    civ_init2_5D1FB0(e, c);
    e.raw_tag = 33;
    e.gender = 1;   // +0x28 &= ~1
    if (c.names) (void)c.names->roll(e.ethnic, false, c.rng, e.first_name, e.second_name);
    if (c.looks) (void)pick_appearance(e, *c.looks, c.rng);   // pick #2: class 33 -> pool A
}

// Lane GAPMISC r2: 0x702710 @0x702755-@0x702897, the per-gang pairs of the class-25 init (the
// press walker's vt+0xC; the class-35 org runs it too, 0x6EFA50 @0x6EFA70): an AI gang
// (0x46C4B0: world+0x5FC + g) hostility 118 + rand(0x2E2) % 32, fear 86 + rand(0x1FD) % 64; the
// human gang by the AI difficulty city+0x25BD: 0 -> 70 + rand(0x2DD) % 32 / 100 + .., 1 -> 120 +
// rand(0x2DE) % 32 / 86 + .., 2 -> (rand(0x2DF) % 32 - 76) as a byte / 40 + .., 3 -> 120 +
// rand(0x2E0) % 32 / 86 + .., other -> 118 + rand(0x2E1) % 32 / 86 + ... Hostility through vt+0x68
// (0x5A2C50, a byte store), fear through 0x5A42E0 (saturating). `next` is one rand() draw.
template <class Next>
inline void press_pairs_702710(Next&& next, const std::array<bool, 4>& ai, int difficulty,
                               std::array<std::uint8_t, 4>& hostility,
                               std::array<std::uint8_t, 4>& fear) {
    for (std::size_t k = 0; k < 4; ++k) {
        const auto r32 = [&]() { return static_cast<int>(next() % 32u); };
        int h = 0, fbase = 86;
        if (ai[k]) {
            h = 118 + r32();
        } else {
            switch (difficulty) {
                case 0: h = 70 + r32(); fbase = 100; break;
                case 1: h = 120 + r32(); break;
                case 2: h = r32() - 76; fbase = 40; break;
                case 3: h = 120 + r32(); break;
                default: h = 118 + r32(); break;
            }
        }
        hostility[k] = static_cast<std::uint8_t>(h & 0xFF);
        fear[k] = person_init_detail::clamp255(fbase + static_cast<int>(next() % 64u));
    }
}

// Lane GAPMISC r2: 0x702710, the press walker's vt+0xC (0x6F0320's refill, @0x6F05F3 / @0x6F062E):
// 0x5D1FB0 in full (the ctor 0x702640 already set +0x0A := 25), +0x28 &= ~1 (a man), the names
// re-rolled for a man (0x58DD20 on city+0x1210), 0x666CC0 again, the pairs above with the +0x20
// baseline vt+0x78 = 0x7029B0 at the Pos 0x5D1FB0 placed, then +0x58 := 6.
inline void reporter_init_702710(Entity& e, PersonInitCtx& c, const std::array<bool, 4>& ai,
                                 int difficulty) {
    using namespace person_init_detail;
    e.raw_tag = 25;
    civ_init2_5D1FB0(e, c);
    e.gender = 1;
    if (c.names) (void)c.names->roll(e.ethnic, false, c.rng, e.first_name, e.second_name);
    if (c.looks) (void)pick_appearance(e, *c.looks, c.rng);
    press_pairs_702710([&c]() { return c.rng.next_u32(); }, ai, difficulty, e.attitude_hostility,
                       e.attitude_fear);
    for (int k = 0; k < 4; ++k)
        e.attitude_crime[static_cast<std::size_t>(k)] =
            baseline(c, e, k, at_cell_col(e), at_cell_row(e));
    e.anim_set = 6;
}

// 0x6F1BE0: the hood init (class 29; +0xC4 is the ctor's 0, so the pose is rolled).
inline void hood_init2_6F1BE0(Entity& e, PersonInitCtx& c, int archetype = -1) {
    using namespace person_init_detail;
    person_init2_460640(e, c);
    if (c.looks) (void)pick_appearance(e, *c.looks, c.rng);   // pick #3
    hood_chargen_fill(e, c, archetype);                         // 0x4F2730
    hood_roll_pose(e, c.rng);                                  // rand(0x184) % 3 + 1, the fold
    for (int k = 0; k < 4; ++k) {
        const int h = c.k.hood_host_base + static_cast<int>(draw_mod(c, c.k.hood_host_range));
        const int f = static_cast<int>(draw_mod(c, c.k.hood_fear_range)) + c.k.hood_fear_base;
        set_pair(e, k, h, f);
    }
    for (int k = 0; k < 4; ++k)   // vt+0x9C = 0x6F96F0: 0x5A43B0(k, 0x6F9720(k))
        e.attitude_crime[static_cast<std::size_t>(k)] =
            baseline(c, e, k, at_cell_col(e), at_cell_row(e));
}

namespace person_init_detail {
// The two official inits share their shape (0x4870E0 / 0x4FBDC0 f.22-f.44).
inline void official_init2(Entity& e, PersonInitCtx& c, const CourtPos6& court, int host_base,
                           int host_range, int fear_base, int fear_range, int squeal) {
    civ_init2_5D1FB0(e, c);
    e.gender = 1;   // +0x28 bit 0 cleared
    if (c.names) (void)c.names->roll(e.ethnic, false, c.rng, e.first_name, e.second_name);
    if (c.looks) (void)pick_appearance(e, *c.looks, c.rng);   // pick #2
    if (court.col >= 0 && court.row >= 0) {                    // vt+4 SetPos(city+9218)
        e.fine_col = static_cast<std::uint16_t>(court.col);
        e.fine_row = static_cast<std::uint16_t>(court.row);
        e.sub_x = court.sub_x;
        e.sub_y = court.sub_y;
        e.home_col = static_cast<std::uint8_t>(court.col & 0xFF);   // +0x3E / +0x3F := the low bytes
        e.home_row = static_cast<std::uint8_t>(court.row & 0xFF);
        e.has_home = true;
    }
    for (int k = 0; k < 4; ++k) {
        const int h = host_base + static_cast<int>(draw_mod(c, host_range));
        const int f = static_cast<int>(draw_mod(c, fear_range)) + fear_base;
        set_pair(e, k, h, f);
        // 0x4871C0 / 0x4FBEC0 return a char: the sum wraps to a byte, then 0x5A43B0 stores it.
        e.attitude_crime[static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(
            squeal + e.attitude_hostility[static_cast<std::size_t>(k)] -
            e.attitude_fear[static_cast<std::size_t>(k)]);
    }
}
}  // namespace person_init_detail

// 0x4870E0: the judge (class 21): hostility rand(0x26B), fear rand(0x19F).
inline void judge_init2_4870E0(Entity& e, PersonInitCtx& c, const CourtPos6& court) {
    person_init_detail::official_init2(e, c, court, c.k.judge_host_base, c.k.judge_host_range,
                                       c.k.judge_fear_base, c.k.judge_fear_range, c.k.judge_squeal);
}

// 0x4FBDC0: the D.A. (class 22): hostility rand(0xC8), fear rand(0xC9), then +0x70 =
// rand(0xCA) % 128 + 0x80, the last draw.
inline void da_init2_4FBDC0(Entity& e, PersonInitCtx& c, const CourtPos6& court) {
    person_init_detail::official_init2(e, c, court, c.k.da_host_base, c.k.da_host_range,
                                       c.k.da_fear_base, c.k.da_fear_range, c.k.da_squeal);
    e.stealth = static_cast<std::uint8_t>(c.rng.next_u32() % 128u + 0x80u);
}

namespace person_init_detail {
// The per-gang pair loop shared by 0x702710 (@0x702755-@0x702897) and 0x468C80
// (@0x468CC5-@0x468E2C): the hostility draw by AI flag / AI level, vt+0x68, the fear draw
// rand(0x1FD), 0x5A42E0, then +0x20 := u8(squeal + h + (turf ? 0 : 20) - f) (the class's vt+0x78
// at the Pos 0x5D1FB0 left: 0x7029B0 with C[85], 0x468E30 with C[87]) through 0x5A43B0.
inline void level_pairs(Entity& e, PersonInitCtx& c, const std::array<bool, 4>& ai, int ai_level,
                        int squeal) {
    for (int k = 0; k < 4; ++k) {
        int h = 0, fear_base = 86;
        if (ai[static_cast<std::size_t>(k)]) {
            h = static_cast<int>(draw_mod(c, 32)) + 118;   // rand(0x2E2) / rand(0x2DC)
        } else {
            switch (ai_level) {
                case 0: h = static_cast<int>(draw_mod(c, 32)) + 70; fear_base = 100; break;
                case 1: case 3: h = static_cast<int>(draw_mod(c, 32)) + 120; break;
                case 2: h = static_cast<int>(draw_mod(c, 32)) - 76; fear_base = 40; break;
                default: h = static_cast<int>(draw_mod(c, 32)) + 118; break;   // rand(0x2E1 / 0x2DB)
            }
        }
        const int f = static_cast<int>(draw_mod(c, 64)) + fear_base;   // rand(0x1FD)
        set_pair(e, k, h, f);
        const auto K = static_cast<std::size_t>(k);
        const int off = (c.turf && c.turf(at_cell_col(e), at_cell_row(e), k)) ? 0 : 20;
        e.attitude_crime[K] = static_cast<std::uint8_t>(squeal + e.attitude_hostility[K] + off -
                                                        e.attitude_fear[K]);
    }
}
}  // namespace person_init_detail

// 0x702710, the press walker's vt+0xC (class 25, vtable 0x781E58, the org update
// 0x6EFA50 L41 on each new(0x7C)): 0x5D1FB0 in full (thunk 0x407ACC), the man bit (+0x28 &= ~1),
// the names re-rolled for a man on the session grids (0x405DF8 -> 0x58DD20), 0x666CC0 again
// (thunk 0x402E28), then per gang g: an AI gang (0x407AF4 -> 0x46C4B0, world+0x5FC[g] != 0)
// hostility rand(0x2E2) % 32 + 118; else by the AI level byte city+0x25BD: 0 -> % 32 + 70 and
// fear % 64 + 100, 1 / 3 -> % 32 + 120, 2 -> (% 32 - 76) as a byte and fear % 64 + 40, other ->
// rand(0x2E1) % 32 + 118; fear rand(0x1FD) % 64 + 86 where not named. Hostility by vt+0x68 (a
// byte store), fear by 0x405E7F (0x5A42E0, saturating), then +0x20 := 0x5A43B0(vt+0x78 =
// 0x7029B0: u8(C[85] + h + (turf ? 0 : 20) - f), at the 0x5D1FB0 pick position). Last +0x58 := 6.
inline void reporter_init2_702710(Entity& e, PersonInitCtx& c, const std::array<bool, 4>& ai,
                                  int ai_level, int reporter_squeal) {
    using namespace person_init_detail;
    civ_init2_5D1FB0(e, c);
    e.gender = 1;   // +0x28 &= ~1
    if (c.names) (void)c.names->roll(e.ethnic, false, c.rng, e.first_name, e.second_name);
    if (c.looks) (void)pick_appearance(e, *c.looks, c.rng);   // pick #2
    person_init_detail::level_pairs(e, c, ai, ai_level, reporter_squeal);
    e.anim_set = 6;   // +0x58
}

// (lane simrest round 5): 0x468C80, the class-24 keeper's vt+0xC (vtable
// 0x77E5B8 +0xC = thunk 0x401F7D), which 0x654C50 step 23 runs on each new(0x8C) 0x405B14 ->
// 0x468AB0 (the ctor has set +0x0A := 24): 0x5D1FB0 in full (thunk 0x407ACC, @0x468C85), +0x28 &=
// ~1 (a man, @0x468C8D), the names re-rolled for a man of his group (0x405DF8 -> 0x58DD20 on
// city+0x1210, @0x468CB4), 0x666CC0 again (thunk 0x402E28, @0x468CC0), then per gang g the pairs
// of the 0x702710 shape: an AI gang (0x407AF4 -> 0x46C4B0, world+0x5FC[g]) rand(0x2DC) % 32 + 118;
// else by city+0x25BD: 0 -> rand(0x2D7) % 32 + 70 with fear base 100, 1 / 3 -> rand(0x2D8 /
// 0x2DA) % 32 + 120, 2 -> (rand(0x2D9) % 32 - 76) as a byte with fear base 40, other ->
// rand(0x2DB) % 32 + 118; fear rand(0x1FD) % 64 + 86 where not named. Hostility by vt+0x68
// (0x5A2C50, a byte store), fear by 0x405E7F (0x5A42E0, saturating), then +0x20 := 0x5A43B0
// (vt+0x78 = 0x468E30: u8(C[87] + h + (turf ? 0 : 20) - f), at the 0x5D1FB0 pick). Nothing after
// the loop (no +0x58 store).
inline void keeper_init2_468C80(Entity& e, PersonInitCtx& c, const std::array<bool, 4>& ai,
                                int ai_level) {
    using namespace person_init_detail;
    e.raw_tag = 24;
    civ_init2_5D1FB0(e, c);
    e.gender = 1;   // +0x28 &= ~1
    if (c.names) (void)c.names->roll(e.ethnic, false, c.rng, e.first_name, e.second_name);
    if (c.looks) (void)pick_appearance(e, *c.looks, c.rng);   // pick #2
    level_pairs(e, c, ai, ai_level, c.k.religious_squeal);
}

}  // namespace goc::core
