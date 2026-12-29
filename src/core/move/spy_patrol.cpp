// The tag-36 HQ-patrol spies — see spy_patrol.h.
#include "core/move/spy_patrol.h"
#include "core/rng/draw_trace.h"

namespace goc::core {

namespace {

// 0x631190's 32 x 4 slot table (stack init): row r gives the
// waypoint slot of gangs 0..3 (24 permutations, then rows 0..7 again).
constexpr std::uint8_t kPerm[32][4] = {
    {0,1,2,3},{0,1,3,2},{0,2,1,3},{0,2,3,1},{0,3,1,2},{0,3,2,1},{1,0,2,3},{1,0,3,2},
    {1,2,0,3},{1,2,3,0},{1,3,0,2},{1,3,2,0},{2,0,1,3},{2,0,3,1},{2,1,0,3},{2,1,3,0},
    {2,3,0,1},{2,3,1,0},{3,0,1,2},{3,0,2,1},{3,1,0,2},{3,1,2,0},{3,2,0,1},{3,2,1,0},
    {0,1,2,3},{0,1,3,2},{0,2,1,3},{0,2,3,1},{0,3,1,2},{0,3,2,1},{1,0,2,3},{1,0,3,2}};

// 0x630C50 fear rows by slot (after vt+0x68(g, 64) for every gang).
constexpr std::uint8_t kSlotFear[3][4] = {
    {96, 160, 128, 160}, {128, 96, 160, 128}, {160, 128, 96, 96}};

}  // namespace

void SpyPatrol::build_waypoints(Spy& s, const std::vector<GangDef>& gangs,
                                const CityGrid& grid, IRng& rng) {
    // The four fronts first (gang +0x24 destroyed state / +0x2D0 == -1 /
    // front +0x56 == 0xFFFF -> none), then the one draw.
    PerGang<Waypoint> front{};
    PerGang<bool> have{};
    const std::size_t n = grid.gang_slots().size();
    for (std::size_t g = 0; g < n; ++g) {
        if (g >= gangs.size() || !gangs[g].active || gangs[g].hq_col < 0) continue;
        const Cell* c = grid.at(static_cast<std::uint32_t>(gangs[g].hq_col),
                                static_cast<std::uint32_t>(gangs[g].hq_row));
        if (!c || !c->premises || c->premises->tile_col == 0xFFFF) continue;
        // The recode keeps the front tile's col/row only; the pos6 sub
        // bytes (+0x5A) read as the cell centre.
        front[g] = Waypoint{c->premises->tile_col, c->premises->tile_row, 48, 48};
        have[g] = true;
    }
    const std::uint32_t r = rng.next_u32();   // rand(0x1C2) & 0x1F
    const std::uint32_t row = r & 0x1Fu;
    // A spy has four waypoints. In a custom game with more gangs he watches four that follow each other.
    const std::size_t first = n > 4 ? (r >> 5) % n : 0;
    for (std::size_t i = 0; i < 4; ++i) {
        const std::size_t g = (first + i) % n;
        s.wp[kPerm[row][i]] = have[g] ? front[g] : Waypoint{};
    }
}

int SpyPatrol::live_count(const EntityStore& entities) const {
    int n = 0;
    const auto& all = entities.all();
    for (const Spy& s : spies_)
        if (s.entity_index < all.size() && all[s.entity_index].alive) ++n;
    return n;
}

void SpyPatrol::tick(EntityStore& entities, MovementSystem& movement,
                     const CivilianDirector& civ, const OrderSystem* orders,
                     IRng& rng, int tick_scale) {
    for (Spy& s : spies_) tick_one(s, entities, movement, civ, orders, rng, tick_scale);
}

void SpyPatrol::tick_one(Spy& s, EntityStore& entities, MovementSystem& movement,
                         const CivilianDirector& civ, const OrderSystem* orders,
                         IRng& rng, int tick_scale) {
    const DrawScope draw_scope(s.entity_index, DrawSys::Spy);
    auto& all = entities.all_mutable();
    if (s.entity_index >= all.size()) return;
    Entity& e = all[s.entity_index];
    // +0x24 state 0x10000000 (removed) / not alive: no update.
    if (!e.alive || !e.on_map() || e.custody) return;
    // A higher goal (an explicit order / reaction) runs first (0x4033EB).
    // Carry r10 (officials / reporters / spies): with a goal on the stack 0x630F30
    // runs the base executor (0x402A4F -> 0x5D26C0 -> 0x5D2740): ++(+0x44) and, on
    // the 16th, vt+0xA0 then vt+0x58 = the slot's play (World drains base_play_requests()). A goal
    // is on the stack for an order, the walk (phase 1) and the 32-tick Stop (phase 2).
    bool goal = s.phase == 1 || (s.phase == 2 && s.wait > 0);
    if (orders) {
        const OrderQueue* q = orders->queue(s.entity_index);
        if (q && q->has_current()) goal = true;
    }
    if (goal) {
        ++e.look_tick;
        if ((e.look_tick & 0xFu) == 0) base_play_.push_back(s.entity_index);
    }
    if (orders) {
        const OrderQueue* q = orders->queue(s.entity_index);
        if (q && q->has_current()) return;
    }
    // The class-36 update owns the walker: no ambient idle shuffle
    // between its legs (the 32-tick Stop stands still).
    movement.set_controlled(s.entity_index, true);
    // A run (goal 5) or a fight (goal 13) runs first; it emptied the stack (0x5631B0), so phase 1
    // finds no walk after it, as after an arrival.
    if (e.flee_from1 != 0 || movement.pinned(s.entity_index)) return;
    if (s.phase == 1) {                       // walking (0x568870)
        const MovementSystem::WalkProbe p = movement.walk_probe(s.entity_index);
        const bool lost = p.has_agent && !p.directed && !p.done;
        if (!movement.goto_done(s.entity_index) && !lost) return;
        movement.cancel_goto(s.entity_index);
        s.phase = 2;
        s.wait = 32;                          // 0x40124E(0, 32)
        return;
    }
    if (s.phase == 2) {                       // the Stop goal
        s.wait -= tick_scale;
        if (s.wait > 0) return;
        s.phase = 0;
    }
    // Phase 0: the next set waypoint.
    Waypoint dest;
    int tries = 0;
    for (;;) {
        s.wp_index = static_cast<std::uint16_t>((s.wp_index + 1) & 3);
        ++tries;
        dest = s.wp[s.wp_index];
        if (dest.set()) break;
        if (tries >= 4) {
            dest = Waypoint{e.home_col, e.home_row, 48, 48};   // +0x3E/+0x3F
            break;
        }
    }
    int dcol = dest.col, drow = dest.row;
    if (tries == 4) {                         // 0x4056E1 -> 0x606840
        // (0x630F30 f.84-f.85, @0x63101E-@0x63101F): 0x606840 on +0x70 with a2 = +0x70, so
        // the river-bank reference is the destination slot (home, or the 4th waypoint) and then
        // each accepted sample, not the spy's own position.
        int rc = dest.col, rr = dest.row;
        if (civ.pick_destination(dest.col, dest.row, movement, rng, rc, rr, true)) {
            dcol = rc;
            drow = rr;
        }
    }
    CivilianDirector::DoorPoint door;         // 0x6071E0 on the dest
    if (!civ.door_exit(dcol, drow, movement, rng, door)) return;   // phase 0 again
    if (rng.imported_play() && movement.has_router()) {
        CivilianDirector::DoorPoint out;
        const bool indoors = !movement.walkable(e.fine_col, e.fine_row);
        if (indoors) {
            if (!civ.door_exit_5c4610(e.fine_col, e.fine_row, movement, rng, out)) return;
        } else {
            out = {e.fine_col, e.fine_row, e.sub_x, e.sub_y};
        }
        movement.ensure_agent(s.entity_index);
        if (!movement.order_goto(s.entity_index, door.col, door.row)) return;
        movement.set_dest_sub(s.entity_index, door.sub_x, door.sub_y);
        CivilianDirector::push_errand_goals(e, s.entity_index, movement, rng, out, door, indoors);
        s.phase = 1;
        return;
    }
    // Indoors (a spy standing on a building cell) leaves through a door
    // of it first, as the civilian walker does.
    if (!movement.walkable(e.fine_col, e.fine_row)) {
        CivilianDirector::DoorPoint out;
        if (!civ.door_exit(e.fine_col, e.fine_row, movement, rng, out)) return;
        e.fine_col = static_cast<std::uint16_t>(out.col);
        e.fine_row = static_cast<std::uint16_t>(out.row);
        e.sub_x = static_cast<std::int8_t>(out.sub_x);
        e.sub_y = static_cast<std::int8_t>(out.sub_y);
    }
    movement.order_goto(s.entity_index, door.col, door.row);
    s.phase = 1;

}

void SpyPatrol::weekly(EntityStore& entities, MovementSystem& movement,
                       const CivilianDirector& civ, const std::vector<GangDef>& gangs,
                       const CityGrid& grid, IRng& rng) {
    auto& all = entities.all_mutable();
    for (Spy& s : spies_) {
        if (s.entity_index >= all.size()) continue;
        Entity& e = all[s.entity_index];
        if (!e.alive || !e.on_map()) continue;
        s.b98 = 0;                                 // 0x631130
        s.b9a = 0;
        build_waypoints(s, gangs, grid, rng);      // 0x631190
        // 0x5D1EC0: the goal reset (kind 36 keeps its phase word: the mode-3
        // stamp is kind 16 only), then home sub 48/48 through the 0x609CF0
        // gate and vt+4.
        s.phase = 0;
        s.wait = 0;
        (void)civ.weekly_home(e, s.entity_index, movement, rng);   // + 0x606FF0(9)
    }
}

void SpyPatrol::spawn(EntityStore& entities, const std::vector<GangDef>& gangs,
                      const CityGrid& grid, IRng& rng, const SpyInit& init) {
    // 0x663480: the first slot 0..2 no listed spy holds.
    // The list holds live spies only (the tick purge 0x6635D0 compacts the
    // destroyed ones out), so a dead spy's slot is free again.
    std::array<bool, 3> used{};
    const auto& all = entities.all();
    for (const Spy& s : spies_)
        if (s.slot < 3 && s.entity_index < all.size() && all[s.entity_index].alive)
            used[s.slot] = true;
    std::uint32_t slot = 0;
    while (slot < 3 && used[slot]) ++slot;
    Spy s;
    s.slot = slot;
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 36;
    e.source_section = 0xFE;                       // runtime spawn
    e.gang = -1;
    // vt+0xFC 0x630C50 L6: 0x5D1FB0 first: the identity, the look, the
    // home and the position, and their draws, ahead of the 0x631190 draw.
    if (init) init(e);
    build_waypoints(s, gangs, grid, rng);          // 0x630C50 -> 0x631190
    for (std::size_t g = 0; g < grid.gang_slots(); ++g) {
        e.attitude_hostility[g] = 64;              // vt+0x68(g, 64)
        e.attitude_fear[g] = slot < 3 ? kSlotFear[slot][g % kGangs] : 128;
    }
    // CHOICE (fixtures only): no init, no placement; stand it on its first set waypoint
    // (none -> it stays off the map, the keeper's count only).
    if (!init)
        for (const Waypoint& w : s.wp)
            if (w.set()) {
                e.fine_col = w.col;
                e.fine_row = w.row;
                e.sub_x = 48;
                e.sub_y = 48;
                e.home_col = static_cast<std::uint8_t>(w.col & 0xFF);
                e.home_row = static_cast<std::uint8_t>(w.row & 0xFF);
                break;
            }
    s.b99 = static_cast<std::uint8_t>(rng.next_u32() % 3 + 1);   // +0x99
    s.entity_index = static_cast<std::uint32_t>(entities.size());
    entities.add(e);
    spies_.push_back(s);
}

int SpyPatrol::keeper(EntityStore& entities, const std::vector<GangDef>& gangs,
                      const CityGrid& grid, IRng& rng, std::uint32_t week,
                      const SpyInit& init) {
    const int n = live_count(entities);
    if (n == 3) return 0;
    int spawned = 0;
    if (week != 0) {
        if (owed_ >= 3 - n) {
            ++counter_;
            if (counter_ == 2 || counter_ == 4 || counter_ == 8) {
                --owed_;
                spawn(entities, gangs, grid, rng, init);
                ++spawned;
            }
        } else {
            owed_ = 3 - n;
            counter_ = 0;
        }
    } else {
        for (int k = 3 - n; k > 0; --k) {
            spawn(entities, gangs, grid, rng, init);
            ++spawned;
        }
    }
    return spawned;
}

}  // namespace goc::core
