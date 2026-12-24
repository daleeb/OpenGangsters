#include "core/fire/fire_system.h"

#include <algorithm>

#include "core/combat/choreo.h"
#include "core/economy/economy.h"
#include "core/entity/person_class.h"
#include "core/map/gang_host.h"   // S41: vacate_cell (0x525710 null arm)
#include "core/move/movement.h"   // The city+0x94C/+0x955 facings
#include "core/move/reporter_patrol.h"   // The org / reporter walk
#include "core/orders/order_system.h"   // CivicSentiment channels
#include "core/police/justice.h"
#include "core/sim/keeper_attitudes.h"   // keeper_crime_baseline
#include "core/sim/gang.h"   // GangDef (the 0x4DE430 gang-host arm)
#include "core/sim/sim_log.h"

namespace goc::core {
namespace {

// (lane gapcity round 3): retail's footprint walks step the block's column-major
// pointer array (0x627700 / 0x58ED30 / 0x6FD910: `++v5` over 5 x 5); the recode stores the cells
// row-major, so retail's k-th cell is recode sub 5 * (k % 5) + k / 5.
inline int retail_walk_sub(int k) { return 5 * (k % 5) + k / 5; }

// Resolve a struck cell to its footprint master (parts forward works state).
Cell* master_of(CityGrid& grid, Cell* c) {
    if (!c) return nullptr;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
        Cell* m = grid.at_mutable(c->master_col, c->master_row);
        if (m) return m;
    }
    return c;
}

// %21+80 damage roll (RNG call-site tags 0x267/0x268 and 0x26E/0x26F).
int roll_80_100(IRng& rng) { return static_cast<int>(rng.next_u32() % 21u) + 80; }

// ---- projectile flight helpers ----------------------------------------

// byte_7BFC20 (.data, initialized): the 35-entry flight arc 0x721DD0 reads
// as altitude +0x1E = byte_7BFC20[34*t/T]. Indices past 34 (the next .data
// bytes are 13 zeros, then string constants) only arise on the tick a
// projectile lands or dies, where 0x721DD0 overwrites the byte (molotov
// landing) or deletes the object — never observable, so they read as 0.
constexpr std::uint8_t kFlightArc[35] = {
    0,  4,  8,  12, 15, 18, 21, 23, 25, 27, 29, 31, 32, 33, 34, 35, 36, 36,
    36, 36, 37, 36, 36, 36, 36, 35, 34, 33, 32, 31, 29, 27, 25, 23, 21};

std::uint8_t flight_arc(std::int32_t elapsed, std::int32_t flight) {
    if (flight <= 0) return 0;   // see spawn_thrown_projectile's T guard
    const std::int32_t i = 34 * elapsed / flight;
    return (i >= 0 && i < 35) ? kFlightArc[i] : 0;
}

// The 16.16 sine ring dword_8FCE7C points at (Trig_FixedPointTables_Init
// 0x6AF560: n = 256 ring = &unk_8FF19C, entry i = round-half-away(sin(i *
// 3.1415926536 / 128) * 65536)), first quadrant; the ring is symmetric
// (LUT[128 - i] == LUT[i]) and the projectile math reads indices 0..128
// only. Every entry's fraction sits >= 0.04 from the .5 rounding edge, so
// the x87 precision mode cannot move one (pinned by fire_projectile_sine_
// ring_matches_the_retail_builder).
constexpr std::int32_t kSineQuadrant[65] = {
    0,     1608,  3216,  4821,  6424,  8022,  9616,  11204, 12785, 14359,
    15924, 17479, 19024, 20557, 22078, 23586, 25080, 26558, 28020, 29466,
    30893, 32303, 33692, 35062, 36410, 37736, 39040, 40320, 41576, 42806,
    44011, 45190, 46341, 47464, 48559, 49624, 50660, 51665, 52639, 53581,
    54491, 55368, 56212, 57022, 57798, 58538, 59244, 59914, 60547, 61145,
    61705, 62228, 62714, 63162, 63572, 63944, 64277, 64571, 64827, 65043,
    65220, 65358, 65457, 65516, 65536};

// 0x609170 (Pos6 renormalise): a sub byte read UNSIGNED >= 96 carries into
// the cell, the carry itself computed on the SIGNED byte.
void renormalise6(Projectile& p) {
    if (static_cast<std::uint8_t>(p.sub_x) >= 0x60) {
        const int v = 96 * (static_cast<std::int16_t>(p.col) + 200) + p.sub_x;
        p.col = static_cast<std::uint16_t>(v / 96 - 200);
        p.sub_x = static_cast<std::int8_t>(v % 96);
    }
    if (static_cast<std::uint8_t>(p.sub_y) >= 0x60) {
        const int v = 96 * (static_cast<std::int16_t>(p.row) + 200) + p.sub_y;
        p.row = static_cast<std::uint16_t>(v / 96 - 200);
        p.sub_y = static_cast<std::int8_t>(v % 96);
    }
}

// 0x721DD0's movement block: widen to the i16-sub form (0x609A90), add
// step * velocity, renormalise (0x609A00: an i16 sub read unsigned >= 96
// carries), narrow back (0x606390). The cell re-attach on a cell change
// (old vt+0x34, new vt+0x30) is implicit — the recode keys projectiles by
// position (the view buckets them per cell each frame).
void fly(Projectile& p, int step) {
    auto col = static_cast<std::int16_t>(p.col);
    auto row = static_cast<std::int16_t>(p.row);
    auto sx = static_cast<std::int16_t>(p.sub_x + step * p.vel_x);
    auto sy = static_cast<std::int16_t>(p.sub_y + step * p.vel_y);
    if (static_cast<std::uint16_t>(sx) >= 0x60) {
        const int v = 96 * (col + 200) + sx;
        col = static_cast<std::int16_t>(v / 96 - 200);
        sx = static_cast<std::int16_t>(v % 96);
    }
    if (static_cast<std::uint16_t>(sy) >= 0x60) {
        const int v = 96 * (row + 200) + sy;
        row = static_cast<std::int16_t>(v / 96 - 200);
        sy = static_cast<std::int16_t>(v % 96);
    }
    p.col = static_cast<std::uint16_t>(col);
    p.row = static_cast<std::uint16_t>(row);
    p.sub_x = static_cast<std::int8_t>(sx);
    p.sub_y = static_cast<std::int8_t>(sy);
}

// frame += speed (u8), then `if (n <= frame) frame %= n` on the current
// model row (sprite, +0x11, the NORMAL-view facing +0x0E).
void step_frame(Projectile& p, int speed) {
    const auto f = static_cast<std::uint8_t>(p.frame + speed);
    const int n =
        FireSystem::projectile_frame_count(p.sprite, p.landed, p.facing);
    p.frame = (n <= f) ? static_cast<std::uint8_t>(f % n) : f;
}

// The flight step shared by kinds 0/1/3: arc from the new t, the last
// partial step (T + speed - t, an i16) once t has passed T.
void advance_flight(Projectile& p, int speed) {
    step_frame(p, speed);
    p.altitude = flight_arc(p.elapsed, p.fuse);
    const int step = p.elapsed < p.fuse
                         ? speed
                         : static_cast<std::int16_t>(p.fuse + speed - p.elapsed);
    fly(p, step);
}

// The struck cell's GetType (vt+0x20, signed char) — the recode's cell
// type byte, as every other vt+0x20 port reads it; -1 = no cell.
int struck_type(const CityGrid* grid, const Projectile& p) {
    if (!grid) return -1;
    const Cell* c = grid->at(p.col, p.row);
    return c ? static_cast<std::int8_t>(c->type) : -1;
}

}  // namespace

const AppearanceRegistry& FireSystem::registry(const CityGrid& grid) {
    if (ext_registry_ && ext_registry_->valid()) return *ext_registry_;
    if (!derived_.valid()) derived_ = AppearanceRegistry::derive_from_grid(grid);
    return derived_;
}

std::int32_t FireSystem::sine_ring(int i) {   // i in 0..128
    if (i < 0 || i > 128) return 0;
    return kSineQuadrant[i <= 64 ? i : 128 - i];
}

// Math_mulSin 0x60AC10 / Math_mulCos 0x60AC50 on a u8 heading (every shift
// lands on a non-negative product: the sign folds come first).
int FireSystem::mul_sin(std::uint8_t a, int r) {
    const std::int64_t rr = r;
    if (a <= 0x80) return static_cast<int>((rr * sine_ring(a)) >> 16);
    return -static_cast<int>(
        (rr * sine_ring(static_cast<std::uint8_t>(a + 0x80))) >> 16);
}
int FireSystem::mul_cos(std::uint8_t a, int r) {
    const std::int64_t rr = r;
    const auto q = static_cast<std::uint8_t>(a + 64);
    if (q <= 0x80) return -static_cast<int>((rr * sine_ring(q)) >> 16);
    return static_cast<int>(
        (rr * sine_ring(static_cast<std::uint8_t>(a - 64))) >> 16);
}

// Pos6_headingTo 0x60A970 over the fine deltas (96*dCell - subA + subB):
// 0 = -y, 64 = +x, 128 = +y, 192 = -x; exact diagonals 32/96/160/224;
// otherwise a 5-probe binary search (start 16 or 48, steps 8/4/2/1/0) on
// f(k) = |dx|*LUT[64-k] - |dy|*LUT[k], folded into the quadrant.
std::uint8_t FireSystem::heading_to(int dx, int dy) {
    if (dx == 0) {
        if (dy == 0) return 0;
        return dy < 0 ? 0 : 0x80;
    }
    if (dy == 0) return dx >= 0 ? 64 : 192;
    const std::int64_t ady = dy < 0 ? -static_cast<std::int64_t>(dy) : dy;
    const std::int64_t adx = dx < 0 ? -static_cast<std::int64_t>(dx) : dx;
    if (ady == adx) {
        if (dx >= 0) return dy >= 0 ? 96 : 32;
        return dy >= 0 ? 160 : 224;
    }
    // The decompile's two nested loops flattened: every probe halves the
    // step first; f < 0 steps down (or stops once the step is spent), f > 0
    // steps up (likewise), f == 0 stops.
    int k = (ady <= adx) ? 48 : 16;
    int step = 16;
    for (;;) {
        step >>= 1;
        const std::int64_t f = adx * sine_ring(64 - k) - ady * sine_ring(k);
        if (f == 0 || step == 0) break;
        k += f < 0 ? -step : step;
    }
    if (dx < 0) return static_cast<std::uint8_t>(dy < 0 ? 256 - k : k + 128);
    return static_cast<std::uint8_t>(dy < 0 ? k : 128 - k);
}

int FireSystem::projectile_frame_count(int sprite, int detail, int facing) {
    // Stock VehicleAndStreetFurnitureSprites.dat part counts (the bank's
    // type records; layout): record 0 = 2 details
    // x 4 facings x 1 part; 10 = the molotov, 8 facings x 12 spin frames +
    // a 1-facing 8-frame burst row; 11 = the bomb, 8 x 12 (one detail); 12 =
    // the scatter flame, two 1-facing 8-frame rows.
    switch (sprite) {
        case 10:
            if (detail == 0 && facing >= 0 && facing < 8) return 12;
            if (detail == 1 && facing == 0) return 8;
            break;
        case 11:
            if (detail == 0 && facing >= 0 && facing < 8) return 12;
            break;
        case 12:
            if ((detail == 0 || detail == 1) && facing == 0) return 8;
            break;
        default:   // record 0 (and the guard): one part
            break;
    }
    return 1;
}

void FireSystem::spawn_projectile(int kind, std::uint16_t col, std::uint16_t row,
                                  std::uint32_t owner_index1, IRng& rng) {
    // Root/base ctors (0x712580 / 0x7219F0) zero the facing/frame/model
    // bytes, the velocity, t and T; 0x721AC0's untargeted branch then sets
    // +0x0C per kind — 0 -> 10, 2 -> 12, 3 -> 11 — and leaves kind 1's at
    // the root's 0 (@0x721C5D..0x721C87: no case for 1).
    Projectile p;
    p.kind = static_cast<std::uint8_t>(kind);
    p.col = col;
    p.row = row;
    p.owner_index1 = owner_index1;
    p.armed = kind != 2;
    p.sprite = kind == 0 ? 10 : kind == 2 ? 12 : kind == 3 ? 11 : 0;
    if (kind == 2) {
        // RNG draws in the ctor's order (tags 0x205..0x20A): the jitter
        // magnitudes and their sign coins per axis, T, the start frame.
        const int jx = static_cast<int>(rng.next_u32() % 15u);
        const int sxs = (rng.next_u32() & 1u) == 0 ? 1 : -1;
        const int jy = static_cast<int>(rng.next_u32() % 15u);
        const int sys = (rng.next_u32() & 1u) == 0 ? 1 : -1;
        p.sub_x = static_cast<std::int8_t>(
            static_cast<std::uint8_t>(p.sub_x + jx * sxs));
        p.sub_y = static_cast<std::int8_t>(
            static_cast<std::uint8_t>(p.sub_y + jy * sys));
        renormalise6(p);
        p.fuse = static_cast<std::int32_t>(rng.next_u32() % 25u) + 20;
        p.frame = static_cast<std::uint8_t>(
            rng.next_u32() % static_cast<std::uint32_t>(projectile_frame_count(
                                 p.sprite, p.landed, p.facing)));
    } else {
        p.fuse = 166;
    }
    p.elapsed = 0;
    projectiles_.push_back(p);
}

void FireSystem::spawn_thrown_projectile(
    int kind, std::uint16_t from_col, std::uint16_t from_row,
    std::int8_t from_sx, std::int8_t from_sy, std::uint16_t to_col,
    std::uint16_t to_row, std::int8_t to_sx, std::int8_t to_sy,
    std::uint32_t owner_index1, bool armed) {
    Projectile p;
    p.kind = static_cast<std::uint8_t>(kind);
    p.col = from_col;
    p.row = from_row;
    p.sub_x = from_sx;
    p.sub_y = from_sy;
    p.owner_index1 = owner_index1;
    p.armed = armed;
    p.sprite = 0;   // root ctor; set per kind below
    const auto delta = [&](int a_cell, int a_sub, int b_cell, int b_sub) {
        return 96 * (b_cell - a_cell) - a_sub + b_sub;   // 0x60AC90/0x60ACC0
    };
    const auto sign = [](int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); };
    // 0x608010 / 0x608050: the delta signs from the ORIGIN (they also pick
    // the facing bytes below).
    const int sx = sign(delta(static_cast<std::int16_t>(p.col), p.sub_x,
                              static_cast<std::int16_t>(to_col), to_sx));
    const int sy = sign(delta(static_cast<std::int16_t>(p.row), p.sub_y,
                              static_cast<std::int16_t>(to_row), to_sy));
    // The 10-unit nudge toward the target: along y when the target shares
    // the origin's COLUMN (the ctor compares the col words only), else
    // along x — a byte add, then the 0x609170 carry.
    if (to_col == from_col)
        p.sub_y = static_cast<std::int8_t>(
            static_cast<std::uint8_t>(p.sub_y + 10 * sy));
    else
        p.sub_x = static_cast<std::int8_t>(
            static_cast<std::uint8_t>(p.sub_x + 10 * sx));
    renormalise6(p);
    if (kind == 0) p.sprite = 10;
    else if (kind == 1 || kind == 3) p.sprite = 11;
    // Heading, deltas and velocity from the NUDGED position.
    const int dx = delta(static_cast<std::int16_t>(p.col), p.sub_x,
                         static_cast<std::int16_t>(to_col), to_sx);
    const int dy = delta(static_cast<std::int16_t>(p.row), p.sub_y,
                         static_cast<std::int16_t>(to_row), to_sy);
    const std::uint8_t h = heading_to(dx, dy);
    p.vel_x = static_cast<std::int16_t>(mul_sin(h, 12));
    p.vel_y = static_cast<std::int16_t>(mul_cos(h, 12));
    const int avx = p.vel_x < 0 ? -p.vel_x : p.vel_x;
    const int avy = p.vel_y < 0 ? -p.vel_y : p.vel_y;
    if (avx <= avy)
        p.fuse = p.vel_y != 0 ? dy / p.vel_y : 1;
    else
        p.fuse = dx / p.vel_x;
    if (p.fuse < 1) p.fuse = 1;   // recode guard (header note)
    p.elapsed = 0;
    // city+0x94C / +0x955 3x3 direction -> facing tables (the movement
    // ctor tables, spec §5.4).
    p.facing = MovementSystem::facing_from_delta(sx, sy);
    p.facing_flip = MovementSystem::flip_from_delta(sx, sy);
    projectiles_.push_back(p);
}

// 0x721DD0 — one object per call in the city+0x23CC list order (0x663EF0's
// walk; ret 0 unlinks + deletes). `speed` = the tickScale byte city+0x16D8.
// Landing: cellAt(pos) GetType 1..11 + armed -> the cell's vt+0xD0 violence
// event (0x524820 = cell_violence_event) with the per-kind fire kind; a
// molotov / bomb landing on any OTHER cell (GetType <= 0 or > 11, armed or
// not) runs the street handler instead:  ports
// the molotov's 0x7224D0 (street_molotov below). The bomb's 0x722610 is the
// same walk calling vt+0x30 (0x5DB940 the civilian drift / 0x4633F0 the
// gang person / 0x5A3A70 die-in-place): street_bomb below. Kind 1's post-event
// block re-dress and the flame's are redress_block below (1.3).
// 0x7224D0, the molotov's street handler. The world point is
// (96 col + sub_x, 96 row + sub_y); the 3x3 loop never moves its lookup
// (0x402851 always takes the projectile's own cell - the
// disasm-proven quirk), so the own cell's occupant chain is walked NINE
// times and every object with kind byte +0x0A >= 0x10 and |dx| < 40,
// |dy| < 40 world px gets vt+0x90 each time - on the person classes the
// set-on-fire 0x5DC080. The first call takes a live person out of the
// alive state, so calls 2..9 return at once (no further RNG draws).
// Vehicles are never reached - every vehicle ctor writes a class byte under 0x10
// (root 0x712580 @0x71259E: 3; 0x620D80 @0x620E1B: 8; 0x52B230 @0x52B26A: 9; 0x725C50
// @0x725C9D: 10; 0x4A5050 @0x4A5098: 11; 0x605EB0 @0x605EF2: 12; 0x5FA0D0 @0x5FA105: 13), and
// the loop's `cmp cl, 10h; jb` (@0x722580-@0x722586) skips them, so the persons-only walk IS
// retail's. A rider is off the cell chain (boarding unlinks him, goal 10 phase 1 0x460AE0
// -> 0x712810) and a held man is skipped by 0x5DC080's state test, so `aboard` /
// `custody` men are not walked. vt+0x90 by class is `ignite` (0x4E25C0 / 0x6E1140 / 0x5DC080).
// 0x5DC080's caller side: a no-door ignition is the Die at once (@0x5DC203); the man is
// left in the burning state for it. Without ctx.die (unit tests) the legacy fold stands: the body
// at once (action 13) and the `fallen` queue for World's team-arm drain.
// (vt+0x90 by class): 28 / 31 = 0x4E25C0 = 0x5DC080, THEN (whether or not it lit him,
// even on a front who is already dead) the posted man's hand-over: the cell at his
// post whose vt+0xA8 is he gets vt+0xAC(+0x74), the cell passes to his gang command
// (0x525710's teardown arm for him, the class-30 install arm for the command). The recode's
// posted bit is the cell's runner_entity link (the raw-29 stand-in is cell-named too).
// 29 / police / civilians = 0x5DC080 alone; 30 = 0x6E1140, the Die at once (die_at_once).
// The same write as hand_over_team's class-28 Die arm (0x4C7700).
static void ignite(const FireContext& ctx, Entity& e, std::size_t i, const BurnEnv& be, IRng& rng) {
    bool no_door = false;
    if (set_on_fire(e, be, rng, &no_door) && no_door) {
        if (ctx.die) {
            ctx.die(i, 0, 0);
        } else {
            e.burning = false;
            e.action = 13;
            if (ctx.fallen) ctx.fallen->push_back(static_cast<std::uint32_t>(i) + 1);
        }
    }
    if (!ctx.grid || e.kind != EntityKind::Person || e.gang < 0) return;
    const std::uint32_t i1 = static_cast<std::uint32_t>(i) + 1;
    const GangCommands* cmds = ctx.justice ? ctx.justice->gang_commands() : nullptr;
    if (!field_class(person_class(e, i1, cmds))) return;
    for (Cell& c : ctx.grid->cells_mutable()) {
        if (c.runner_entity != i1) continue;
        c.runner_entity = 0;
        const bool ours = c.runner_gang == e.gang ||
                          (c.premises && c.premises->owner_gang == e.gang);
        if (c.type >= 1 && c.type <= 11 && ours) set_gang_host(*ctx.grid, c, e.gang);
    }
}

void FireSystem::street_molotov(const FireContext& ctx, const Projectile& p,
                                IRng& rng) {
    if (!ctx.entities) return;
    const int px = 96 * static_cast<int>(p.col) + p.sub_x;
    const int py = 96 * static_cast<int>(p.row) + p.sub_y;
    BurnEnv be;
    be.grid = ctx.grid;
    be.movement = ctx.movement;
    be.civilians = ctx.civilians;
    auto& all = ctx.entities->all_mutable();
    for (int pass = 0; pass < 9; ++pass)
        for (std::size_t i = 0; i < all.size(); ++i) {
            Entity& e = all[i];
            if (e.kind != EntityKind::Person || e.raw_tag < 0x10) continue;
            // OB-2: keep the impact point fixed while moving the lookup cell.
            const bool neighbours = ctx.grid && ctx.grid->fix_original_bugs();
            if (e.fine_col != p.col + (neighbours ? pass % 3 - 1 : 0) ||
                e.fine_row != p.row + (neighbours ? pass / 3 - 1 : 0)) continue;
            if (e.aboard || e.custody) continue;
            const int dx = 96 * static_cast<int>(e.fine_col) + e.sub_x - px;
            const int dy = 96 * static_cast<int>(e.fine_row) + e.sub_y - py;
            if ((dx < 0 ? -dx : dx) >= 40 || (dy < 0 ? -dy : dy) >= 40)
                continue;
            // A German host, or the command's own vt+0x90 0x6E1140.
            const GangCommands* cmds = ctx.justice ? ctx.justice->gang_commands() : nullptr;
            be.die_at_once = host_german_ ||
                             person_class(e, static_cast<std::uint32_t>(i) + 1, cmds) == 30;
            // No door is the vt+0x30 at once (0x5DC080 @0x5DC203).
            ignite(ctx, e, i, be, rng);
        }
}

void FireSystem::street_bomb(const FireContext& ctx, const Projectile& p,
                             IRng& rng) {
    if (!ctx.entities) return;
    const int px = 96 * static_cast<int>(p.col) + p.sub_x;
    const int py = 96 * static_cast<int>(p.row) + p.sub_y;
    auto& all = ctx.entities->all_mutable();
    for (int pass = 0; pass < 9; ++pass)
        for (std::size_t i = 0; i < all.size(); ++i) {
            Entity& e = all[i];
            if (e.kind != EntityKind::Person || e.raw_tag < 0x10) continue;
            // OB-2: keep the impact point fixed while moving the lookup cell.
            const bool neighbours = ctx.grid && ctx.grid->fix_original_bugs();
            if (e.fine_col != p.col + (neighbours ? pass % 3 - 1 : 0) ||
                e.fine_row != p.row + (neighbours ? pass / 3 - 1 : 0)) continue;
            if (!e.on_map() && !e.burning) continue;
            const int dx = 96 * static_cast<int>(e.fine_col) + e.sub_x - px;
            const int dy = 96 * static_cast<int>(e.fine_row) + e.sub_y - py;
            if ((dx < 0 ? -dx : dx) >= 40 || (dy < 0 ? -dy : dy) >= 40)
                continue;
            int wx = 0, wy = 0;
            const bool has_walk = ctx.movement && ctx.movement->walk_dir(i, wx, wy);
            // The walk's vt+0x30 (0x722610 @0x722710) is a gang head's
            // team arm too (0x4C7700 / 0x496FF0). With ctx.die it is the full class Die
            // (the command / a lieutenant do not take 0x5DB940's fall); without, the legacy
            // inline fall and World's drain of `fallen`.
            if (ctx.die_walk) {
                ctx.die_walk(i, has_walk, wx, wy);
            } else if (ctx.die) {
                ctx.die(i, wx, wy);
            } else if (person_die_drift(e, ctx.grid, wx, wy, rng, has_walk,
                                        ctx.movement ? ctx.movement->actions() : nullptr) &&
                       ctx.fallen) {
                ctx.fallen->push_back(static_cast<std::uint32_t>(i) + 1);
            }
        }
}

void FireSystem::tick(const FireContext& ctx, IRng& rng, int tick_scale) {
    if (projectiles_.empty()) {
        if (ctx.heavy) tick_fire_visuals(ctx, rng);
        return;
    }
    const int speed = tick_scale > 0 ? tick_scale : 1;
    std::size_t out = 0;
    for (std::size_t i = 0; i < projectiles_.size(); ++i) {
        Projectile p = projectiles_[i];
        const bool moving = p.vel_x != 0 || p.vel_y != 0;
        bool alive = true;
        int strike = 0;   // fire kind to apply at the projectile's cell
        switch (p.kind) {
            case 0: {   // molotov
                p.elapsed += speed;
                if (moving && p.landed == 0) advance_flight(p, speed);
                if (p.elapsed < p.fuse) {
                    p.frame = static_cast<std::uint8_t>(
                        p.frame %
                        projectile_frame_count(p.sprite, p.landed, p.facing));
                    break;
                }
                if (p.landed == 0 && moving) {
                    // Impact: the burst model row from frame 0.
                    p.landed = 1;
                    p.facing = 0;
                    p.facing_flip = 0;
                    p.frame = 0;
                    p.altitude = 0;
                    break;
                }
                const auto f = static_cast<std::uint8_t>(p.frame + speed);
                const int n =
                    projectile_frame_count(p.sprite, p.landed, p.facing);
                p.frame = f;
                if (n > f) break;   // the row plays out first
                p.frame = static_cast<std::uint8_t>(f % n);
                alive = false;
                {
                    const int t = struck_type(ctx.grid, p);
                    if (t >= 1 && t <= 11) {
                        if (p.armed) strike = 2;
                    } else if (ctx.grid && ctx.grid->at(p.col, p.row)) {
                        street_molotov(ctx, p, rng);   // 0x7224D0
                    }
                }
                break;
            }
            case 1: {   // incendiary: always advances (no moving test)
                p.elapsed += speed;
                advance_flight(p, speed);
                if (p.elapsed <= p.fuse) break;   // detonates once t > T
                alive = false;
                {
                    const int t = struck_type(ctx.grid, p);
                    if (t >= 1 && t <= 11 && p.armed) strike = 3;
                }
                break;
            }
            case 2: {   // scatter bomblet: visual only
                const auto f = static_cast<std::uint8_t>(p.frame + speed);
                if (p.landed != 0) {
                    p.frame = f;
                    alive = projectile_frame_count(p.sprite, p.landed,
                                                   p.facing) > f;
                    break;
                }
                p.frame = static_cast<std::uint8_t>(
                    f % projectile_frame_count(p.sprite, 0, p.facing));
                // The landing test reads t BEFORE this tick's advance.
                if (p.fuse <= p.elapsed) {
                    p.landed = 1;
                    p.frame = 0;
                    p.facing = 0;
                    p.facing_flip = 0;
                }
                p.elapsed += speed;
                break;
            }
            case 3: {   // bomb
                p.elapsed += speed;
                if (moving) advance_flight(p, speed);
                if (p.fuse > p.elapsed) break;
                alive = false;
                {
                    const int t = struck_type(ctx.grid, p);
                    if (t >= 1 && t <= 11) {
                        if (p.armed) strike = 1;
                    } else if (ctx.grid && ctx.grid->at(p.col, p.row)) {
                        street_bomb(ctx, p, rng);   // 0x722610
                    }
                }
                break;
            }
            default:   // 0x721DD0 default case: ret 0
                alive = false;
                break;
        }
        // In-walk, like retail (no RNG is drawn by the flight steps, and no
        // event adds to this list, so the order of draws is the walk's).
        if (strike != 0)
            cell_violence_event(ctx, p.col, p.row, strike, p.owner_index1,
                                rng);
        // Kind 1's block notify right after the event (0x721DD0
        // @0x722212, inside the same armed/type test).
        if (strike == 3) redress_block(ctx, p.col, p.row, rng);
        if (alive) projectiles_[out++] = p;
    }
    projectiles_.resize(out);
    if (ctx.heavy) tick_fire_visuals(ctx, rng);
}

// ---- FireVisual's flag frames + 0x5560B0 / 0x528170 / 0x529140 -------

void FireSystem::tick_fire_visuals(const FireContext& ctx, IRng& rng) {
    if (fire_visuals_.empty()) return;
    std::size_t out = 0;
    for (std::size_t i = 0; i < fire_visuals_.size(); ++i) {
        FireVisualTimer t = fire_visuals_[i];
        if (t.frame == t.flag_frame) {
            for (int k = 0; k < t.calls; ++k)
                redress_block(ctx, t.col, t.row, rng);
        }
        // The timer outlives the flag frame (the decal particles it spawns live
        // on): its last row spawns at update rows - 1 and that particle's bank runs out kBankFrames
        // updates later (0x51DAB0 returns 0 at frame count), nothing else in it touches the sim.
        ++t.frame;
        if (t.frame < FireVisualTimer::kTrackRows[t.track & 1] + FireVisualTimer::kBankFrames)
            fire_visuals_[out++] = t;
    }
    fire_visuals_.resize(out);
}

void FireSystem::redress_block(const FireContext& ctx, std::uint16_t col,
                               std::uint16_t row, IRng& rng) {
    if (!ctx.grid) return;
    const int bc = col / 5, br = row / 5;
    for (int x = 1; x <= 3; ++x) {
        for (int y = 1; y <= 3; ++y) {
            Cell* c = ctx.grid->at_mutable(
                static_cast<std::uint16_t>(bc * 5 + x),
                static_cast<std::uint16_t>(br * 5 + y));
            if (!c) continue;
            // vt+0x20 of a footprint part forwards to its master (0x6B79A0).
            const Cell* pm = master_of(*ctx.grid, c);
            const int t = static_cast<std::int8_t>(pm ? pm->type : c->type);
            if (t > 0 && t < 11) redress_cell(ctx, *c, rng);
        }
    }
}

CellProp FireSystem::rubble_prop(std::uint8_t side) {
    // 0x529140: 0x18-byte object, kind byte 3, word +12 = 31; facing (+14) and
    // flipped facing (+16) by side, at the sub-point facing the ruined cell.
    static constexpr std::uint8_t kFacing[4] = {0, 1, 2, 3};
    static constexpr std::uint8_t kFlip[4] = {2, 3, 0, 1};
    static constexpr std::int8_t kSubX[4] = {95, 48, 0, 48};
    static constexpr std::int8_t kSubY[4] = {48, 95, 48, 0};
    CellProp p;
    p.type_idx = 31;
    p.kind = 3;
    p.facing = kFacing[side & 3];
    p.facing_flip = kFlip[side & 3];
    p.sub_x = kSubX[side & 3];
    p.sub_y = kSubY[side & 3];
    return p;
}

void FireSystem::redress_cell(const FireContext& ctx, Cell& cell, IRng& rng) {
    if (!ctx.grid) return;
    CityGrid& grid = *ctx.grid;
    // vt+0xC8 = the damage state; the recode keeps it on the footprint master.
    const Cell* m = master_of(grid, &cell);
    if (!m) return;
    // 0x528170 state 1 or 2 sets the cell's own bit 14 and draws nothing
    // (the layer-0 variant grids and the post-pass floor of 0x5C7430).
    if (m->works_state == 1 || m->works_state == 2) {
        cell.works_bit14 = true;
        return;
    }
    if (m->works_state != 3) return;

    const int x = cell.fine_col, y = cell.fine_row;
    const auto neighbour = [&](int nx, int ny) -> Cell* {
        if (nx < 0 || ny < 0) return nullptr;
        return grid.at_mutable(static_cast<std::uint16_t>(nx),
                               static_cast<std::uint16_t>(ny));
    };

    // 0x529140: the street neighbours take rubble, in W, N, E, S order.
    static constexpr int kDx[4] = {-1, 0, 1, 0};
    static constexpr int kDy[4] = {0, -1, 0, 1};
    for (std::uint8_t side = 0; side < 4; ++side) {
        Cell* n = neighbour(x + kDx[side], y + kDy[side]);
        if (!n || n->type != 0) continue;
        n->props.push_back(rubble_prop(side));
        rubble_.push_back({n->fine_col, n->fine_row, side});
    }

    // The mask: per level, N=8, E=4, W=2, S=1 for each level the neighbour has
    // when it is built (GetType > 0) and not itself a state-3 building.
    std::array<std::uint8_t, 10> mask{};
    const auto add = [&](int nx, int ny, std::uint8_t bit) {
        Cell* n = neighbour(nx, ny);
        if (!n) return;
        const int t = static_cast<std::int8_t>(n->type);
        if (t <= 0) return;
        if (t < 11) {
            const Cell* nm = master_of(grid, n);
            if (nm && nm->works_state == 3) return;
        }
        for (std::size_t i = 0; i < n->levels.size() && i < mask.size(); ++i)
            mask[i] = static_cast<std::uint8_t>(mask[i] | bit);
    };
    add(x, y - 1, 8);
    add(x + 1, y, 4);
    add(x - 1, y, 2);
    add(x, y + 1, 1);

    // The re-skin. Stock banks hold one record each, so rand % n only matters
    // for the draws; the words are record (rand % n), word (mask).
    const AppearanceRegistry& reg = registry(grid);
    if (reg.bank_a.empty() || reg.bank_b.empty() || reg.bank_c.empty()) return;
    const std::size_t n = cell.levels.size();
    if (n == 0) return;
    const auto pick = [&](const AppearanceRegistry::RuinBank& bank,
                          std::size_t level) {
        const std::size_t rec = rng.next_u32() % bank.size();
        return bank[rec][mask[level < mask.size() ? level : 0] & 15u];
    };
    cell.levels[n - 1] = (n == 1) ? reg.bank_a[0][0] : reg.bank_b[0][0];
    cell.def_tile_lo = reg.ruin_def_lo;     // +0x0E := game[518][0]
    cell.def_tile_hi = 0xFFFF;              // +0x10 := -1
    const bool roofed = n <= cell.level_lifts.size() &&
                        (cell.level_lifts[n - 1] & 1u) != 0;
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (i == 0) {
            cell.levels[i] = pick(reg.bank_a, i);   // 0x1DB / 0x1DE
        } else if (roofed && n - i == 2) {
            cell.levels[i] = pick(reg.bank_c, i);   // 0x1DC
        } else {
            cell.levels[i] = pick(reg.bank_b, i);   // 0x1DD / 0x1DF
        }
    }
}

// ---- 0x524820 Cell_OnViolenceEvent + vt+0x84 damage twins -------------------

long long FireSystem::apply_damage(const FireContext& ctx, Cell& master,
                                   int fire_kind, int skill, IRng& rng) {
    // severity/state by kind (§4.8 / 13 §2.3): bomb -> state 3 (m 4),
    // molotov -> 2 (m 2), torch -> 1 (m 1).
    const int m = (fire_kind == 1) ? 4 : (fire_kind == 2 ? 2 : 1);
    const int state = (fire_kind == 1) ? 3 : (fire_kind == 2 ? 2 : 1);

    if (master.type == 8) {
        // Municipal twin (0x6FD9D0): state by kind, works are always 1 week.
        master.works_state = static_cast<std::uint8_t>(state);
        master.works_weeks = 1;
        // Every vt+0x84 twin clears the operational bit and sets
        // the window bit (`flags & 0xFEFF | 0x40`).
        master.order_flags = static_cast<std::uint16_t>((master.order_flags & ~0x100u) | 0x40u);
        return 0;
    }

    if (master.premises && master.premises->ill_type <= 14 && ctx.econ &&
        static_cast<std::size_t>(master.premises->ill_type) <
            ctx.econ->illegal_records.size()) {
        // Premises twin (0x6EE290): robustness r from the illegal record.
        const auto& rec =
            ctx.econ->illegal_records[static_cast<std::size_t>(
                master.premises->ill_type)];
        const int r = rec.size;
        const int tier = r <= 1 ? 10 : (r <= 3 ? 15 : 20);
        const long long x = static_cast<long long>(tier) * m * (skill + 63) *
                            roll_80_100(rng);                       // rand 0x267
        int weeks =
            master.works_weeks + static_cast<int>(x / 102400) + 1;
        // (lane gaps1to1): the cap tests `v14 == 1` -> 5, `v14 > 3`
        // -> 10, else 8 (0x6EE290), so a size-0 record caps at 8 (its tier is 10).
        const int cap = r == 1 ? 5 : (r > 3 ? 10 : 8);
        if (weeks > cap) weeks = cap;
        master.works_weeks = static_cast<std::uint8_t>(weeks);
        master.works_state = static_cast<std::uint8_t>(state);
        master.works_marked = false;
        // Damage value V = quote * mm * k * roll / 63000.
        // the quote is 0x403A67 = 0x5271C0(2, +0x54 the illegal type) on the premises cell -
        // the type-2 order quote at its block's land value, floored by its vt+0xE0(15) =
        // 0x6ED570 (vtable 0x781600 / 0x781B58 slot +0xE0 = thunk 0x40663B), which is
        // 0x527530(15) on either arm of its vt+0xDC test: the block's empty-land quote. (Was:
        // the record's setup cost.) Without the economy (fixtures) the setup cost stays.
        const int quote =
            ctx.economy ? ctx.economy->quote_order_money(
                              2, master.premises->ill_type, master.land_value,
                              ctx.economy->quote_empty_land(master.land_value))
                        : rec.setup_cost;
        const int mm = m == 1 ? 3 : (m == 2 ? 6 : 10);
        const long long v = static_cast<long long>(quote) * mm *
                            skill * roll_80_100(rng) / 63000;       // rand 0x268
        if (v > 0 && static_cast<std::uint32_t>(v) > master.premises->pool)
            master.premises->pool = static_cast<std::uint32_t>(v);
        // The premises' works state IS its status (+0x38 & 7 — the
        // 0x5268B0 getter both paths read): 0x6EE290 stores the damage state
        // 1..3 (vt+0xCC) and the weeks, never the +0x34 timer — so the
        // premises earns nothing (being set up), drops IC, books its repair
        // installments to the protection lane (status 1..3, not the state-4
        // setup lane) and keeps paying RC. (Was: status 4 + a closed_weeks
        // stand-in that also suspended the bill.)
        master.premises->status = static_cast<std::uint8_t>(state);
        master.premises->count = static_cast<std::uint8_t>(weeks);
        master.order_flags = static_cast<std::uint16_t>((master.order_flags & ~0x100u) | 0x40u);   // (0x6EE290)
        return v > 0 ? v : 0;
    }

    // No test on the kind byte itself. 0x627F90 indexes the
    // record by +0x44 as it stands, and row 128 (0x80) is a real industrial
    // business ("Engineers": 16 masters in Scene1-10). Reading 0x80 as "no
    // kind" left a bombed kind-128 business with no works, no repair bill, no
    // fire and no ruins.
    if (master.is_business() && ctx.econ &&
        static_cast<std::size_t>(master.biz_kind) < ctx.econ->records.size()) {
        // Legal-business twin (0x627F90, byte-exact shape).
        const auto& rec =
            ctx.econ->records[static_cast<std::size_t>(master.biz_kind)];
        const int base = rec.size <= 1 ? 10 : (rec.size <= 3 ? 15 : 20);
        const long long x = static_cast<long long>(base) * m * (skill + 63) *
                            roll_80_100(rng);                       // rand 0x26E
        int weeks =
            master.works_weeks + static_cast<int>(x / 102400) + 1;
        const int cap = rec.size == 1 ? 5 : (rec.size <= 3 ? 8 : 10);
        if (weeks > cap) weeks = cap;
        master.works_weeks = static_cast<std::uint8_t>(weeks);
        master.works_state = static_cast<std::uint8_t>(state);
        master.works_marked = false;
        master.order_flags = static_cast<std::uint16_t>((master.order_flags & ~0x100u) | 0x40u);   // (0x627F90)
        // Repair bill: value 6/5 * mm * skill * roll / 63000, max-updated
        // into the works pool the weekly tick drains from the owner gang.
        long long bill = 0;
        if (ctx.economy) {
            BusinessContext vc;
            vc.kind = master.biz_kind;
            vc.land_value = master.land_value;
            vc.scale = master.biz_size;
            // The 0x627DE0 probe's 0x627C50 cost carries the host
            // gang's Market Share factor (the stationed runner's gang, else
            // the gang-run cell's).
            vc.owner_slot = master.runner_gang;
            if (master.runner_entity > 0 && ctx.entities &&
                master.runner_entity <= ctx.entities->size()) {
                const Entity& r = ctx.entities->all()[master.runner_entity - 1];
                if (r.alive && r.gang >= 0 && r.gang < 4) vc.owner_slot = r.gang;
            }
            const int value6_5 =
                6 * ctx.economy->value(vc, master.biz_profit) / 5;
            const int mm = m == 1 ? 3 : (m == 2 ? 6 : 10);
            bill = static_cast<long long>(value6_5) * mm *
                   skill * roll_80_100(rng) / 63000;               // 0x26F
            if (bill > 0 && static_cast<std::uint32_t>(bill) > master.works_pool)
                master.works_pool = static_cast<std::uint32_t>(bill);
        }
        // No closure timer. 0x627F90 writes the works state (vt+0xCC)
        // and weeks (vt+0xC4) and sets window bit 6 (`& 0xFEFF | 0x40`) — it
        // never touches +0x34, so the repairing business keeps its weekly
        // money tick: the works gate (0x627A20 vt+0xC8) earns it
        // nothing and 0x627C50 bills RC without IC until the works pass
        // clears the state. (The old `closed_weeks = weeks` stand-in shut it
        // outright — no bill, a ClosedShell buy target.)
        return bill > 0 ? bill : 0;
    }
    // The warehouse twin 0x52D0B0 (vt+0x84 of each type-6 cell) and the
    // soup kitchen's 0x55EFC0 (a charity whose +0x44 subkind is not 0 takes the base 0x525570
    // instead, below). r = the record's size byte (+64) of city[626] (grp4, the
    // warehouse row) / city[628] (grp5, the first charity row). State by kind (bomb 3,
    // molotov 2, else 1: here a bomb's m is 3, not the business twin's 4), flags
    // `& 0xFEFF | 0x40`; the weeks: a class-30 occupier (the gang hosts it, no manager) draws
    // rand(0x307) / rand(0x1E2) and adds r10 * m' * roll * (skill + 63) / 102400 (m' = 4 for a
    // bomb), any other occupier adds (63 * r10 * m + skill) / 630 with no draw; weeks = count
    // + add + 1, capped 5 / 8 / 10 by r. The repair pool (+0x6C / +0x4C) is max-updated with
    // quote * mm * skill * roll / 63000 (rand(0x308) / rand(0x1E3); mm 1 / 3 / 10), the quote
    // 0x5271C0(6, 0) for the warehouse and 0x5271C0(2, 0) (the illegal kind-0 quote, as the
    // code passes it) for the kitchen.
    if ((master.type == 6 || (master.type == 7 && ctx.grid &&
                              ctx.grid->charity_subkind(master.fine_col, master.fine_row) == 0)) &&
        ctx.econ && ctx.economy) {
        const bool wh = master.type == 6;
        const int row = static_cast<int>(wh ? ctx.econ->group_starts[4] : ctx.econ->group_starts[5]);
        if (row < 0 || static_cast<std::size_t>(row) >= ctx.econ->records.size()) return 0;
        const int r = ctx.econ->records[static_cast<std::size_t>(row)].size;
        const int r10 = r <= 1 ? 10 : (r <= 3 ? 15 : 20);
        const int mw = (fire_kind == 1) ? 3 : (fire_kind == 2 ? 2 : 1);
        master.works_state = static_cast<std::uint8_t>(mw);
        master.order_flags = static_cast<std::uint16_t>((master.order_flags & ~0x100u) | 0x40u);
        const bool command_hosted = master.runner_gang >= 0 && master.runner_entity == 0;
        long long add = 0;
        if (command_hosted) {
            const int m4 = mw == 3 ? 4 : mw;
            add = static_cast<long long>(r10) * m4 * roll_80_100(rng) * (skill + 63) /
                  102400;   // rand 0x307 / 0x1E2
        } else {
            add = (63LL * r10 * mw + skill) / 630;
        }
        int weeks = master.works_weeks + static_cast<int>(add) + 1;
        const int cap = r == 1 ? 5 : (r > 3 ? 10 : 8);
        if (weeks > cap) weeks = cap;
        master.works_weeks = static_cast<std::uint8_t>(weeks);
        master.works_marked = false;
        const int quote = wh ? ctx.economy->quote_order_money(6, 0, master.land_value)
                             : ctx.economy->quote_order_money(2, 0, master.land_value);
        const int mm = mw == 2 ? 3 : (mw >= 3 ? 10 : 1);
        const long long v = static_cast<long long>(quote) * mm * skill * roll_80_100(rng) /
                            63000;   // rand 0x308 / 0x1E3
        if (v > 0 && static_cast<std::uint32_t>(v) > master.works_pool)
            master.works_pool = static_cast<std::uint32_t>(v);
        return v > 0 ? v : 0;
    }
    // The base twin 0x525570 (vt+0x84 of the Lot 0x77F710 and the type-10 class
    // 0x7801B0), which 0x55EFC0 hands a charity whose +0x44 subkind is not 0 (the church /
    // orphanage). The state rises to the kind's (bomb 3, molotov 2, else 1: `< 3`,
    // `< 2`, `== 0` tests, never lowered), the raw +0x38 takes `| 0x200 & ~0x800` (the flag
    // word's `| 0x40 & ~0x100`); a class-30 occupier (the gang hosts it, no manager) draws
    // rand(0x1DA) and adds 10 * m' * roll * (skill + 63) / 102400 (m' = 4 for a bomb), any
    // other occupier adds (skill + 630 * m) / 630; weeks = count + add + 1, capped 5. No
    // pool. (3): the Lot (vtable 0x77F710) and the type-10 class (0x7801B0)
    // have 0x525570 as their own vt+0x84 (both vtables' slot +0x84 = thunk 0x402955), so the
    // twin runs on them too; their weekly vt+0x18 is the base 0x527640 for every occupier,
    // whose +0x35 stanza counts the weeks down (works_tick_cell).
    if (master.type == 1 || master.type == 10 ||
        (master.type == 7 && ctx.grid &&
         ctx.grid->charity_subkind(master.fine_col, master.fine_row) > 0)) {
        const int ks = (fire_kind == 1) ? 3 : (fire_kind == 2 ? 2 : 1);
        if (master.works_state < ks) master.works_state = static_cast<std::uint8_t>(ks);
        master.order_flags = static_cast<std::uint16_t>((master.order_flags & ~0x100u) | 0x40u);
        const bool command_hosted = master.runner_gang >= 0 && master.runner_entity == 0;
        long long add = 0;
        if (command_hosted) {
            const int m4 = ks == 3 ? 4 : ks;
            add = 10LL * m4 * roll_80_100(rng) * (skill + 63) / 102400;   // rand 0x1DA
        } else {
            add = (static_cast<long long>(skill) + 630LL * ks) / 630;
        }
        int weeks = master.works_weeks + static_cast<int>(add) + 1;
        if (weeks > 5) weeks = 5;
        master.works_weeks = static_cast<std::uint8_t>(weeks);
        return 0;
    }
    // Lots/roads/other: no works machine — street damage only.
    return 0;
}

// The blast's per-occupant defence byte (0x524820's
// switch @0x524C17, the same table on the struck cell and on every
// footprint part the master override 0x627700 forwards to): classes 17-20
// the police melee byte +0x70 (@0x524C2A / 0x524C34), the field ranks
// 28/29/31 Stealth +0xB0 (@0x524C3E), everyone else the flat 32
// (@0x524C1E). An occupant with defence >= skill + power survives.
// The table lists class 30 (the gang's command object, the
// recode's raw_tag-31 boss) under "default, cases 21-27,30": `cls` is the class
// byte person_class() reads, so the boss takes the flat 32.
// The blast's occupant reach (step 2): not the works mask but the class's vt+0xD0
// forwarding. A part answers through its master (0x6B7B50); the business / residential
// master (0x627700 / 0x58ED30) runs the base on itself and on every type-3 / type-9 cell of
// its block whose vt+0x11C is it (0x6B7B70 -> 0x524820 on each); the municipal 0x6FD910 on
// itself and every other type-8 cell of the block with the same +0x44; Lot, warehouse,
// charity, premises and type 10 (base 0x524820 alone) reach the struck cell only.
bool fire_blast_reach(const Cell& master, const Cell& c) {
    if (&master == &c) return true;
    switch (master.type) {
        case 3:
        case 9:
            return c.type == master.type && c.master_col == master.fine_col &&
                   c.master_row == master.fine_row;
        case 8:
            return c.type == 8 && c.civic_kind == master.civic_kind;
        default:
            return false;
    }
}

static int blast_defence(const Entity& p, int cls) {
    if (cls >= 17 && cls <= 20) return p.police_stats[0];
    if (field_class(cls)) return p.stealth;
    return 32;
}

// A survivor answers the instigator with the tag-26 KillPerson order only
// when the perp is a field rank 28/29/31 (@0x524C4D..): sergeants 18
// (@0x524CBC) and FBI seniors 20 (@0x524D17) always, field ranks 28/31 of
// ANOTHER gang (the gang-code compare @0x524D70); constables, FBI juniors,
// hoods and the rest simply survive (jump table @0x524CB5 default).
// `cls` / `perp_cls` are the class bytes. The perpetrator test
// compares 1Ch / 1Fh / 1Dh (@0x524C8B-@0x524C9B), never 1Eh, so a boss's blast
// draws no reaction; and the occupant table @0x524CB5 takes cases 28 / 31 to
// 0x524D70, class 30 surviving with none ("default, cases 19,21-27,29,30").
static bool tough_reacts(const Entity& p, int cls, const Entity* perp, int perp_cls) {
    if (!perp || !field_class(perp_cls)) return false;
    if (cls == 18 || cls == 20) return true;
    if (cls == 28 || cls == 31) return p.gang != perp->gang;
    return false;
}

void FireSystem::cell_violence_event(const FireContext& ctx, std::uint16_t col,
                                     std::uint16_t row, int fire_kind,
                                     std::uint32_t perp_index1, IRng& rng) {
    if (!ctx.grid) return;
    Cell* struck = ctx.grid->at_mutable(col, row);
    if (!struck) return;
    Cell* master = master_of(*ctx.grid, struck);
    ++stats_.events;
    // 0x524820 (@0x52489A-@0x5248A3) steps the OCCUPYING gang's +0x3C tier
    // (0x529000(this, vt+0x68() = 0x61FC30)) before the mode switch, for every mode. It runs
    // on every cell the base event reaches (a part forwards to its master, 0x6B7B50; a
    // business / residential master runs it on itself and each linked type-3 / type-9 cell,
    // 0x627700 / 0x58ED30; a type-8 cell on the block's type-8 cells of the same kind,
    // 0x6FD910); each cell answers with its master's occupier.
    if (const int og = cell_occupier_gang(*master); og <= 3) {
        step_gang_tier(*master, og);
        const std::size_t tblk = ctx.grid->cell_index_of(*master) / 25;
        for (int k = 0; k < 25; ++k) {   // column-major, as 0x627700 / 0x58ED30 / 0x6FD910
            Cell& part = ctx.grid->cell_at_slot(tblk, retail_walk_sub(k));
            if (&part == master) continue;
            const bool linked = part.master_col == master->fine_col &&
                                part.master_row == master->fine_row;
            if (((master->type == 3 || master->type == 9) && part.type == master->type &&
                 linked) ||
                (master->type == 8 && master->civic_kind != 0xFF && part.type == 8 &&
                 part.civic_kind == master->civic_kind))
                step_gang_tier(part, og);
        }
    }
    // 0x524820's cell event byte kind 1 (bomb)
    // vt+0x2C(vt+0x28() | 1) @0x524943, kind 2 (fire) | 4 @0x52497A; the
    // torch's -63 arm sets none. It runs on every cell the base event
    // reaches: the struck cell (a secondary part's own vt+0xD0 0x6B7B70 is
    // the base event on the part); a business / residential master forwards
    // it to each linked type-3 / type-9 part of its block (0x627700 /
    // 0x58ED30); a type-8 cell to the block's other type-8 cells of the
    // same +0x44 sub-kind (0x6FD910).
    // 0x524820's occupant sweep (flat defence 32 < skill + power,
    // kinds 1 and 2 only) reaches the chief standing in the cell: @0x524C86 vt+0x90.
    if ((fire_kind == 1 || fire_kind == 2) && ctx.justice && struck->type == 8) {
        for (int which = 0; which < 2; ++which) {
            const JusticeSystem::ChiefPost& post = ctx.justice->chief_post(which);
            if (post.col < 0) continue;
            const Cell* pc = ctx.grid->at(static_cast<std::uint32_t>(post.col),
                                          static_cast<std::uint32_t>(post.row));
            if (pc && pc->type == 8 && pc->fine_col / 5u == struck->fine_col / 5u &&
                pc->fine_row / 5u == struck->fine_row / 5u &&
                pc->civic_kind == struck->civic_kind)
                ctx.justice->chief_struck(which);
        }
    }
    if (fire_kind == 1 || fire_kind == 2) {
        const std::uint8_t ev = fire_kind == 1 ? 1 : 4;
        ctx.grid->or_event_flags(*struck, ev);
        const bool is_master =
            struck->master_col == 0xFFFF && struck->master_row == 0xFFFF;
        const std::size_t eblk = ctx.grid->cell_index_of(*struck) / 25;
        for (int sub = 0; sub < 25 && is_master; ++sub) {
            Cell& part = ctx.grid->cell_at_slot(eblk, sub);
            if (&part == struck) continue;
            const bool linked = part.master_col == struck->fine_col &&
                                part.master_row == struck->fine_row;
            if (((struck->type == 3 || struck->type == 9) &&
                 part.type == struck->type && linked) ||
                (struck->type == 8 && struck->civic_kind != 0xFF &&
                 part.type == 8 && part.civic_kind == struck->civic_kind))
                ctx.grid->or_event_flags(part, ev);
        }
    }
    // The blast one-shot rides the event itself (step 2): the
    // audio feed records the struck cell (bounded; see take_detonations).
    if (detonations_.size() < 256)
        detonations_.push_back(
            {static_cast<std::uint8_t>(fire_kind), struck->fine_col,
             struck->fine_row});
    // telemetry: every applied violence event is a "fire" (bomb blast /
    // molotov burn / torch); occupant kills below count into the kill row.
    if (ctx.telemetry) {
        ctx.telemetry->count_fire();
        sim_log("fire: kind %d at (%u,%u) perp#%u", fire_kind, col, row,
                perp_index1);
    }

    // Blast parameters (13 §2.2): power 40 bomb / 10 molotov / -63 torch.
    // S41 (main's ruling): the perp's skill byte, read only for a perp of class 28 / 31 /
    // 29 (the +0x0A tests @0x5248CB / @0x524921 / @0x524958), else the 32 default:
    // kind 1 +0xB1 Explosives (@0x524932), kind 2 +0xAC Arson (@0x524969), any other kind
    // +0xAD (@0x5248DC, the HOODREC Fists slot). Entity::skills_aux carries the three
    // ([3] +0xB1, [0] +0xAC, [1] +0xAD). The same byte feeds the damage hook.
    const int power = (fire_kind == 1) ? 40 : (fire_kind == 2 ? 10 : -63);
    int skill = 32;
    if (ctx.entities && perp_index1 > 0 && perp_index1 <= ctx.entities->size()) {
        const Entity& pe = ctx.entities->all()[perp_index1 - 1];
        // Merge 36: by person_class, so the class-30 boss takes the 32 default as
        // the 1Ch / 1Fh / 1Dh compares leave him out.
        const GangCommands* pcmd = ctx.justice ? ctx.justice->gang_commands() : nullptr;
        const int pcls = person_class(pe, perp_index1, pcmd);
        if (pe.kind == EntityKind::Person && (pcls == 28 || pcls == 31 || pcls == 29))
            skill = fire_kind == 1 ? pe.skills_aux[3]
                                   : (fire_kind == 2 ? pe.skills_aux[0] : pe.skills_aux[1]);
    }

    // Occupant sweep (power > 0 only), every person (class >= 0x10)
    // standing on the struck cell is tested against skill + power — the
    // tough (blast_defence >= skill + power @0x524C4D) survive and, when
    // eligible, answer the instigator with the tag-26 KillPerson reaction
    // (the dressing queue's ToughReaction); everyone else dies (the 0x43AB60
    // death record + vt+0x90), the perp too if he lingered inside the blast.
    // The old port killed every occupant with no defence test.
    if (power > 0 && ctx.entities) {
        auto& blast_all = ctx.entities->all_mutable();
        const Entity* perp_e =
            (perp_index1 > 0 && perp_index1 <= blast_all.size())
                ? &blast_all[perp_index1 - 1]
                : nullptr;
        const GangCommands* commands = ctx.justice ? ctx.justice->gang_commands() : nullptr;
        const int perp_cls = perp_e ? person_class(*perp_e, perp_index1, commands) : 0;
        for (std::size_t bi = 0; bi < blast_all.size(); ++bi) {
            Entity& e = blast_all[bi];
            if (e.kind != EntityKind::Person || !e.on_map()) continue;
            if (e.raw_tag < 16) continue;
            // The master override 0x627700 forwards the SAME base
            // event to every footprint part, so an occupant of any part of
            // the struck building faces this test (was: the struck cell
            // here + an evacuation sweep over the other parts).
            if (e.fine_col != struck->fine_col ||
                e.fine_row != struck->fine_row) {
                const Cell* pc = ctx.grid->at(e.fine_col, e.fine_row);
                if (!pc || !fire_blast_reach(*master, *pc)) continue;
            }
            if (!e.alive) continue;
            const int cls = person_class(e, static_cast<std::uint32_t>(bi) + 1, commands);
            if (blast_defence(e, cls) >= skill + power) {
                if (ctx.dressing && tough_reacts(e, cls, perp_e, perp_cls)) {
                    WorksDressingEvent ev;
                    ev.kind = WorksDressingEvent::Kind::ToughReaction;
                    ev.person_index1 = static_cast<std::uint32_t>(bi) + 1;
                    ev.perp_index1 = perp_index1;
                    ctx.dressing->push_back(ev);
                }
                continue;   // a tough occupant rides the blast out
            }
            // The 0x43AB60 death-book record,
            // then vt+0x90 = 0x5DC080 set-on-fire — the occupant leaves
            // the alive state now and runs burning out of the door until
            // the goal-9 timer or a wall drops him (choreo tick_burning);
            // no door = the body falls here. The recode keeps its kill
            // bookkeeping (stats) at this record.
            // Msg_Dead is not sent here - 0x524820 sends none; it is
            // the Die's (0x496FF0 L614) or the fall's end's (0x5D2740 L1713),
            // so OrderSystem::book_die sends it when the run ends (or at once,
            // no door: World's fallen drain) or kill_strike when he is struck.
            {
                BurnEnv be;
                be.grid = ctx.grid;
                be.movement = ctx.movement;
                be.civilians = ctx.civilians;
                be.die_at_once = host_german_ || cls == 30;   // (cls: person_class above)
                // 0x524820 files the record FIRST (0x43AB60(occ, kind != 1),
                // cause 0 explosion / 1 fire), then runs vt+0x90. The kill counter is the Die's
                // (OrderSystem::die); without ctx.die (unit tests) it is counted here as before.
                if (ctx.telemetry && ctx.die)
                    ctx.telemetry->file_death(static_cast<std::uint32_t>(bi) + 1,
                                              static_cast<std::uint8_t>(fire_kind != 1 ? 1 : 0),
                                              e.fine_col, e.fine_row);
                // No door is the vt+0x30 at once (0x5DC080 @0x5DC203).
                ignite(ctx, e, bi, be, rng);
            }
            ++stats_.deaths;
            if (ctx.telemetry) {
                // The type-6 death book's cause char - 0x524820
                // passes `kind != 1` (0 explosion for the bomb, 1 fire).
                if (!ctx.die)
                    ctx.telemetry->count_kill(
                        static_cast<std::uint32_t>(bi) + 1,
                        static_cast<std::uint8_t>(fire_kind != 1 ? 1 : 0), e.fine_col,
                        e.fine_row);
                sim_log("kill: blast at (%u,%u) took tag-%u of gang %d",
                        struck->fine_col, struck->fine_row, e.raw_tag, e.gang);
            }
            // (the user's ruling 2026-11-27): no kill
            // credit (retail's +0x4D0 has no in-play writer) and no +33 - 0x524820 makes no
            // 0x40524A / 0x6DF6E0 call (its one vt+0x68 call @0x52489C pushes nothing).
        }
    }

    // The detonation books no asset hostility — the retail DIRECT
    // book bumps (bomb +100 / torch +66 on a gang-held occupier) are posted
    // by the executors as the device leaves the hand (0x4D2950 /
    // 0x4D3AB0; order_system.cpp); the old +16 echo into the victim's
    // +0x52C window was invented (retail never writes it).

    // Undamaged cell: the rnd%3 spawn (RNG tag 0x1D9). Retail's
    // spawn is CORPSES (step 4 - a 0x5D1D20 walker marked dead
    // by the same 0x43AB60 record + vt+0x90: unseen victims of the blast),
    // queued for World's post-tick drain (store growth is a tick-boundary
    // operation); the counter keeps feeding the digests.
    // The gawker block sits inside 0x524820's `if (power > 0)` (L154, @0x524983 jle
    // 0x5253E1), so a kind-3 event (power -63) draws no 0x1D9 and spawns nobody.
    if (power > 0 && master->works_state == 0) {
        const int gawk = static_cast<int>(rng.next_u32() % 3u);
        stats_.corpses += gawk;
        if (ctx.dressing && gawk > 0) {
            WorksDressingEvent ev;
            ev.kind = WorksDressingEvent::Kind::Gawkers;
            ev.cell_c = master->fine_col;
            ev.cell_r = master->fine_row;
            ev.count = static_cast<std::uint8_t>(gawk);
            ev.cause = static_cast<std::uint8_t>(fire_kind != 1 ? 1 : 0);
            ctx.dressing->push_back(ev);
        }
    }

    // The evacuation sweep is retired - the occupant loop
    // above now resolves every footprint part the way 0x627700's forwarded
    // base event does (the tough survive / answer; the rest die, 0x43AB60 +
    // vt+0x90), so no survivor is sent away.

    // Registered occupier (cell+0x2C, 0x525700 = `return this[11]`), power > 0 only (L154).
    // The occupier read @0x5250F8-@0x52511B: a live class-15 keeper takes the keeper arm
    // (@0x525121-@0x52534E, skill + power > 32); any other occupier takes the person arm
    // (@0x525360-@0x5253DB). S41: the keeper is removed through his vt+8 =
    // 0x5A3830, which detaches him from the cell (vt+0xAC(0) -> 0x525710 with a null
    // occupier): the shop falls vacant, every gang's known bit clears and it is closed 4 weeks
    // (vacate_cell).
    // The person arm writes NOTHING to the cell, its racket or its claim: it kills a
    // person occupier (class >= 0x10, not the command 0x1E) whose defence (+0x70 police / +0xB0
    // Stealth of a 28 / 29 / 31 / else 32) is under skill + power, and runs his vt+0x90 always.
    // A class-30 gang host (a cell with a runner_gang and no runner entity, or a premises
    // owner) is skipped. The recode's older reduction (occupied := 0, the racket and claim torn
    // down for any gang-hosted cell) was invented and is gone.
    const bool keeper15 =
        master->runner_gang < 0 &&
        !(master->premises && master->premises->ill_type <= 14 &&
          master->premises->owner_gang >= 0);
    if (power > 0) {
        if (master->occupied && skill + power > 32 && keeper15) {
            vacate_cell(*ctx.grid, *master);
            ++stats_.deaths;
            ++stats_.markers_destroyed;
        } else if (master->runner_entity > 0 && ctx.entities &&
                   master->runner_entity <= ctx.entities->size()) {
            const std::uint32_t fi1 = master->runner_entity;
            auto& fall = ctx.entities->all_mutable();
            Entity& f = fall[fi1 - 1];
            const GangCommands* fcmd = ctx.justice ? ctx.justice->gang_commands() : nullptr;
            const int fcls = person_class(f, fi1, fcmd);
            if (f.kind == EntityKind::Person && skill + power > blast_defence(f, fcls) &&
                fcls >= 16 && fcls != 30) {
                if (f.alive && !f.burning && !f.custody) {   // +0x24 & 0x38000000 == 0
                    if (ctx.telemetry && ctx.die)
                        ctx.telemetry->file_death(fi1, static_cast<std::uint8_t>(fire_kind != 1 ? 1 : 0),
                                                  f.fine_col, f.fine_row);
                    ++stats_.deaths;
                    if (ctx.telemetry && !ctx.die)
                        ctx.telemetry->count_kill(fi1, static_cast<std::uint8_t>(fire_kind != 1 ? 1 : 0),
                                                   f.fine_col, f.fine_row);
                }
                BurnEnv fbe;
                fbe.grid = ctx.grid;
                fbe.movement = ctx.movement;
                fbe.civilians = ctx.civilians;
                fbe.die_at_once = host_german_;
                ignite(ctx, f, fi1 - 1, fbe, rng);   // vt+0x90 by class, even on a dead front
            }
        }
    }

    // Damage hook (vt+0x84 twins) on the footprint master.
    apply_damage(ctx, *master, fire_kind, skill, rng);

    // Kinds 1/2 create the FireVisual right after the damage hook
    // (0x524820 @0x525491 -> 0x51CC80, which reads the state just written).
    // Damage.dat section A: track 0 flags frame 1, track 1 flags frame 15; a
    // blaze holds track 1 twice, the second behind the x+1 cell, and the first
    // behind the x-1 cell (this[4] / this[6]).
    if (fire_kind == 1 || fire_kind == 2) {
        FireVisualTimer fv;
        fv.col = col;
        fv.row = row;
        if (master->works_state == 2) {
            fv.flag_frame = 1;
            fv.calls = 1;
            fv.track = 0;
            fv.blocks = 1;   // 0x51CC80: this[4] = the struck cell
        } else if (master->works_state == 3) {
            fv.flag_frame = 15;
            fv.track = 1;
            fv.blocks = static_cast<std::uint8_t>(
                ((col > 0 && ctx.grid->at(static_cast<std::uint16_t>(col - 1), row)) ? 1 : 0) |
                (ctx.grid->at(static_cast<std::uint16_t>(col + 1), row) ? 2 : 0));
            fv.calls = static_cast<std::uint8_t>((fv.blocks & 1) + ((fv.blocks >> 1) & 1));
        }
        if (fv.calls > 0) fire_visuals_.push_back(fv);
    }

    // The municipal SAME-SUBKIND works cascade (0x6FD910
    // Cell_StartWorksEvent_Municipal): a violence event on a
    // type-8 cell runs the base event on every OTHER type-8 cell in the
    // block with the SAME grp6 sub-kind (+0x44). The evacuation/gawker
    // dressing already sweeps the whole type-8 footprint (footprint_member
    // is type-only for 6/8 — the retail mask rule); the WORKS SETUP is the
    // per-cell half this cascade carries (each sibling is an independent
    // master with its own 1-week municipal works).
    if (master->type == 8 && master->civic_kind != 0xFF) {
        const std::size_t blk =
            ctx.grid->cell_index_of(*master) / 25;
        for (int k = 0; k < 25; ++k) {   // column-major, as 0x6FD910
            Cell& sib = ctx.grid->cells_mutable()[blk * 25 +
                                                  static_cast<std::size_t>(retail_walk_sub(k))];
            if (&sib == master) continue;
            if (sib.type != 8 || sib.civic_kind != master->civic_kind)
                continue;
            apply_damage(ctx, sib, fire_kind, skill, rng);
        }
    }

    // (the 0x4DE430 attitude cascade is NOT a detonation
    // effect — retail calls it only from the executors (bomb/torch/smash/
    // assault/kill and the debrief arms, thunk 0x407D6A), with fixed
    // per-order magnitudes; see violence_cascade. Its mayor/police writes
    // (chain 1) live there too — the old detonation writer here
    // scaled them by the repair bill toward the perp. The repair bill above
    // feeds the works pool alone.)

    // worksFunded gate (§4.7 step 7): non-bomb events on a gang-run cell fund
    // the repair (the weekly tick then drains pool/weeksLeft from the gang).
    // (0x524820, @0x5253E1-@0x52541B): read the occupier AFTER the arms;
    // `kind != 1 && class in {0x1C, 0x1E} && 0x407AF4(+0x84 & 0x1F)` (0x46C4B0 = the gang's AI
    // byte) sets +0x40 bit 1. A runner person stands for class 28 (a cell-named raw-29 is the
    // stand-in), a class-31 lieutenant never funds; a runner-less gang host / a premises
    // owner is the command (30). A HUMAN gang's cell is not funded by a rival's strike.
    if (fire_kind != 1) {
        int fund_gang = -1;
        if (master->runner_entity > 0 && ctx.entities &&
            master->runner_entity <= ctx.entities->size()) {
            const Entity& f = ctx.entities->all()[master->runner_entity - 1];
            const GangCommands* fc = ctx.justice ? ctx.justice->gang_commands() : nullptr;
            const int fcls = person_class(f, master->runner_entity, fc);
            if (f.kind == EntityKind::Person && (fcls == 28 || fcls == 29)) fund_gang = f.gang;
        } else if (master->runner_gang >= 0) {
            fund_gang = master->runner_gang;
        } else if (master->premises && master->premises->ill_type <= 14 &&
                   master->premises->owner_gang >= 0) {
            fund_gang = master->premises->owner_gang;
        }
        const bool human = ctx.gangs && fund_gang < static_cast<int>(ctx.gangs->size()) &&
                           fund_gang >= 0 && (*ctx.gangs)[static_cast<std::size_t>(fund_gang)].human;
        if (fund_gang >= 0 && !human) master->works_funded = true;
    }

    // Active-fire flags (cell+0x08): bit0 bombed / bit2 molotov; torch burns
    // delayed (the smoulder state carries it). Block counters derive from
    // these bytes (block_burning_cells).
    if (fire_kind == 1) struck->fire_flags |= 1;
    if (fire_kind == 2) struck->fire_flags |= 4;
    if (fire_kind != 3 && struck != master) master->fire_flags |= struck->fire_flags;

    // S22: no police alert. The recode queued one here for kinds 1 / 2,
    // citing the 0x40466F ping; that thunk is 0x6ABC40 Sound_PlaySample46At (the sample at the
    // cell), and no constable is sent.
}

// ---- the violence attitude cascade (0x4DE430) ------------------------
// See fire_system.h. Corrects the port (08), which booked
// HOSTILITY (the 0x5A2BB0 channel is +0x1C FEAR) scaled by the repair bill,
// keyed 48x on "the order's own target" (it keys on the walked cell's RACKET
// being the perp's gang), walked all 25 sub-cells and skipped the block-claim
// rider (block+0x6A..D ARE the recode's block_claims).
void FireSystem::violence_cascade(const FireContext& ctx, int perp_gang,
                                  int a2, const CascadeVictim& v,
                                  bool small_area) {
    // a3 == null: the case-15 arm tests `if (a3)` and so does the walk arm
    // (@0x4DE4AF / @0x4DE6EB) — nothing books.
    if (!ctx.grid || v.cls == 0) return;
    // The attitude setters guard `idx <= 3`: a gangless perp moves nothing
    // indexed by his gang; the block-claim rider does not depend on him.
    const bool pg_ok = perp_gang >= 0 && perp_gang <= 3;
    const auto pg = static_cast<std::size_t>(pg_ok ? perp_gang : 0);
    const auto add_clamped = [](std::uint8_t& b, int d) {   // 0x5A2B10/0x5A2BB0
        const int x = static_cast<int>(b) + d;
        b = static_cast<std::uint8_t>(x < 0 ? 0 : (x > 255 ? 255 : x));
    };

    // First switch on the victim's class (@0x4DE48D jump table).
    switch (v.cls) {
        case 15:   // civilian keeper: fear += 48*a2/100 (@0x4DE4B7..0x4DE4D7)
            if (v.keeper && pg_ok)
                add_clamped(v.keeper->occ_fear[pg], 48 * a2 / 100);
            break;
        case 30:   // the gang host (cases 28-31 @0x4DE68C): vt+0x68 =
                   // 0x6DF6C0 — the argument is read as a BYTE, then floored
            if (pg_ok && ctx.gangs && v.gang >= 0 && v.gang <= 3 &&
                static_cast<std::size_t>(v.gang) < ctx.gangs->size()) {
                GangDef& gd = (*ctx.gangs)[static_cast<std::size_t>(v.gang)];
                const int scaled = static_cast<int>(gd.hostility[pg]) *
                                   (10 * a2 / 100 + 100) / 100;
                std::uint8_t b = static_cast<std::uint8_t>(scaled & 0xFF);
                if (b < 106) b = 106;
                gd.hostility[pg] = b;
            }
            break;
        case 16: case 17: case 18: case 19: case 20: case 21: case 22:
        case 24: case 25: case 26: case 27: case 28: case 29: case 31:
        case 32: case 33: case 34: case 35: {
            // The person victim's own attitude pair (@0x4DE4DE..
            // 0x4DE68A). Every store is indexed by the perp's gang (the
            // setters guard idx <= 3).
            Entity* p = nullptr;
            if (ctx.entities && v.person_index1 != 0 &&
                v.person_index1 <= ctx.entities->all().size())
                p = &ctx.entities->all_mutable()[v.person_index1 - 1];
            const int v6 = 10 * a2 / 100 + 100;
            // An OFFICIAL victim (32 mayor / 33 chief / 34 F.B.I. head) is not an
            // entity: a3 is his own attitude object, scaled first (@0x4DE590-@0x4DE606).
            if (!p && pg_ok) {
                const auto fs = [&](std::uint8_t& f) {
                    const int x = v6 * static_cast<int>(f) / 100;
                    f = static_cast<std::uint8_t>(x < 0 ? 0 : (x > 255 ? 255 : x));
                };
                if (v.cls == 32 && ctx.mayor) fs(ctx.mayor->counter[pg]);
                if (v.cls == 33 && ctx.police_chief) fs(ctx.police_chief->b[pg]);
                if (v.cls == 34 && ctx.fbi_head)
                    ctx.fbi_head->a[pg] = static_cast<std::uint8_t>(
                        ((20 * a2 / 100 + 100) * static_cast<int>(ctx.fbi_head->a[pg]) / 100) & 0xFF);
            }
            if (!p || !pg_ok) break;
            const auto fear_scale = [&] {   // 0x5A42B0 get / 0x5A42E0 set
                const int f = v6 * static_cast<int>(p->attitude_fear[pg]) / 100;
                p->attitude_fear[pg] =
                    static_cast<std::uint8_t>(f < 0 ? 0 : (f > 255 ? 255 : f));
            };
            const auto host_set = [&](int mult) {   // vt+0x68 = 0x5A2C50
                p->attitude_hostility[pg] = static_cast<std::uint8_t>(
                    (mult * static_cast<int>(p->attitude_hostility[pg]) / 100) &
                    0xFF);
            };
            switch (v.cls) {
                case 16: {
                    // The +0x64 bit-0x10000 witness test reads as "listed
                    // in some crime's witnesses" (the precedent); the
                    // 0x402DAB witness-side call is unmodeled.
                    bool witness = false;
                    if (ctx.justice)
                        for (const CrimeEvent& c : ctx.justice->crimes())
                            if (std::find(c.witnesses.begin(), c.witnesses.end(),
                                          v.person_index1) != c.witnesses.end()) {
                                witness = true;
                                break;
                            }
                    if (witness)
                        add_clamped(p->attitude_fear[pg], 32 * a2 / 100);
                    else
                        fear_scale();
                    break;
                }
                case 19: case 20: case 34:
                    host_set(20 * a2 / 100 + 100);
                    break;
                case 26: case 27:   // (+0x84 & 0x1F) == 15: gangless
                    if (p->gang < 0 || p->gang > 3) fear_scale();
                    else host_set(v6);
                    break;
                case 28: case 29: case 31:
                    host_set(v6);
                    break;
                default:            // 17/18/21/22/24/25/32/33/35
                    fear_scale();
                    break;
            }
            break;
        }
        default:
            return;   // 23 / outside 15..35: the routine ends here
    }

    // Second switch (@0x4DE6CC jump table) - the officials' arms. Each
    // official's +0x48 attitude record takes vt+0x6C = 0x5A2B10, the saturating add (g above
    // 3 does nothing): the mayor org (game+0x2A4) on CivicSentiment, the police dept's chief
    // and the F.B.I. head (game+0x2A0 + 0x48) on their own hostility +0x18+g, and every
    // person on the walked lists: the police force (0x573BA0 walk: tags 17 / 18), the F.B.I.
    // walk (0x4F7A80: tags 19 / 20), the judges (city+0xE4: tag 21, the elected official
    // is off the list since 0x4BD310 @0x4BD4DA-@0x4BD4E6), the D.A.s (city+0x104: tag 22), the
    // priests (city+0x04, class 24) and the newspaper orgs (city+0x44) with their reporters
    // (each org's +0x7C list). The walks have no a3 test unless the arm says so below.
    // Every arm tests `if (city[169])` before the mayor's add (f.408-f.418).
    const bool mayor_present = !ctx.politics || ctx.politics->mayor_org;
    const auto mayor_add = [&](int gang, int d) {
        if (!ctx.mayor || !mayor_present || gang < 0 || gang > 3) return;
        add_clamped(ctx.mayor->hostility[static_cast<std::size_t>(gang)], d);
    };
    // 0x5A2B10: g (perp +0x84 & 0x1F) above 3 does nothing; the byte clamps 0..255.
    const auto police_add = [&](int gang, int d) {
        if (!ctx.police_chief || gang < 0 || gang > 3) return;
        add_clamped(ctx.police_chief->a[static_cast<std::size_t>(gang)], d);
    };
    const auto fbi_head_add = [&](int gang, int d) {
        if (!ctx.fbi_head || gang < 0 || gang > 3) return;
        add_clamped(ctx.fbi_head->a[static_cast<std::size_t>(gang)], d);
    };
    const auto person_add = [&](Entity& e, int d) {
        if (perp_gang < 0 || perp_gang > 3) return;
        const int x = static_cast<int>(e.attitude_hostility[pg]) +
                      static_cast<std::int16_t>(d);   // 0x5A2B10 takes the int16 low word
        e.attitude_hostility[pg] = static_cast<std::uint8_t>(x < 0 ? 0 : (x > 255 ? 255 : x));
    };
    // The list walks. `skip1` is a3 (entity index + 1) where the arm tests it.
    const auto walk_tags = [&](int tag, int d, std::uint32_t skip1, bool building,
                               bool skip_elected) {
        if (!ctx.entities || perp_gang < 0 || perp_gang > 3) return;
        auto& all = ctx.entities->all_mutable();
        for (std::size_t i = 0; i < all.size(); ++i) {
            Entity& e = all[i];
            if (!e.alive || e.raw_tag != tag) continue;
            if (building ? e.kind != EntityKind::Building : e.kind != EntityKind::Person) continue;
            const auto i1 = static_cast<std::uint32_t>(i + 1);
            if (skip1 != 0 && i1 == skip1) continue;
            if (skip_elected && e.retired_judge) continue;
            if (skip_elected && ctx.politics && ctx.politics->mayor_org &&
                i1 == ctx.politics->mayor_person_index1)
                continue;
            person_add(e, d);
        }
    };
    const auto force = [&](int d) { walk_tags(17, d, 0, false, false); walk_tags(18, d, 0, false, false); };
    const auto fbi_walk = [&](int d) { walk_tags(19, d, 0, false, false); walk_tags(20, d, 0, false, false); };
    const auto judges = [&](int d, std::uint32_t skip1) { walk_tags(21, d, skip1, false, true); };
    const auto das = [&](int d, std::uint32_t skip1) { walk_tags(22, d, skip1, false, false); };
    const auto priests = [&](int d, std::uint32_t skip1) { walk_tags(24, d, skip1, true, false); };
    // Every org on city+0x44 (not gone) and every member of its list.
    const auto press = [&](int d_org, int d_member, std::uint32_t skip_person1, int skip_org) {
        if (!ctx.reporters) return;
        const auto& orgs = ctx.reporters->orgs();
        if (perp_gang >= 0 && perp_gang <= 3 && ctx.newspaper_orgs)
            for (std::size_t oi = 0; oi < orgs.size() && oi < ctx.newspaper_orgs->size(); ++oi) {
                if (orgs[oi].gone || static_cast<int>(oi) == skip_org) continue;
                add_clamped((*ctx.newspaper_orgs)[oi].hostility[pg], d_org);
            }
        if (!ctx.entities) return;
        auto& all = ctx.entities->all_mutable();
        for (const auto& w : ctx.reporters->walkers()) {
            if (w.org >= orgs.size() || orgs[w.org].gone) continue;
            if (w.entity_index >= all.size()) continue;
            Entity& e = all[w.entity_index];
            if (!e.alive || (skip_person1 != 0 && w.entity_index + 1 == skip_person1)) continue;
            person_add(e, d_member);
        }
    };
    const std::uint32_t a3 = v.person_index1;
    switch (v.cls) {
        case 17: case 18:   // a police victim (@0x4DE952..0x4DEA12)
            mayor_add(perp_gang, 8 * a2 / 100);
            police_add(perp_gang, 16 * a2 / 100);
            force(8 * a2 / 100);
            return;
        case 19: case 20:   // an F.B.I. victim (@0x4DEA15..0x4DEACC)
            mayor_add(perp_gang, 8 * a2 / 100);
            fbi_head_add(perp_gang, 16 * a2 / 100);
            fbi_walk(8 * a2 / 100);
            return;
        case 21:            // a judge (@0x4DEAD8)
            mayor_add(perp_gang, 16 * a2 / 100);
            police_add(perp_gang, 16 * a2 / 100);
            fbi_head_add(perp_gang, 16 * a2 / 100);
            judges(32 * a2 / 100, a3);
            das(16 * a2 / 100, 0);
            return;
        case 22:            // a D.A. (@0x4DECDF)
            mayor_add(perp_gang, 16 * a2 / 100);
            police_add(perp_gang, 16 * a2 / 100);
            fbi_head_add(perp_gang, 16 * a2 / 100);
            judges(16 * a2 / 100, 0);
            das(32 * a2 / 100, a3);
            return;
        case 24:            // a priest (@0x4DEEE8)
            mayor_add(perp_gang, 64 * a2 / 100);
            police_add(perp_gang, 64 * a2 / 100);
            fbi_head_add(perp_gang, 32 * a2 / 100);
            judges(32 * a2 / 100, 0);
            das(32 * a2 / 100, 0);
            priests(64 * a2 / 100, a3);
            press(16 * a2 / 100, 16 * a2 / 100, 0, -1);
            return;
        case 25: case 35:   // a reporter / an org (@0x4DF2A7..0x4DF367): the press only
            press(64 * a2 / 100, 64 * a2 / 100, v.cls == 25 ? a3 : 0,
                  v.cls == 35 ? v.org_index : -1);
            return;
        case 32:            // the mayor (@0x4DF3EA)
            police_add(perp_gang, 64 * a2 / 100);
            force(8 * a2 / 100);
            fbi_head_add(perp_gang, 64 * a2 / 100);
            fbi_walk(8 * a2 / 100);
            judges(32 * a2 / 100, 0);
            das(32 * a2 / 100, 0);
            return;
        case 33:            // the chief (@0x4DF668)
            mayor_add(perp_gang, 64 * a2 / 100);
            fbi_head_add(perp_gang, 64 * a2 / 100);
            force(8 * a2 / 100);
            judges(16 * a2 / 100, 0);
            das(16 * a2 / 100, 0);
            return;
        case 34:            // the F.B.I. head (@0x4DF89C): city+0x2A0 + 0x48 is the victim himself
            mayor_add(perp_gang, 64 * a2 / 100);
            fbi_head_add(perp_gang, 64 * a2 / 100);
            fbi_walk(8 * a2 / 100);
            judges(16 * a2 / 100, 0);
            das(16 * a2 / 100, 0);
            return;
        case 15: case 16: case 26: case 27: case 28: case 29: case 30:
        case 31:
            break;          // the claims arm + the walk, below
        default:
            return;
    }
    // No unplaced-centre guard in 0x4DE430: a3+4 / a3+6 = -1 divides (cwd; idiv 5,
    // @0x4DE6FB-@0x4DE716) to block (0, 0), which C++ int division reproduces.
    // The claims arm (@0x4DE734..0x4DE790): every gang claiming a3's OWN
    // block angers the mayor and the police by 4*a2/100 — the perp only if
    // he is one of them.
    if (const auto* own = ctx.grid->block_claims(
            static_cast<std::uint32_t>(v.fine_col / 5),
            static_cast<std::uint32_t>(v.fine_row / 5)))
        for (int i = 0; i < 4; ++i)
            if ((*own)[static_cast<std::size_t>(i)] != 0) {
                mayor_add(i, 4 * a2 / 100);
                police_add(i, 4 * a2 / 100);
            }
    const int r = small_area ? 2 : 5;   // order flags bit2 (@0x4DE792..A3)
    const int bc = v.fine_col / 5;
    const int br = v.fine_row / 5;
    const int bw = static_cast<int>(ctx.grid->width());    // block columns
    const int bh = static_cast<int>(ctx.grid->height());
    const int d8 = 8 * a2 / 100;
    const int d48 = 48 * a2 / 100;
    for (int by = br - r; by <= br + r; ++by) {
        if (by < 0 || by >= bh) continue;
        for (int bx = bc - r; bx <= bc + r; ++bx) {
            if (bx < 0 || bx >= bw) continue;
            const auto* claims = ctx.grid->block_claims(
                static_cast<std::uint32_t>(bx), static_cast<std::uint32_t>(by));
            for (int sy = 1; sy <= 3; ++sy)        // the INNER 3x3 (block+24
                for (int sx = 1; sx <= 3; ++sx) {  // cell ptrs, stride 5)
                    Cell* c = ctx.grid->at_mutable(
                        static_cast<std::uint32_t>(bx * 5 + sx),
                        static_cast<std::uint32_t>(by * 5 + sy));
                    if (!c || c->type < 1 || c->type > 10) continue;
                    // S36 (C18b.1 writer 2): a type-3/9 PART cell answers for its
                    // master - the 0x781260 part's vt+0x20 / vt+0xA8 / vt+0xB0
                    // (0x6B79A0 / 0x6B7880 / 0x6B78B0) all forward to +0x6C, the
                    // master - so the master's keeper books once per walked cell of
                    // his shop (C18b keeper A: +16 twice in counters 10 and 12).
                    if ((c->type == 3 || c->type == 9) &&
                        (c->master_col != 0xFFFF || c->master_row != 0xFFFF)) {
                        c = ctx.grid->at_mutable(c->master_col, c->master_row);
                        if (!c || c->type < 1 || c->type > 10) continue;
                    }
                    // vt+0xA8 class 15: a civilian keeper (no gang host).
                    if (!c->occupied || c->runner_gang >= 0) continue;
                    if (c->premises && c->premises->ill_type <= 14 &&
                        c->premises->owner_gang >= 0)
                        continue;
                    if (pg_ok)
                        add_clamped(c->occ_fear[pg],
                                    c->racket_gang == perp_gang ? d48 : d8);
                    if (claims)
                        for (std::size_t i = 0; i < 4; ++i)
                            if ((*claims)[i] != 0)
                                add_clamped(c->occ_hostility[i], d8);
                }
        }
    }
}

// ---- weekly footprint spread / ruins / completion re-roll -------------------

bool FireSystem::footprint_member(const Cell& trigger, const Cell& c) {
    // 0x558D00/0x558EC0 mask rule (§4.11), trigger already the master. The
    // switch on the iterated cell's vt+0x20 is the whole rule - no "the trigger itself"
    // preamble: types 0 / 4 / 5 / 10+ are the default arm (`dec eax; cmp eax, 8; ja`
    // @0x558D30-@0x558D34, cases 4, 5 in the default list), never marked, the trigger
    // included.
    switch (c.type) {
        case 1:
        case 2:
            return &trigger == &c;
        case 3:
        case 9:
            if (&trigger == &c) return true;
            if (trigger.type != c.type) return false;
            // 0x558D00 compares the kinds as well (vt+0x12C), but
            // a part's getter 0x6B7600 returns its MASTER's kind, so for a
            // linked part that test is the link itself. The part's own kind
            // byte is 0x80 on every part of the stock scenes (29,869 of
            // 29,869 in Scene1-10), of city_gen's estates and of the large
            // churn builds; comparing it kept every part out of its master's
            // footprint (the blast's occupant test, the state-3 spread and
            // the completion re-roll reached the master cell alone).
            return c.master_col == trigger.fine_col &&
                   c.master_row == trigger.fine_row;
        case 6:
        case 8:
            return trigger.type == c.type;
        case 7: {
            // 0x558D00 (@0x558DF7-@0x558E17): the trigger must be type
            // 7 (vt+0x20 != 7 -> no); k = 0x404237 = 0x55EBD0 = the ITERATED cell's +0x44
            // (@0x558E02 `mov ecx, ebp`): 0 -> marked only when it is the trigger,
            // 1..2 -> marked (the Church / Orphanage tab), any other k -> not.
            if (trigger.type != 7) return false;
            const std::uint8_t k = c.civic_kind;            // 0xFF = none: any other k
            if (k == 0) return &trigger == &c;
            return k == 1 || k == 2;
        }
        default:
            return false;
    }
}

void FireSystem::convert_to_ruins(const FireContext& ctx, Cell& master) {
    CityGrid& grid = *ctx.grid;
    // NP bookkeeping (0x557AF0): premises -64 floor 32; legal -64 (type 9
    // keys the first grp7 record).
    if (master.premises && master.premises->ill_type <= 14 && ctx.econ &&
        static_cast<std::size_t>(master.premises->ill_type) <
            ctx.econ->illegal_records.size()) {
        auto& rec = ctx.econ->illegal_records[static_cast<std::size_t>(
            master.premises->ill_type)];
        rec.number_present =
            (rec.number_present < 96) ? 32 : rec.number_present - 64;
        const int g = master.premises->owner_gang;
        if (g >= 0 && g < 4 && rec.owned_per_gang[static_cast<std::size_t>(g)] > 0)
            --rec.owned_per_gang[static_cast<std::size_t>(g)];
    } else if (ctx.econ && master.is_business()) {
        const int kind = (master.type == 9)
                             ? static_cast<int>(ctx.econ->group_starts[7])
                             : master.biz_kind;
        if (kind >= 0 &&
            static_cast<std::size_t>(kind) < ctx.econ->records.size()) {
            auto& np =
                ctx.econ->records[static_cast<std::size_t>(kind)].number_present;
            if (np >= 64) np -= 64;
        }
    }

    const std::uint8_t burn_weeks = master.works_weeks;
    const std::int8_t land_owner = master.runner_gang;   // gang keeps the land

    const std::size_t blk =
        grid.cell_index_of(master) / 25;
    const auto ruin = [&](Cell& c) {
        // teardown: the burn removes the racket marker and any
        // premises occupier — their gangs' knownness bits drop. The land
        // owner keeps the binding (runner_gang survives), so his bit stays
        // — and everyone else's knowledge of the LOT survives the collapse
        // (the 0x527CE0 rebuild-copy semantics: known_mask is not reset).
        if (!grid.fix_original_bugs() && c.racket_gang >= 0)
            conceal_cell_from_gang(c, c.racket_gang);
        if (!grid.fix_original_bugs() && c.premises && c.premises->owner_gang >= 0 &&
            c.premises->owner_gang != land_owner)
            conceal_cell_from_gang(c, c.premises->owner_gang);
        c.type = 1;
        c.kind_code = 1;
        c.cls = CellClass::Lot;
        c.master_col = 0xFFFF;
        c.master_row = 0xFFFF;
        c.biz_kind = 0x80;
        c.biz_profit = 0;
        c.biz_till = 0;
        c.biz_trend = 8;
        c.biz_size = 100;
        c.biz_weeks_owned = 0;
        c.biz_stock_liquor = 0;
        c.biz_stock_stolen = 0;
        c.biz_stock_cfeit = 0;
        c.biz_prot_demand = 0;
        // (item 2): 0x527640's state-3 arm runs the master's vt+0xF0 first, whose tail
        // vt+0xAC(0) reaches 0x526570's teardown: the racket owner's claim -1 (@0x5265E4).
        // The ruins skipped it, so a burnt racketed shop leaked its claim.
        if (c.racket_gang >= 0)
            grid.step_block_claim(c.fine_col, c.fine_row, c.racket_gang, -1);
        c.racket_gang = -1;
        c.racket_level = 0;
        c.order_flags = 0x100;         // Each new Lot's vt+0x8C(256) (0x557AF0 L1061 / L1096)
        c.runner_gang = land_owner;    // 0x557AF0 SetOwner(gang)
        c.runner_entity = 0;
        c.occupied = 0;  c.occ_phase_set = 0;
        // Occupier-attitude channels die with the keeper: the
        // lot-conversion contract shared with lot_churn's to_lot + the
        // loader's churn replay — non-master residue is never serialized,
        // so it must be deterministically neutral on every path.
        for (int g = 0; g < 4; ++g) {
            c.occ_hostility[g] = 128;
            c.occ_fear[g] = 128;
            c.occ_crime[g] = 0;
        }
        c.biz_backlog = 0;
        c.premises.reset();
        c.closed_weeks = 4;            // rubble churn cooldown (vt+0xBC(4))
        // Each new Lot (0x523FD0) is a copy of the old cell at its slot (0x527A40:
        // the +0x08 byte, +0x34 / +0x35, +0x38 & 7, +0x40 bit 0), then vt+0x8C(256),
        // vt+0xD8(1), the owner's install and closure 4; a part's Lot also takes the master's
        // count (vt+0xC4(master vt+0xC0)), the master's keeps its own. So the
        // master's Lot keeps its burn state (after this week's decrement) and a part's keeps
        // its own (the parts forward the works slots to the master, so it holds none). Was:
        // every Lot took the master's state, flags and the marked bit.
        c.works_weeks = burn_weeks;
        c.works_funded = false;
        c.works_pool = 0;
        set_vacant(c, true);
        // Ruins look: the stack collapses to the ground stump (the original
        // deep-copies + masks to the slab; the recode renderer has no slab
        // grids, so the truncation IS the rubble silhouette).
        if (c.levels.size() > 1) {
            c.levels.resize(1);
            c.level_lifts.resize(1);
        }
        c.tile_skip_mask = 0;
        grid.log_churn(grid.cell_index_of(c));
        ++stats_.ruins;
    };
    for (int k = 0; k < 25; ++k) {   // column-major (the block's pointer array)
        Cell& c = grid.cell_at_slot(blk, retail_walk_sub(k));
        if (&c == &master) continue;
        if (c.master_col == master.fine_col && c.master_row == master.fine_row)
            ruin(c);
    }
    ruin(master);
}

void FireSystem::weekly_pre_works(const FireContext& ctx, IRng& rng) {
    if (!ctx.grid) return;
    CityGrid& grid = *ctx.grid;
    completing_.clear();
    revealed_.clear();
    ruining_.clear();
    tearing_.clear();
    stats_.spreads = 0;
    stats_.ruins = 0;
    stats_.rerolls = 0;

    // Collect masters first: the ruins conversion mutates cells in place.
    std::vector<std::uint32_t> masters;
    const auto& cells = grid.cells();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const Cell& c = cells[i];
        if (c.works_weeks == 0) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        masters.push_back(static_cast<std::uint32_t>(i));
    }

    for (std::uint32_t idx : masters) {
        Cell& master = grid.cells_mutable()[idx];
        if (master.works_weeks == 0) continue;   // consumed by a conversion

        // The FIRE DEPARTMENT never scaffolds (0x6FD880
        // Cell_WeeklyTick_Municipal): a type-8 cell with
        // grp6 sub-kind 4 and works pending completes AT the weekly tick
        // with a SINGLE-CELL re-roll (0x726670 on its OWN stack — no block
        // pass; the regen only re-rolls at state 3, exactly the callee's
        // gate) and the timer forced to 0.
        if (master.type == 8 && master.civic_kind == 4) {
            if (regen_level_stack(master, master.works_state, registry(grid),
                                  rng))
                ++stats_.rerolls;
            master.works_weeks = 0;
            master.works_state = 0;
            master.works_funded = false;
            master.works_marked = false;
            master.works_pool = 0;
            master.tile_skip_mask = 0;
            master.fire_flags = 0;
            grid.log_churn(idx);
            continue;
        }

        // First-week footprint spread (0x558D00): a state-3 blaze masks the
        // whole structure's stacks (the fire runs through the footprint).
        // Lighter states keep their look. The renderer draws masked
        // levels with the retail 537-539 back-fill caps
        // the old hide divergence retired.
        if (!master.works_marked && master.works_state == 3) {
            const std::size_t blk = idx / 25;
            for (int k = 0; k < 25; ++k) {   // column-major (the block's pointer array)
                Cell& c = grid.cell_at_slot(blk, retail_walk_sub(k));
                if (!footprint_member(master, c)) continue;
                set_under_works_mask(c, /*rebuild=*/true);
                c.fire_flags |= master.fire_flags;
                ++stats_.spreads;
            }
        }

        // Ruins: a blazing structure with NO gang running it collapses; gang-run
        // properties rebuild instead (the 0x6272B0 gang-run stanza has no destroy path).
        // Retail razes it in the same rollover's block pass: 0x527640's state-3 arm marks it
        // (weekly_ruins_mark, after the racket stanza) before its count decrement, and
        // 0x557A40 razes it after the weekly (weekly_ruins_raze). Recorded here, before the
        // works pass moves the state; it takes no completion re-roll.
        if (ruin_due(master)) {
            ruining_.push_back(idx);
            continue;
        }
        // (4): the same state-3 arm on a Lot or a type-10 cell, whose
        // weekly is 0x527640 whatever the occupier: the teardown and 0x80 (weekly_ruins_mark),
        // but no raze (0x557AF0 has no type-1 / type-10 arm), so the count runs on and the
        // completion re-roll follows as for any state-3 master.
        if (base_teardown_due(master)) tearing_.push_back(idx);

        // State-3 masters completing this week re-roll after the works pass.
        if (master.works_state == 3 && master.works_weeks == 1)
            completing_.push_back(idx);
        // Every countdown that steps 1 -> 0 is a reveal point (0x527640,
        // 0x6272B0, 0x52D330, 0x55F270, 0x6ED000).
        if (master.works_weeks == 1) revealed_.push_back(idx);
    }
}

void FireSystem::weekly_ruins_mark(const FireContext& ctx) {
    if (!ctx.grid) return;
    CityGrid& grid = *ctx.grid;
    for (const std::uint32_t idx : ruining_) {
        if (idx >= grid.cells().size()) continue;
        Cell& m = grid.cells_mutable()[idx];
        // vt+0xF0 (0x6277B0 / 0x52C960 / 0x55EDF0 / 0x6ED390: the gang list unlinks, then
        // 0x527900 = vt+0xAC(0)), then `vt+0x8C(vt+0x88 | 0x80)` (0x527640).
        // (main's ruling): 0x525710 returns at once on an unchanged
        // occupier (@0x525742), so with no occupier (no keeper, no runner) vt+0xAC(0) does
        // nothing and the known bits, the closure count and the vacant flag stay; 0x557A40's
        // raze copies them.
        if (m.runner_gang >= 0 || m.runner_entity != 0 || m.occupied != 0) vacate_cell(grid, m);
        m.order_flags = static_cast<std::uint16_t>(m.order_flags | 0x80u);
    }
    // (4): 0x527640 on a Lot / type-10 master: vt+0xF0 = 0x527900
    // (vt+0xAC(0) alone, no list unlink: 0x525710's null arm, so an owned Lot loses its
    // owner, its known bits and its racket and takes the closure 4) and `| 0x80`, which the
    // block pass's 0x557AF0 then leaves (no arm for the type): the Lot keeps 0x80.
    // 0x525710 returns at once when the new occupier is the one it holds (@0x525742 `cmp
    // eax, esi; jz` past every arm), so on a Lot with no occupier vt+0xAC(0) does nothing:
    // no closure re-arm, the known bits stay. Only the week that takes an occupier off runs
    // the null arm; 0x80 is 0x527640's own write, every week.
    for (const std::uint32_t idx : tearing_) {
        if (idx >= grid.cells().size()) continue;
        Cell& m = grid.cells_mutable()[idx];
        if (m.runner_gang >= 0 || m.runner_entity != 0 || m.occupied != 0) vacate_cell(grid, m);
        m.order_flags = static_cast<std::uint16_t>(m.order_flags | 0x80u);
    }
    tearing_.clear();
}

void FireSystem::weekly_ruins_raze(const FireContext& ctx) {
    if (!ctx.grid) return;
    CityGrid& grid = *ctx.grid;
    for (const std::uint32_t idx : ruining_) {
        if (idx >= grid.cells().size()) continue;
        Cell& m = grid.cells_mutable()[idx];
        if ((m.order_flags & 0x80u) == 0) continue;
        if (m.master_col != 0xFFFF || m.master_row != 0xFFFF) continue;
        convert_to_ruins(ctx, m);
    }
    ruining_.clear();
}

void FireSystem::weekly_post_works(const FireContext& ctx, IRng& rng) {
    if (!ctx.grid) return;
    CityGrid& grid = *ctx.grid;
    const AppearanceRegistry& reg = registry(grid);

    // 0x558EC0 reveal + 0x726670 re-roll over the recorded footprints. The
    // works pass has already cleared the master's state to 0 at completion,
    // so the recorded set carries the "was state 3" fact.
    for (std::uint32_t idx : completing_) {
        if (idx >= grid.cells().size()) continue;
        Cell& master = grid.cells_mutable()[idx];
        if (master.works_weeks != 0) continue;   // did not complete after all
        const std::size_t blk = idx / 25;
        for (int sub = 0; sub < 25; ++sub) {
            Cell& c = grid.cell_at_slot(blk, sub);
            if (!footprint_member(master, c)) continue;
            if (regen_level_stack(c, /*works_state=*/3, reg, rng))
                ++stats_.rerolls;
            c.tile_skip_mask = 0;
            c.fire_flags = 0;
            grid.log_churn(grid.cell_index_of(c));
        }
        // The rebuilt shell reopens staffed (ensure-occupier at works end).
        if (master.is_business() && !master.occupied && master.runner_gang < 0) {
            master.occupied = 1;
            // 0x5A2CD0 seeds the reopened keeper's +0x20 with his baseline at
            // block (0, 0), off the h / f vacate_cell left (stale rolls them).
            for (int g = 0; g < 4; ++g)
                master.occ_crime[g] = keeper_crime_baseline(grid, master, g, 0, 0);
        }
    }
    completing_.clear();

    // Burn-end sweep: countdowns that ran out this week (any state) douse
    // their fire flags (the recode's decal model, the).
    for (Cell& c : grid.cells_mutable()) {
        if (c.fire_flags == 0) continue;
        const Cell* m = c.master_col != 0xFFFF
                            ? grid.at(c.master_col, c.master_row)
                            : &c;
        if (!m) m = &c;
        if (m->works_weeks == 0) c.fire_flags = 0;
    }
    // The 537 slab mask (appearance +0x12) clears ONLY at retail's reveal points,
    // 0x726670 L39 via 0x558EC0 on the footprint of a master whose count stepped
    // 1 -> 0 this rollover. A churned Lot (fresh +0x35 == 0, 0x523FD0 L30) never reaches one,
    // so its slab stays until the Lot is replaced by a develop (0x726340 L18 starts at 0).
    for (const std::uint32_t idx : revealed_) {
        if (idx >= grid.cells().size()) continue;
        Cell& master = grid.cells_mutable()[idx];
        if (master.works_weeks != 0) continue;
        const std::size_t blk = idx / 25;
        for (int sub = 0; sub < 25; ++sub) {
            Cell& c = grid.cell_at_slot(blk, sub);
            if (footprint_member(master, c)) c.tile_skip_mask = 0;
        }
    }
    revealed_.clear();
}

int FireSystem::block_burning_cells(const CityGrid& grid, std::uint32_t bcol,
                                    std::uint32_t brow) {
    if (bcol >= grid.width() || brow >= grid.height()) return 0;
    const std::size_t blk = static_cast<std::size_t>(brow) * grid.width() + bcol;
    int n = 0;
    for (int sub = 0; sub < 25; ++sub) {
        const Cell& c = grid.cells()[blk * 25 + static_cast<std::size_t>(sub)];
        if (c.fire_flags != 0) ++n;
    }
    return n;
}

bool FireSystem::any_burning_block_near(const CityGrid& grid, int fine_col,
                                        int fine_row) {
    const int bc = fine_col / 5, br = fine_row / 5;
    for (int dy = -4; dy <= 4; ++dy)
        for (int dx = -4; dx <= 4; ++dx) {
            const int x = bc + dx, y = br + dy;
            if (x < 0 || y < 0 || x >= static_cast<int>(grid.width()) ||
                y >= static_cast<int>(grid.height()))
                continue;
            if (block_burning_cells(grid, static_cast<std::uint32_t>(x),
                                    static_cast<std::uint32_t>(y)) > 0)
                return true;
        }
    return false;
}

}  // namespace goc::core
