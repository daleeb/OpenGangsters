// The combat goal choreography (see choreo.h).
#include "core/combat/choreo.h"

#include <algorithm>
#include <cstdlib>

#include "core/move/civilian_director.h"
#include "core/move/movement.h"

namespace goc::core {

namespace {

int sign(int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }

bool in_building(const CityGrid* grid, const Entity& e) {   // 0x6064C0
    if (!grid) return false;
    const Cell* c = grid->at(e.fine_col, e.fine_row);
    return c && c->type >= 1 && c->type <= 11;
}

}  // namespace

bool set_on_fire(Entity& e, const BurnEnv& env, IRng& rng, bool* no_door) {
    if (e.kind != EntityKind::Person || !e.alive) return false;
    if (env.die_at_once) {   // 0x5DC080 @0x5DC0AF / 0x6E1140 -> vt+0x30, no draw
        e.alive = false;
        // (merge 52): the vt+0x30 is the caller's Die, as for the no-door arm below. With
        // no caller slot (a direct call) the body is written at once, the legacy fold.
        if (no_door) {
            *no_door = true;
        } else {
            e.burning = false;
            e.action = 13;
        }
        return true;
    }
    e.alive = false;   // life state 4 (| 0x20000000): no longer alive
    e.burning = true;
    int dx = 0, dy = 0;
    if (in_building(env.grid, e)) {
        CivilianDirector::DoorPoint door;
        if (!env.civilians || !env.movement ||
            !env.civilians->door_exit(e.fine_col, e.fine_row, *env.movement, rng, door)) {
            // 0x5DC080: no escape = vt+0x30 at once (state already 0x20000000); the caller
            // runs the Die (OrderSystem::die: the fall).
            if (no_door) *no_door = true;
            return true;
        }
        dx = sign(door.col - static_cast<int>(e.fine_col));
        dy = sign(door.row - static_cast<int>(e.fine_row));
        e.sub_x = static_cast<std::int8_t>(rng.next_u32() % 96);   // rng(0x2A4)
        e.sub_y = static_cast<std::int8_t>(rng.next_u32() % 96);   // rng(0x2A5)
    } else {
        dx = static_cast<int>(rng.next_u32() % 3) - 1;   // rng(0x1D7)
        dy = static_cast<int>(rng.next_u32() % 3) - 1;   // rng(0x1D8)
    }
    if (dx == 0) dx = dy == 0 ? 1 : 0;
    e.burn_dx = static_cast<std::int8_t>(dx);
    e.burn_dy = static_cast<std::int8_t>(dy);
    e.burn_timer = static_cast<std::uint8_t>(rng.next_u32() % 100);   // rng(0x2A6)
    // The goal push is followed by vt+0x80 (0x5DC080 L72): 0x5D7110 draws rand(0x296)
    // (its `& 7 == 0` flag bit is not kept), then case 9 writes animSet 12
    // (on fire), action 1 (run), anim := Actions(12, 1) (= 14), faces the run direction (0x5D7A50
    // case 9: facing := t8[3*dx+dy]) and wraps the frame into the new row (frame % nFrames, not
    // reset). The gang classes' 0x6F65C0 put-back of the gun set is overwritten by the 12.
    (void)rng.next_u32();   // rng(0x296)
    e.anim_set = 12;
    e.action = 1;
    e.anim_id = env.movement && env.movement->actions()
                    ? env.movement->actions()->anim_for(12, 1)
                    : static_cast<std::uint8_t>(14);
    e.facing = MovementSystem::facing_from_delta(dx, dy);
    const AnimFacingShape* sh = env.movement ? env.movement->anim_shape(e) : nullptr;
    const int n = sh && sh->n_frames > 0 ? sh->n_frames : kBurnFramesStock;
    e.frame = static_cast<std::uint8_t>(e.frame % n);
    return true;
}

bool person_die_drift(Entity& e, const CityGrid* grid, int walk_dx, int walk_dy,
                      IRng& rng, bool has_walk, const data::ActionsTable* actions) {
    if (e.kind != EntityKind::Person) return false;
    if (!e.alive && !e.burning) return false;   // state bits neither 0 nor 4
    int dx = walk_dx, dy = walk_dy;
    // 0x5DB940: a Walk goal's +8 / +9 are taken as is (no draw, even for (0, 0)).
    if (!has_walk && dx == 0 && dy == 0) {
        dx = static_cast<int>(rng.next_u32() % 3) - 1;
        dy = static_cast<int>(rng.next_u32() % 3) - 1;
    }
    // city+0x94C -> an octant, rotated by -1..+1 (0x5DBBC6..).
    const int oct = (static_cast<int>(rng.next_u32() % 3) +   // rng(0x1CE)
                     MovementSystem::facing_from_delta(dx, dy) - 1 + 8) & 7;
    static constexpr int kOx[8] = {-1, -1, -1, 0, 1, 1, 1, 0};
    static constexpr int kOy[8] = {1, 0, -1, -1, -1, 0, 1, 1};
    dx = kOx[oct];
    dy = kOy[oct];
    // On a road cell the shape keeps him off the kerb side.
    const Cell* c = grid ? grid->at(e.fine_col, e.fine_row) : nullptr;
    if (c && c->type == 0) {
        const auto coin = [&]() { return static_cast<int>(rng.next_u32() % 2); };
        const auto bit = [&]() { return (rng.next_u32() & 1u) != 0; };
        switch (c->shape) {
            case 0: if (dx == -1) dx = coin(); break;       // rng(0x1CF)
            case 1: if (dx == 1) dx = coin() - 1; break;    // rng(0x1D0)
            case 2: if (dy == -1) dy = coin(); break;       // rng(0x1D1)
            case 3: if (dy == 1) dy = coin() - 1; break;    // rng(0x1D2)
            case 4:
                if (dx == -1 && dy == -1) {                 // rng(0x1D3)
                    if (bit()) dy = 0; else dx = 0;
                }
                break;
            case 5:
                if (dx == 1 && dy == -1) {                  // rng(0x1D4)
                    if (bit()) dy = 0; else dx = 0;
                }
                break;
            case 6:
                if (dx == 1 && dy == 1) {                   // rng(0x1D5)
                    if (bit()) dy = 0; else dx = 0;
                }
                break;
            case 7:
                if (dx == -1 && dy == 1) {                  // rng(0x1D6)
                    if (bit()) dy = 0; else dx = 0;
                }
                break;
            default: break;
        }
    }
    e.alive = false;
    e.burning = false;
    e.flee_from1 = 0;
    e.flee_walk = false;
    (void)rng.next_u32();   // vt+0x80 head: rng(0x296) & 7, a flag bit the recode does not keep
    if (e.anim_set == 12) {
        e.action = 23;
    } else {
        static constexpr std::uint8_t kRow[8] = {23, 24, 25, 26, 28, 29, 30, 31};
        e.action = kRow[rng.next_u32() % 8];                // rng(0x1C9)
    }
    e.frame = 0;
    e.falling = true;
    e.fall_dx = static_cast<std::int8_t>(dx);   // goal 4 +8 / +9
    e.fall_dy = static_cast<std::int8_t>(dy);
    // 0x5D7110: the anim row follows the action (the slide's rate row).
    if (actions) e.anim_id = actions->anim_for(e.anim_set, e.action);
    // 0x5D7A50 case 4: a (0, 0) fall keeps the facing (shifted right by 2 when above 7), else
    // t8 / t8f (0x401938).
    if (dx != 0 || dy != 0)
        e.facing = MovementSystem::facing_from_delta(dx, dy);
    else if (e.facing > 7)
        e.facing = static_cast<std::uint8_t>(e.facing >> 2);
    return true;
}

// The slide: 0x5D2740 case 4 (@0x5D3267-@0x5D334B). v = tickSpeed x (signed
// char) rate[row][facing][frame]; sub += v x (dx, dy); 0x609A00 carries a sub outside 0..95 into
// the cell (a floor carry both ways). The same cell stores; another cell stores (and the body
// changes cell) only if that cell exists, else nothing is stored.
static void fall_slide(Entity& e, int ts, const AnimFacingShape* sh, int frame, const CityGrid* grid) {
    if (e.fall_dx == 0 && e.fall_dy == 0) return;
    int rate = 0;   // R1: a frame past the rate block (0x58D150 L30 new(nFrames)) reads 0
    if (sh && frame >= 0 && frame < static_cast<int>(sh->strides.size()))
        rate = sh->strides[static_cast<std::size_t>(frame)];
    const int v = ts * rate;
    if (v == 0) return;
    int sx = e.sub_x + v * e.fall_dx;
    int sy = e.sub_y + v * e.fall_dy;
    int col = e.fine_col, row = e.fine_row;
    while (sx < 0) { sx += 96; --col; }
    while (sx >= 96) { sx -= 96; ++col; }
    while (sy < 0) { sy += 96; --row; }
    while (sy >= 96) { sy -= 96; ++row; }
    if (col != e.fine_col || row != e.fine_row) {
        const bool exists = grid && col >= 0 && row >= 0 &&
                            grid->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
        if (!exists) return;
        e.fine_col = static_cast<std::uint16_t>(col);
        e.fine_row = static_cast<std::uint16_t>(row);
    }
    e.sub_x = static_cast<std::int8_t>(sx);
    e.sub_y = static_cast<std::int8_t>(sy);
}

int tick_falling(std::vector<Entity>& all, int tick_scale, std::vector<FallEnd>* ended_at,
                 const MovementSystem* movement, const CityGrid* grid) {
    const int ts = tick_scale > 0 ? tick_scale : 1;
    int ended = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (!e.falling) continue;
        // 0x5D2740 case 4 (the hood's 0x6F22D0
        // case 4 is the same two passes). Each update frame += tickSpeed; while frame < nFrames - 1
        // the fall plays on. At nFrames - 1 the FIRST pass (goal +10 == 0) either ends a burnt man
        // (animSet 12: no death row, no record) or turns the fall into the death row (action 13,
        // anim := Actions(set, 13), frame 0); the SECOND pass, at the death row's last frame, is
        // the fall's end proper.
        const bool phase1 = e.action != 13;
        if (movement && movement->actions())
            e.anim_id = movement->actions()->anim_for(e.anim_set, e.action);
        const AnimFacingShape* sh = movement ? movement->anim_shape(e) : nullptr;
        const int n = sh && sh->n_frames > 0 ? sh->n_frames : (phase1 ? kFallFrames : kDeathRowFrames);
        const int f = static_cast<std::uint8_t>(e.frame + ts);   // the frame byte, then the rate read
        fall_slide(e, ts, sh, f, grid);   // Before the end test
        if (f < n - 1) {
            e.frame = static_cast<std::uint8_t>(f);
            continue;
        }
        e.frame = static_cast<std::uint8_t>(n - 1);
        if (phase1 && e.anim_set != 12) {
            // facing := (f >> 1) * 2 for actions 23..26, else (f >> 1) * 2 + 1.
            const int half = (e.facing >> 1) * 2;
            e.facing = static_cast<std::uint8_t>((e.action >= 23 && e.action <= 26 ? half : half + 1) & 7);
            e.action = 13;
            e.anim_id = movement && movement->actions()
                            ? movement->actions()->anim_for(e.anim_set, 13)
                            : static_cast<std::uint8_t>(55);
            e.frame = 0;
            continue;
        }
        const bool arm12 = phase1;   // animSet 12 ends at the first pass
        if (arm12) e.action = 13;    // recode readers key a body on the death column (see header)
        e.falling = false;
        ++ended;
        if (ended_at) ended_at->push_back({i, arm12});
    }
    return ended;
}

int tick_burning(std::vector<Entity>& all, const CityGrid* grid, int tick_scale,
                 std::vector<std::size_t>* died, const MovementSystem* movement) {
    const int ts = tick_scale > 0 ? tick_scale : 1;
    int deaths = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (!e.burning) continue;
        if (e.burn_timer >= 100) {   // 0x5D2740: vt+0x30, the caller runs the Die
            ++deaths;
            if (died) died->push_back(i);
            continue;
        }
        e.burn_timer = static_cast<std::uint8_t>(
            std::min(255, static_cast<int>(e.burn_timer) + ts));
        // Step = tickSpeed x the signed rate byte of the anim bank at (anim row, facing,
        // frame), the frame read BEFORE it advances; then frame += tickSpeed and
        // frame %= nFrames when it passes the row.
        const AnimFacingShape* sh = movement ? movement->anim_shape(e) : nullptr;
        int rate = kBurnStrideStock;
        int nframes = kBurnFramesStock;
        if (sh && sh->n_frames > 0) {
            nframes = sh->n_frames;
            if (e.frame < sh->strides.size()) rate = sh->strides[e.frame];
        }
        int sx = static_cast<int>(e.sub_x) + ts * rate * e.burn_dx;
        int sy = static_cast<int>(e.sub_y) + ts * rate * e.burn_dy;
        int nf = e.frame + ts;
        if (nframes <= nf) nf %= nframes;
        e.frame = static_cast<std::uint8_t>(nf);
        int col = e.fine_col, row = e.fine_row;
        while (sx < 0) { sx += 96; --col; }
        while (sx > 95) { sx -= 96; ++col; }
        while (sy < 0) { sy += 96; --row; }
        while (sy > 95) { sy -= 96; ++row; }
        if (col != e.fine_col || row != e.fine_row) {
            const Cell* next = (grid && col >= 0 && row >= 0)
                                   ? grid->at(static_cast<std::uint32_t>(col),
                                              static_cast<std::uint32_t>(row))
                                   : nullptr;
            // Die when the target cell is missing, built (vt+0x20 != 0) or its
            // +0x29 shape byte is above 0x36 (0xFF = not a type-0 cell in the recode's grid).
            if (!next || next->type != 0 || (next->shape > 0x36 && next->shape != 0xFF)) {
                ++deaths;
                if (died) died->push_back(i);
                continue;
            }
            e.fine_col = static_cast<std::uint16_t>(col);
            e.fine_row = static_cast<std::uint16_t>(row);
        }
        e.sub_x = static_cast<std::int8_t>(sx);
        e.sub_y = static_cast<std::int8_t>(sy);
    }
    return deaths;
}
ImpactPuff spawn_impact_puff(const Entity& target, IRng& rng) {
    ImpactPuff p;
    p.col = target.fine_col;
    p.row = target.fine_row;
    p.variant = static_cast<std::uint8_t>(rng.next_u32() % 3);   // ctor rng(0x2E6)
    int x = static_cast<int>(rng.next_u32() % 48) + target.sub_x - 24;   // rng(0x273)
    int y = static_cast<int>(rng.next_u32() % 48) + target.sub_y - 24;   // rng(0x274)
    p.sub_x = static_cast<std::int8_t>(x < 0 ? 0 : (x > 95 ? 95 : x));
    p.sub_y = static_cast<std::int8_t>(y < 0 ? 0 : (y > 95 ? 95 : y));
    p.life = 32;
    return p;
}

bool flee_far_enough(const Entity& e, const Entity& threat) {
    const int dx = (static_cast<int>(e.fine_col) - threat.fine_col) * 96 + e.sub_x - threat.sub_x;
    const int dy = (static_cast<int>(e.fine_row) - threat.fine_row) * 96 + e.sub_y - threat.sub_y;
    return std::abs(dx) > 960 || std::abs(dy) > 960;
}

}  // namespace goc::core
