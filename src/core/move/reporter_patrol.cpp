// The tag-25 press walkers - see reporter_patrol.h.
#include "core/move/reporter_patrol.h"
#include "core/rng/draw_trace.h"

#include <algorithm>
#include <cstdlib>
#include <limits>

#include "core/sim/keeper_attitudes.h"
#include "data/xtx/actions_table.h"

namespace goc::core {

namespace {
constexpr std::uint8_t kActStand = 2, kActRaise = 5, kActShoot = 7;

void set_action(Entity& e, MovementSystem& movement, std::uint8_t action) {
    e.action = action;
    if (const data::ActionsTable* t = movement.actions())
        e.anim_id = t->anim_for(e.anim_set, action);
    e.frame = 0;
}
}  // namespace

bool ReporterPatrol::Org::covers(int block_col, int block_row) const {
    if (w == 0 || h == 0 || block_col < 0 || block_row < 0 ||
        static_cast<std::uint32_t>(block_col) >= w || static_cast<std::uint32_t>(block_row) >= h)
        return false;
    const std::size_t i = static_cast<std::size_t>(block_row) * w + static_cast<std::size_t>(block_col);
    return (i >> 3) < area.size() && (area[i >> 3] & (0x80u >> (i & 7))) != 0;
}

void ReporterPatrol::reindex(const EntityStore& entities) {
    const auto& all = entities.all();
    bool stale = false;
    for (const Walker& w : walkers_)
        if (w.entity_index >= all.size() || all[w.entity_index].source_section != kReporterSource) {
            stale = true;
            break;
        }
    if (!stale) return;
    std::size_t k = 0;
    for (std::size_t i = 0; i < all.size() && k < walkers_.size(); ++i)
        if (all[i].source_section == kReporterSource)
            walkers_[k++].entity_index = static_cast<std::uint32_t>(i);
}

void ReporterPatrol::clear() {
    orgs_.clear();
    walkers_.clear();
    next_serial = 0;
}

bool ReporterPatrol::report_crime(int order_type, std::uint16_t col, std::uint16_t row) {
    // 0x6EFB60 at the crime's birth: its state is 1 (ctor 0x722DF0), so of the switch only
    // the arm that takes any state can fire, 0x17..0x1C.
    if (order_type < 0x17 || order_type > 0x1C) return false;
    // (lane gapmisc r3): 0x6EFB60 asks only 0x401CC1 on each org's +0xBC and
    // has no nearest-office fallback; a generated city's orgs hold a quadrant each (World, step 18).
    Org* best = nullptr;
    for (Org& o : orgs_)
        if (!o.gone && o.covers(col / 5, row / 5)) {
            best = &o;   // the crime's +0x80 bit stops the next org
            break;
        }
    if (!best || best->queue.size() >= 64) return false;
    best->queue.emplace_back(col, row);
    return true;
}

void ReporterPatrol::hand_out(std::size_t oi, EntityStore& entities, MovementSystem& movement,
                              const CivilianDirector& civ) {
    // 0x6EFCE0 f.39-f.135 for one org; the window gate (f.36) is the caller's.
    auto& all = entities.all_mutable();
    {
        Org& o = orgs_[oi];
        while (!o.queue.empty()) {
            // Free: alive, and no order, or the way back, or still at the office.
            Walker* free = nullptr;
            for (Walker& w : walkers_) {
                if (w.org != oi || w.entity_index >= all.size()) continue;
                const Entity& e = all[w.entity_index];
                if (!e.alive || e.custody) continue;
                if (w.mode == 0 || w.mode == 3) {
                    free = &w;
                    break;
                }
            }
            if (!free) break;
            const auto [col, row] = o.queue.front();
            Entity& e = all[free->entity_index];
            // 0x702A30, with the door rule of 0x4080C6 / 0x40681B: a crime inside a building
            // is worked from its door; he comes out through his own first.
            CivilianDirector::DoorPoint door;
            door.col = col;
            door.row = row;
            IRng& rng = movement.press_rng();
            if (!movement.walkable(col, row) && !civ.door_exit(col, row, movement, rng, door)) {
                o.queue.erase(o.queue.begin());
                continue;
            }
            if (!movement.walkable(e.fine_col, e.fine_row)) {
                CivilianDirector::DoorPoint out;
                if (!civ.door_exit(e.fine_col, e.fine_row, movement, rng, out)) break;
                e.fine_col = static_cast<std::uint16_t>(out.col);
                e.fine_row = static_cast<std::uint16_t>(out.row);
                e.sub_x = static_cast<std::int8_t>(out.sub_x);
                e.sub_y = static_cast<std::int8_t>(out.sub_y);
            }
            o.queue.erase(o.queue.begin());
            free->crime_col = col;
            free->crime_row = row;
            free->counter = 0;
            free->shot = false;
            free->stepping = false;
            free->mode = 1;
            movement.order_goto(free->entity_index, door.col, door.row);
        }
    }
}

void ReporterPatrol::go_home(Walker& w, Entity& e, MovementSystem& movement,
                             const CivilianDirector& civ) {
    set_action(e, movement, kActStand);
    w.mode = 3;
    w.stepping = false;
    const Org& o = orgs_[w.org];
    CivilianDirector::DoorPoint door;
    if (o.office_col >= 0 &&
        civ.door_exit(o.office_col, o.office_row, movement, movement.press_rng(), door))
        movement.order_goto(w.entity_index, door.col, door.row);
    else
        movement.cancel_goto(w.entity_index);
}

bool ReporterPatrol::step_walker(Walker& w, EntityStore& entities, MovementSystem& movement,
                                 const CivilianDirector& civ, int tick_scale) {
    auto& all = entities.all_mutable();
    if (w.entity_index >= all.size() || w.org >= orgs_.size()) return false;
    Entity& e = all[w.entity_index];
    if (!e.alive || !e.on_map() || e.custody) return false;
    const DrawScope draw_scope(w.entity_index, DrawSys::Reporter);   // PERACTOR S1: the per-walker entry
    movement.set_controlled(w.entity_index, true);
    movement.set_private_stream(w.entity_index, true);
    e.anim_set = kAnimSet;   // 0x702B40 L165, every pass
    // Carry r10: 0x702B40 runs the base executor (0x402A4F, L162) for every
    // top goal but its own photograph Stop (type 1, mode 1: the work, mode 2 here): the walks to the
    // crime and home (modes 1 / 3) take 0x5D2740, ++(+0x44) and the slot's play on the 16th.
    if ((w.mode == 1 || w.mode == 3) && !movement.goto_done(w.entity_index)) {
        ++e.look_tick;
        if ((e.look_tick & 0xFu) == 0) base_play_.push_back(w.entity_index);
    }
    if (w.mode == 0) return false;
    // A run from a gunman (goal 5) or a fight (goal 13) empties his goals (0x5631B0); 0x702B40 with
    // no goal left sends him home.
    if (e.flee_from1 != 0 || movement.pinned(w.entity_index)) return false;
    if (w.mode == 1 || w.mode == 3) {
        const auto lost_walk = [&] {
            const MovementSystem::WalkProbe p = movement.walk_probe(w.entity_index);
            return p.has_agent && !p.directed && !p.done;
        };
        if (lost_walk()) {
            go_home(w, e, movement, civ);
            if (lost_walk()) w.mode = 0;   // no way to the office
            return false;
        }
    }
    if (w.mode == 1) {
        if (!movement.goto_done(w.entity_index)) return false;
        movement.cancel_goto(w.entity_index);
        w.mode = 2;
        set_action(e, movement, kActStand);
        return false;
    }
    if (w.mode == 3) {
        if (!movement.goto_done(w.entity_index)) return false;
        movement.cancel_goto(w.entity_index);
        const Org& o = orgs_[w.org];
        if (o.office_col >= 0) {   // order 16 done: indoors
            e.fine_col = static_cast<std::uint16_t>(o.office_col);
            e.fine_row = static_cast<std::uint16_t>(o.office_row);
            e.sub_x = 48;
            e.sub_y = 48;
        }
        set_action(e, movement, kActStand);
        w.mode = 0;
        return false;
    }
    // Mode 2: 0x702B40.
    if (w.stepping) {
        const int dx = w.step_x - e.sub_x, dy = w.step_y - e.sub_y;
        if (dx == 0 && dy == 0) {
            w.stepping = false;
            set_action(e, movement, kActStand);
            return false;
        }
        const int step = 2 * tick_scale;
        e.sub_x = static_cast<std::int8_t>(e.sub_x + std::clamp(dx, -step, step));
        e.sub_y = static_cast<std::int8_t>(e.sub_y + std::clamp(dy, -step, step));
        e.facing = MovementSystem::facing_from_delta((dx > 0) - (dx < 0), (dy > 0) - (dy < 0));
        const int n = movement.anim_frames(e);
        e.frame = static_cast<std::uint8_t>(n > 0 ? (e.frame + 1) % n : 0);
        return false;
    }
    if (w.counter == 1) {
        if (w.shot) {
            w.shot = false;
            go_home(w, e, movement, civ);
        } else {
            w.counter = 0;
        }
        return false;
    }
    if (w.counter == 0)
        w.counter = static_cast<std::uint16_t>((movement.press_rng().next_u32() & 6u) + 8u);   // 0x2E3
    if ((w.counter & 1u) == 0) {
        if (e.action == kActShoot) {
            // 0x6AC6D0 case 6: action 7, frame 7.
            const bool fired = e.frame == 7;
            const int f = e.frame + tick_scale;
            if (f >= movement.anim_frames(e)) {
                set_action(e, movement, kActStand);
                --w.counter;
                w.shot = true;
            } else {
                e.frame = static_cast<std::uint8_t>(f);
            }
            return fired;
        }
        if (e.action == kActRaise) {
            const int f = e.frame + tick_scale;
            if (f >= movement.anim_frames(e))
                set_action(e, movement, kActShoot);
            else
                e.frame = static_cast<std::uint8_t>(f);
            return false;
        }
        // 0x407356: face the crime, raise the camera.
        const int dx = (static_cast<int>(w.crime_col) - e.fine_col) * 96 + 48 - e.sub_x;
        const int dy = (static_cast<int>(w.crime_row) - e.fine_row) * 96 + 48 - e.sub_y;
        std::uint8_t flip = 0;
        MovementSystem::face_toward(dx, dy, movement.row_facings(e), e.facing, flip);   // 0x5D7FA0 @0x5D7FE2
        set_action(e, movement, kActRaise);
        return false;
    }
    // Odd: another spot in the cell, 16 * (rand % 6) + 8 on each axis, not this one and not
    // the last one.
    IRng& rng = movement.press_rng();
    std::int8_t nx = w.step_x, ny = w.step_y;
    while (nx == w.step_x || nx == e.sub_x)
        nx = static_cast<std::int8_t>(16 * (rng.next_u32() % 6u) + 8);
    while (ny == w.step_y || ny == e.sub_y)
        ny = static_cast<std::int8_t>(16 * (rng.next_u32() % 6u) + 8);
    w.step_x = nx;
    w.step_y = ny;
    w.stepping = true;
    --w.counter;
    e.action = static_cast<std::uint8_t>(data::PersonAction::Walk);
    if (const data::ActionsTable* t = movement.actions()) e.anim_id = t->anim_for(e.anim_set, e.action);
    e.frame = 0;
    return false;
}

bool ReporterPatrol::org_survives(const Org& o, const CityGrid& grid) {
    if (o.gone) return false;
    const Cell* c = o.home_col >= 0 ? grid.at(static_cast<std::uint32_t>(o.home_col),
                                              static_cast<std::uint32_t>(o.home_row))
                                    : nullptr;
    if (c && c->master_col != 0xFFFF && c->master_row != 0xFFFF)
        c = grid.at(c->master_col, c->master_row);
    return c && c->type == 3 && c->biz_kind == 139;
}

void ReporterPatrol::weekly(EntityStore& entities, MovementSystem& movement, const CityGrid& grid) {
    reindex(entities);
    auto& all = entities.all_mutable();
    // Lane GAPMISC: 0x6F0320, first in every org's weekly (each org on city+0x44, ahead of
    // the 0x660B70 cull): its crime queue +0x9C (count +0xA8) is freed. Was: kept unless culled.
    spread_orgs_.clear();
    refill_slots_.clear();
    for (std::size_t oi = 0; oi < orgs_.size(); ++oi) {
        if (orgs_[oi].gone) continue;
        orgs_[oi].queue.clear();
        spread_orgs_.push_back(static_cast<std::uint8_t>(oi));
        // Round 2: 0x6F0320 unlinks each dead follower (+0x24 state 2, 0x10000000: the
        // recode's !alive && !burning) and deletes it (vt+8); then builds new ones while
        // the list holds fewer than 8 (World::run_press_refill, at the org walk's place).
        int live = 0;
        std::vector<std::uint32_t> dead;
        for (std::size_t wi = 0; wi < walkers_.size(); ++wi) {
            const Walker& w = walkers_[wi];
            if (w.org != oi || w.entity_index >= all.size()) continue;
            const Entity& e = all[w.entity_index];
            if (e.alive || e.burning) ++live;
            else dead.push_back(static_cast<std::uint32_t>(wi));
        }
        for (std::size_t k = 0; k < dead.size() && live + static_cast<int>(k) < 8; ++k)
            refill_slots_.push_back(dead[k]);
    }
    for (std::size_t oi = 0; oi < orgs_.size(); ++oi) {
        Org& o = orgs_[oi];
        if (o.gone) continue;
        if (org_survives(o, grid)) continue;
        o.gone = true;
        o.queue.clear();
        for (Walker& w : walkers_) {
            if (w.org != oi || w.entity_index >= all.size()) continue;
            movement.cancel_goto(w.entity_index);
            w.mode = 0;
            all[w.entity_index].alive = false;     // vt+8, the object goes
            all[w.entity_index].custody = true;    // no corpse on the street
        }
    }
    for (Walker& w : walkers_) {
        if (w.entity_index >= all.size() || w.org >= orgs_.size()) continue;
        Entity& e = all[w.entity_index];
        if (!e.alive) continue;
        movement.cancel_goto(w.entity_index);
        w.mode = 0;
        w.counter = 0;
        w.shot = false;
        w.stepping = false;
        const Org& o = orgs_[w.org];
        if (o.office_col >= 0) {
            e.fine_col = static_cast<std::uint16_t>(o.office_col);
            e.fine_row = static_cast<std::uint16_t>(o.office_row);
            e.sub_x = 48;
            e.sub_y = 48;
        }
        set_action(e, movement, kActStand);
        e.facing = 0;   // D: 0x702E70 (+0x0E / +0x10 := 0)
    }
}

void ReporterPatrol::seat_new_walker(Walker& w, Entity& e, MovementSystem& movement) const {
    w.mode = 0;
    w.counter = 0;
    w.shot = false;
    w.stepping = false;
    if (w.org < orgs_.size() && orgs_[w.org].office_col >= 0) {
        const Org& o = orgs_[w.org];
        e.fine_col = static_cast<std::uint16_t>(o.office_col);
        e.fine_row = static_cast<std::uint16_t>(o.office_row);
        e.sub_x = 48;
        e.sub_y = 48;
        e.home_col = static_cast<std::uint8_t>(o.office_col & 0xFF);
        e.home_row = static_cast<std::uint8_t>(o.office_row & 0xFF);
    }
    set_action(e, movement, kActStand);
    e.facing = 0;
}

}  // namespace goc::core
