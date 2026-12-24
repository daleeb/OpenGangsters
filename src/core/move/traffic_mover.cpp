// wiring: see traffic_mover.h.
#include "core/move/traffic_mover.h"
#include "core/move/rail.h"

#include <algorithm>

#include "core/map/city_grid.h"
#include "core/move/car_planner.h"
#include "core/move/traffic.h"
#include "core/move/vehicle_aux.h"
#include "data/xtx/vehicle_script.h"

namespace goc::core {

namespace {

constexpr std::size_t kNpos = static_cast<std::size_t>(-1);

// The type record a car moves by: vans (tag 12) record 3, cars (tag 13) their typeIdx.
const data::TrafficTypeRecord& type_of(const Entity& e) {
    const auto& bank = data::stock_traffic_type_records();
    const std::size_t idx = e.raw_tag == 12 ? 3u : std::min<std::size_t>(e.type_index, 2u);
    return bank[idx];
}

// 0x610430 L~175 / 0x60FCA0: both seat / door-timer arrays hold typeRec[10] units, zero.
void fit_seat_timers_of(VehicleMoverState& m, const Entity& e) {
    const std::size_t units = type_of(e).seat_units();
    if (m.door_a.size() != units) m.door_a.assign(units, MoverSeatTimer{});
    if (m.door_b.size() != units) m.door_b.assign(units, MoverSeatTimer{});
}

MoverPos6 pos_of(const Entity& e) {
    return MoverPos6{e.fine_col, e.fine_row, e.sub_x, e.sub_y};
}

CarPos car_pos(const MoverPos6& p) {
    CarPos c;
    c.x = static_cast<std::int16_t>(p.col);
    c.y = static_cast<std::int16_t>(p.row);
    c.sub_x = static_cast<std::uint8_t>(p.sx);
    c.sub_y = static_cast<std::uint8_t>(p.sy);
    return c;
}

MoverPos6 mover_pos(const CarPos& c) {
    return MoverPos6{static_cast<std::uint16_t>(c.x), static_cast<std::uint16_t>(c.y),
                     static_cast<std::int8_t>(c.sub_x), static_cast<std::int8_t>(c.sub_y)};
}

}  // namespace

std::uint32_t& TrafficMoverWorld::Links::f140(int car) { return w->ts_->cars_[static_cast<std::size_t>(car)].mv.flags140; }
int& TrafficMoverWorld::Links::next(int car) { return w->next_[static_cast<std::size_t>(car)]; }
int& TrafficMoverWorld::Links::prev(int car) { return w->prev_[static_cast<std::size_t>(car)]; }

std::size_t TrafficMoverWorld::cell_index(int col, int row) const {
    if (col < 0 || row < 0 || static_cast<std::size_t>(col) >= fw_ || static_cast<std::size_t>(row) >= fh_) return kNpos;
    return static_cast<std::size_t>(row) * fw_ + static_cast<std::size_t>(col);
}

VehicleMoverState& TrafficMoverWorld::mv() { return ts_->cars_[cur_].mv; }

std::uint32_t TrafficMoverWorld::claims_at_cell(int col, int row) const {
    const std::size_t i = cell_index(col, row);
    return i == kNpos ? 0u : claims_[i];
}

RetailMoverHandle::RetailMoverHandle() = default;
RetailMoverHandle::~RetailMoverHandle() = default;
RetailMoverHandle::RetailMoverHandle(const RetailMoverHandle& o)
    : p_(o.p_ ? std::make_unique<TrafficMoverWorld>(*o.p_) : nullptr) {}
RetailMoverHandle& RetailMoverHandle::operator=(const RetailMoverHandle& o) {
    if (this != &o) p_ = o.p_ ? std::make_unique<TrafficMoverWorld>(*o.p_) : nullptr;
    return *this;
}
RetailMoverHandle::RetailMoverHandle(RetailMoverHandle&& o) noexcept = default;
RetailMoverHandle& RetailMoverHandle::operator=(RetailMoverHandle&& o) noexcept = default;
TrafficMoverWorld& RetailMoverHandle::emplace(const data::VehicleScriptTable* scripts) {
    p_ = std::make_unique<TrafficMoverWorld>(scripts);
    return *p_;
}
void RetailMoverHandle::reset() { p_.reset(); }

void TrafficMoverWorld::copy_from(const TrafficMoverWorld& o) {
    scripts_ = o.scripts_;
    ts_ = o.ts_;
    es_ = o.es_;
    rng_ = nullptr;
    type_ = nullptr;
    body_ = nullptr;
    body_store_ = o.body_store_;
    scale_ = o.scale_;
    cur_ = o.cur_;
    fw_ = o.fw_;
    fh_ = o.fh_;
    claims_ = o.claims_;
    verts_ = o.verts_;
    vert_present_ = o.vert_present_;
    next_ = o.next_;
    prev_ = o.prev_;
    leader_ = o.leader_;
    links_.w = this;
}

void TrafficMoverWorld::bind(TrafficSystem& ts, EntityStore& es, bool seed_cars) {
    ts_ = &ts;
    es_ = &es;
    links_.w = this;
    const CityGrid& g = *ts.grid_;
    fw_ = g.fine_width();
    fh_ = g.fine_height();
    claims_.assign(fw_ * fh_, 0u);
    for (std::size_t r = 0; r < fh_; ++r)
        for (std::size_t c = 0; c < fw_; ++c)
            if (const Cell* cell = g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r)))
                claims_[r * fw_ + c] = cell->claims;
    // city+0x86FC: one queue per present vertex record (0x47C390, then the record's fields).
    const auto& recs = g.road_vertices();
    verts_.assign(recs.size(), VertexQueue{});
    vert_present_.assign(recs.size(), 0);
    for (std::size_t i = 0; i < recs.size(); ++i) {
        if (!recs[i].present) continue;
        VertexQueue& q = verts_[i];
        vq_construct(q);
        q.type = recs[i].type;
        q.b1 = recs[i].x;
        q.b2 = recs[i].y;
        q.flags = recs[i].flags;
        q.mask = recs[i].mask;
        q.head = q.tail = -1;
        vert_present_[i] = 1;
    }
    const std::size_t n = ts.cars_.size();
    next_.assign(n, -1);
    prev_.assign(n, -1);
    leader_.assign(n, -1);
    auto& all = es.all_mutable();
    for (std::size_t k = 0; k < n; ++k) {
        TrafficSystem::Car& car = ts.cars_[k];
        if (car.entity_index >= all.size()) continue;
        const Entity& e = all[car.entity_index];
        if (!seed_cars) continue;      // a save load: the saved mover state stands (GOCS v239)
        // Round 18: a gang car was built by its gang's creator (0x6CC190 / 0x684660 / 0x4B79B0, or
        // the gang loader 0x4474A0 @0x448D9F) and set down by vt+0x3C = 0x614E10, not 0x610F50.
        // Round 19: so is a police car (0x4F6ED0, 0x576F50: vt+0x3C, |= 4).
        if (car.listed()) {
            seat_614E10(ts, es, k, /*fresh=*/true);
            continue;
        }
        if (e.pcore_mover) continue;   // the PCORE image (0x610430) carries its own errand / state
        car.mv.flags54 = (car.mv.flags54 & ~0x78u) | e.ctor_gap54;   // 0x60FCA0 (the ctor's rand(0x2EB))
        // 0x610F50 (061/00610F50.txt) at the spawn position: heading and +0x158 bits 3-6 by the
        // cell's lane code, the own cell held (+0x2C bit 7), target speed typeRec[4], speed and
        // rate 4, a kind-0 errand (0x5F7AC0), +0x140 bits 0-7 clear, vertex -1, target := +4,
        // state 0, depth 12, +0x158 bits 0 / 2 clear; the stop bit was rolled at the spawn
        // (rand(0x2EC) % 7, TrafficSystem::spawn_ambient).
        VehicleMoverState& m = car.mv;
        const data::TrafficTypeRecord& t = type_of(e);
        const int hn = mover_heading_count(t);
        const Cell* cell = g.at(e.fine_col, e.fine_row);
        switch (cell ? cell->shape : 0xFF) {
        case 0: case 8:
            m.flags158 = (m.flags158 & ~0x78u) | 0x20u;
            m.heading = static_cast<std::uint8_t>(hn >> 1);
            break;
        case 1: case 9:
            m.flags158 = (m.flags158 & ~0x78u) | 0x60u;
            m.heading = 0;
            break;
        case 2: case 10:
            m.flags158 = (m.flags158 & ~0x78u) | 0x18u;
            m.heading = static_cast<std::uint8_t>((3 * hn) >> 2);
            break;
        case 3: case 11:
            m.flags158 = (m.flags158 & ~0x78u) | 0x08u;
            m.heading = static_cast<std::uint8_t>(hn >> 2);
            break;
        default:
            break;
        }
        const std::size_t ci = cell_index(e.fine_col, e.fine_row);
        if (ci != kNpos) claims_[ci] |= 0x80u;
        m.speed_target = static_cast<std::uint8_t>(t.b[4] + ((m.flags158 & 4u) ? 1 : 0));   // L100: this[86] = +0x158
        m.rate = 4;
        m.speed = 4;
        if (e.raw_tag == 12) {   // the van's vt+0x30 wrapper 0x605FE0: +0x50 / +0x49 := 3 after 0x610F50
            m.rate = 3;
            m.speed = 3;
        }
        m.errand_present = true;
        m.errand_tag = 0;
        m.flags140 &= ~0xFFu;
        m.vertex = -1;
        m.target = pos_of(e);
        m.state = 0;
        m.b144 = 12;
        m.flags158 &= ~5u;
        m.flags60 = car.stop_bit ? (m.flags60 | 0x80u) : (m.flags60 & ~0x80u);
        m.nodes.clear();
    }
}

void TrafficMoverWorld::select_car(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k) {
    ts_ = &ts;
    es_ = &es;
    rng_ = &rng;
    links_.w = this;
    cur_ = k;
    const Entity& e0 = es.all()[ts.cars_[k].entity_index];
    body_store_ = MoverBody{};
    body_store_.cls = e0.raw_tag;
    body_store_.sprite = static_cast<std::int16_t>(e0.sprite_row);
    body_store_.facing = e0.facing;
    body_store_.pos = pos_of(e0);
    body_store_.leader = k < leader_.size() ? leader_[k] : -1;
    body_ = &body_store_;
    type_ = &type_of(e0);
}

void TrafficMoverWorld::tick(TrafficSystem& ts, EntityStore& es, IRng& rng, int scale, RailSystem* trams) {
    scale_ = scale;
    // 0x663EF0. On the shared stream the tram list sits
    // between the gang/police lists and the ambient vans and cars.
    for (const std::uint32_t k : ts.step_order_) {
        if (trams && k < ts.cars_.size() && !ts.cars_[k].listed()) {
            trams->step_trams(es, *ts.grid_, scale, &rng);
            trams = nullptr;
        }
        step_car(ts, es, rng, k);
    }
    if (trams) trams->step_trams(es, *ts.grid_, scale, &rng);
    body_ = nullptr;
}

void TrafficMoverWorld::step_one(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k, int scale) {
    scale_ = scale;
    step_car(ts, es, rng, k);
    body_ = nullptr;
}

void TrafficMoverWorld::step_car(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k) {
    auto& all = es.all_mutable();
    {
        if (k >= ts.cars_.size()) return;
        TrafficSystem::Car& car = ts.cars_[k];
        if (car.entity_index >= all.size()) return;
        select_car(ts, es, rng, k);
        // 0x611300: the parts +0x18 / +0x1C / +0x20 are the entity's aux
        // count / phases / directions (0x610F50); no table (headless): none.
        Entity& pe = all[car.entity_index];
        const bool parts = ts.aux_ && ts.aux_->ready();
        if (parts) {
            if (pe.aux_n == 0xFF) aux_init(pe, *ts.aux_);
            body_store_.seat_frame.assign(pe.aux_phase.begin(), pe.aux_phase.begin() + pe.aux_n);
            body_store_.seat_rate.assign(pe.aux_dir.begin(), pe.aux_dir.begin() + pe.aux_n);
        }
        mover_tick_611300(car.mv, body_store_, *this, *type_);
        if (parts)
            for (std::size_t i = 0; i < body_store_.seat_frame.size() && i < kAuxParts; ++i) {
                pe.aux_phase[i] = body_store_.seat_frame[i];
                pe.aux_dir[i] = body_store_.seat_rate[i];
            }
        leader_[k] = body_store_.leader;
        // The object's +4 (0x401F41) and its facing (0x606050 / 0x5FA320: heading +
        // bias mod N).
        Entity& e = all[car.entity_index];
        e.fine_col = body_store_.pos.col;
        e.fine_row = body_store_.pos.row;
        e.sub_x = body_store_.pos.sx;
        e.sub_y = body_store_.pos.sy;
        const int hn = std::max(1, mover_heading_count(*type_));
        e.facing = static_cast<std::uint8_t>((car.mv.heading + car.mv.bias) % hn);
        e.heading_off = static_cast<std::int8_t>(car.mv.bias);
        car.col = e.fine_col;
        car.row = e.fine_row;
        car.dest_col = car.mv.target.col;
        car.dest_row = car.mv.target.row;
        car.stop_bit = (car.mv.flags60 & 0x80u) != 0;
    }
}

// The weekly rollover 0x65FA00: @0x6603E2 every present vertex record of city+0x86FC is emptied
// (0x47F150, thunk 0x4014AB), then @0x660408 / @0x660487 the van list city+0x23C and the car list
// city+0x25C each run vt+0x34 -> 0x615B90 (thunk 0x40939A, 061/00615B90.txt) on every vehicle:
//   +0x148 leader := none; then for a class other than 8 / 9 / 10 (the vans and cars here):
//   0x614040 the own nibble, 0x5F2670 the route list freed; with both halves of the target +0x12C
//   set, 0x607B10 on the target, then by its cell's +0x29 code the seat subs and the heading +0x4A
//   (0 / 8: 52, 48, N / 2; 1 / 9: 44, 48, 0; 2 / 10: 48, 52, 3N / 4; 3 / 11: 48, 44, N / 4; any
//   other code: 0x607B10's subs, the heading kept), the cell's +0x2C bits 5 / 6 cleared and bit 7
//   set, the car set down there (vt+4 = 0x615E80), the parts closed (+0x18 count, phases 0xFF,
//   dirs 0) and +0x24 := 0; 0x6145C0 the lookahead (and the leader); state +0x4F := 0; the stop
//   bit +0x60 bit 7 := rand(0x2F4) % 7 == 0 unless mounted (+0x54 bit 2: cleared).
//   For every class: +0x48 / +0x49 / +0x50 := typeRec[4] + (+0x158 bit 2), the links +0x134 /
//   +0x138 := none, +0x140 bits 0-7 := 0, vertex +0x128 := -1, depth +0x144 := 12, the seat /
//   door timers zeroed, +0x158 bits 0-2 := 0, +0x54 bit 1 := 0, +0x4B := 0, +0x60 bit 6 := 0,
//   +0x4E := 0, +0x15C := the unset Pos6 (0x606340).
// The old own cell keeps its +0x2C bit 7 (nothing in 0x615B90 clears it), as in retail.
void TrafficMoverWorld::weekly_reseat(TrafficSystem& ts, EntityStore& es, IRng& rng, const VehicleAuxTable* aux) {
    ts_ = &ts;
    es_ = &es;
    rng_ = &rng;
    links_.w = this;
    for (std::size_t i = 0; i < verts_.size(); ++i)
        if (vert_present_[i]) vq_week_clear(verts_[i], links_);
    const auto& all = es.all();
    // Round 21: @0x660408 walks the van list +0x23C in its order (TrafficSystem::van_list_; a ledger
    // truck is off it), @0x660487 the car list +0x25C (the ambient tag-13 cars, cars_ order).
    for (const std::uint32_t i : ts.van_list_) {
        const std::size_t k = ts.car_index_of(i);
        if (k == kNpos || ts.cars_[k].listed() || ts.cars_[k].truck || all[i].raw_tag != 12) continue;
        reseat_615B90(ts, es, rng, k, aux);
    }
    for (std::size_t k = 0; k < ts.cars_.size(); ++k) {
        const TrafficSystem::Car& car = ts.cars_[k];
        if (car.entity_index >= all.size() || all[car.entity_index].raw_tag != 13) continue;
        if (car.listed() || car.truck) continue;   // 0x65FA00 walks the city's lists, not a gang's or the police's
        reseat_615B90(ts, es, rng, k, aux);
    }
    body_ = nullptr;
}

// Round 21: the per-car body of weekly_reseat (vt+0x34 = 0x615B90), also 0x618A20's vt+0x34.
void TrafficMoverWorld::reseat_615B90(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k,
                                      const VehicleAuxTable* aux) {
    if (k >= ts.cars_.size() || ts.cars_[k].entity_index >= es.all().size()) return;
    const CityGrid& g = *ts.grid_;
    TrafficSystem::Car& car = ts.cars_[k];
    Entity& e = es.all_mutable()[car.entity_index];
    select_car(ts, es, rng, k);
    VehicleMoverState& m = car.mv;
    const data::TrafficTypeRecord& t = *type_;
    const int hn = mover_heading_count(t);
    if (k < leader_.size()) leader_[k] = -1;
    mover_claim_clear(m, *this, e.fine_col, e.fine_row);   // 0x614040
    m.nodes.clear();                                       // 0x5F2670
    if (m.target.col != 0xFFFF && m.target.row != 0xFFFF) {
        CarPos tp = car_pos(m.target);
        lane_point_607b10(g, tp, rng);   // 0x4021DA -> 0x607B10
        m.target = mover_pos(tp);
        MoverPos6 seat = m.target;
        const std::size_t ci = cell_index(static_cast<std::int16_t>(seat.col), static_cast<std::int16_t>(seat.row));
        const Cell* c = cell_at(static_cast<std::int16_t>(seat.col), static_cast<std::int16_t>(seat.row));
        if (c && ci != kNpos) {
            switch (c->shape) {
            case 0: case 8: seat.sx = 52; seat.sy = 48; m.heading = static_cast<std::uint8_t>(hn >> 1); break;
            case 1: case 9: seat.sx = 44; seat.sy = 48; m.heading = 0; break;
            case 2: case 10: seat.sx = 48; seat.sy = 52; m.heading = static_cast<std::uint8_t>((3 * hn) >> 2); break;
            case 3: case 11: seat.sx = 48; seat.sy = 44; m.heading = static_cast<std::uint8_t>(hn >> 2); break;
            default: break;
            }
            claims_[ci] = (claims_[ci] & ~0x60u) | 0x80u;
            set_pos(seat);   // vt+4 = 0x615E80
            if (aux && aux->ready()) aux_reseat(e, *aux);   // +0x18 / +0x1C / +0x20
        }
    }
    if (k < leader_.size())
        leader_[k] = mover_build_lookahead(m, *this, e.fine_col, e.fine_row, e.sub_x, e.sub_y);   // 0x6145C0
    m.state = 0;
    const bool roll = (static_cast<std::uint32_t>(this->rand(0x2F4)) % 7u) != 0;
    if (roll || (m.flags54 & 4u) != 0) m.flags60 &= ~0x80u;
    else m.flags60 |= 0x80u;
    const std::uint8_t sp = static_cast<std::uint8_t>(t.b[4] + ((m.flags158 & 4u) ? 1 : 0));
    m.speed_target = sp;
    m.rate = sp;
    m.speed = sp;
    if (k < next_.size()) next_[k] = -1;
    if (k < prev_.size()) prev_[k] = -1;
    m.flags140 &= ~0xFFu;
    m.vertex = -1;
    m.b144 = 12;
    for (auto& d : m.door_a) d = MoverSeatTimer{};
    for (auto& d : m.door_b) d = MoverSeatTimer{};
    m.flags158 &= ~7u;
    m.flags54 &= ~2u;
    m.bias = 0;
    m.flags60 &= ~0x40u;
    m.b4e = 0;
    m.dest15C = MoverPos6{0xFFFF, 0xFFFF, 48, 48};   // 0x606340
    // The wrappers 0x606100 / 0x5FA3D0: facing = heading (+0x4B is 0).
    e.facing = static_cast<std::uint8_t>(hn > 0 ? m.heading % hn : m.heading);
    e.heading_off = 0;
    car.col = e.fine_col;
    car.row = e.fine_row;
    car.dest_col = m.target.col;
    car.dest_row = m.target.row;
    car.stop_bit = (m.flags60 & 0x80u) != 0;
    body_ = nullptr;
}

// Round 21: the van's vt+0x30 (060/00605FE0.txt -> 061/00610F50.txt) on car `k`, a van not on the
// map (0x41DB30's new 0x605EB0). @ = 0x610F50's pseudocode lines.
void TrafficMoverWorld::place_610F50(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k,
                                     const MoverPos6& at) {
    if (k >= ts.cars_.size() || ts.cars_[k].entity_index >= es.all().size()) return;
    select_car(ts, es, rng, k);
    TrafficSystem::Car& car = ts.cars_[k];
    Entity& e = es.all_mutable()[car.entity_index];
    VehicleMoverState& m = car.mv;
    const data::TrafficTypeRecord& t = *type_;
    const int hn = mover_heading_count(t);
    // L45: 0x408D2D = 0x6161E0(a2, &v33, &v31, 1); the return is not read (v33 is written either way).
    MoverPos6 seat = at;
    bool v31 = false;
    (void)resolve_6161E0(at, seat, v31, 1);
    // the seat's code (+0x29) sets +0x158 bits 3-6, the heading +0x4A and v33's subs; any
    // other code keeps them. GUARD: retail reads the cell unchecked (0x402851 off the map is null).
    const Cell* c = cell_at(static_cast<std::int16_t>(seat.col), static_cast<std::int16_t>(seat.row));
    switch (c ? c->shape : 0xFF) {
    case 0: case 8:
        m.flags158 = (m.flags158 & ~0x78u) | 0x20u;
        seat.sx = 52;
        seat.sy = 48;
        m.heading = static_cast<std::uint8_t>(hn >> 1);
        break;
    case 1: case 9:
        m.heading = 0;
        seat.sx = 44;
        seat.sy = 48;
        m.flags158 = (m.flags158 & ~0x78u) | 0x60u;
        break;
    case 2: case 10:
        m.flags158 = (m.flags158 & ~0x78u) | 0x18u;
        seat.sx = 48;
        seat.sy = 52;
        m.heading = static_cast<std::uint8_t>((3 * hn) >> 2);
        break;
    case 3: case 11:
        m.flags158 = (m.flags158 & ~0x78u) | 0x08u;
        seat.sx = 48;
        seat.sy = 44;
        m.heading = static_cast<std::uint8_t>(hn >> 2);
        break;
    default:
        break;
    }
    // +0x124 := the seat's cell, its +0x2C |= 0x80; +0x48 := typeRec[4] + (+0x158 bit 2).
    const std::size_t ci = cell_index(static_cast<std::int16_t>(seat.col), static_cast<std::int16_t>(seat.row));
    if (ci != kNpos) claims_[ci] |= 0x80u;
    m.speed_target = static_cast<std::uint8_t>(t.b[4] + ((m.flags158 & 4u) ? 1 : 0));
    // +0x80 := the city's serial (the recode keys a truck by its store index); vt+4 at v33.
    set_pos(seat);
    // the parts (+0x18 the record's count, phases 0xFF, dirs 0); +0x24 := 0.
    if (ts.aux_ && ts.aux_->ready()) aux_reseat(e, *ts.aux_);
    // +0x50 := 4, +0x49 := 4: a new errand record (0x40567D = 0x5F7AC0), tag 0.
    m.rate = 4;
    m.speed = 4;
    m.errand_present = true;
    m.errand_tag = 0;
    // the links +0x134 / +0x138 := none, +0x140 bits 0-7 := 0, 0x4085F8 = 0x613680.
    if (k < next_.size()) next_[k] = -1;
    if (k < prev_.size()) prev_[k] = -1;
    m.flags140 &= ~0xFFu;
    mover_build_vector(m, t);
    // vertex +0x128 := -1, leader +0x148 := none, +0x12C := +4 (the seat), +0x4F := 0,
    // +0x144 := 12, +0x158 bit 0 cleared.
    m.vertex = -1;
    if (k < leader_.size()) leader_[k] = -1;
    m.target = MoverPos6{e.fine_col, e.fine_row, e.sub_x, e.sub_y};
    m.state = 0;
    m.b144 = 12;
    m.flags158 &= ~1u;
    // (@0x6111F1): the stop bit := rand(0x2EC) % 7 == 0 unless mounted; +0x158 bit 2 := 0.
    if (static_cast<std::uint32_t>(this->rand(0x2EC)) % 7u != 0 || (m.flags54 & 4u) != 0) m.flags60 &= ~0x80u;
    else m.flags60 |= 0x80u;
    m.flags158 &= ~4u;
    // both door-timer arrays, typeRec[10] units each, zeroed.
    fit_seat_timers_of(m, e);
    for (auto& d : m.door_a) d = MoverSeatTimer{};
    for (auto& d : m.door_b) d = MoverSeatTimer{};
    // 0x605FE0 after 0x405E52 = 0x610F50: +0x50 := +0x49 := 3; the object's facing +0xE := +0x4A
    // (less N once), +0xF := 0.
    m.rate = 3;
    m.speed = 3;
    e.facing = static_cast<std::uint8_t>(hn > 0 && m.heading >= hn ? m.heading - hn : m.heading);
    e.heading_off = 0;
    car.col = e.fine_col;
    car.row = e.fine_row;
    car.dest_col = m.target.col;
    car.dest_row = m.target.row;
    car.stop_bit = (m.flags60 & 0x80u) != 0;
    body_ = nullptr;
}

// Round 21: 0x618A20 (061/00618A20.txt; thunk 0x4082DD, called by 0x41FA80 per ledger item).
void TrafficMoverWorld::send_618A20(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k,
                                    const MoverPos6& from, const MoverPos6& to, bool a6) {
    if (k >= ts.cars_.size() || ts.cars_[k].entity_index >= es.all().size()) return;
    // v19 = {a2, a3, 48, 48}. Off the map (+4 and +6 both -1): vt+0x30 at v19. Else the
    // stop near v19 (0x408D2D = 0x6161E0, mode 1) into +0x12C and vt+0x34 = 0x615B90.
    {
        const Entity& e0 = es.all()[ts.cars_[k].entity_index];
        if (e0.fine_col == 0xFFFF && e0.fine_row == 0xFFFF) {
            place_610F50(ts, es, rng, k, from);
        } else {
            select_car(ts, es, rng, k);
            MoverPos6 v17;
            bool v15 = false;
            if (resolve_6161E0(from, v17, v15, 1)) {
                ts.cars_[k].mv.target = v17;
                reseat_615B90(ts, es, rng, k, ts.aux_);
            }
        }
    }
    select_car(ts, es, rng, k);
    TrafficSystem::Car& car = ts.cars_[k];
    VehicleMoverState& m = car.mv;
    // L46: the errand record's tag := 4 (0x610F50 / the van's earlier life made the record).
    m.errand_present = true;
    m.errand_tag = 4;
    // v22 = {a4, a5, 48, 48}; the stop near it into +0x12C, its cell |= 0x40 (| 0x20 when
    // +0x54 bit 2). Not found: +0x12C stays.
    MoverPos6 v17;
    bool v15 = false;
    if (resolve_6161E0(to, v17, v15, 1)) {
        m.target = v17;
        std::uint8_t ty = 0;
        std::uint32_t w30 = 0;
        if (std::uint32_t* c = cell_claims(static_cast<std::int16_t>(m.target.col), static_cast<std::int16_t>(m.target.row), ty, w30)) {
            *c |= 0x40u;
            if ((m.flags54 & 4u) != 0) *c |= 0x20u;
        }
    }
    // a6 (the item's export flag): a new node (0x406154 / 0x4090ED) of kind 2, +8 := 0,
    // Pos6 v22 (the `to` cell, 48 / 48), pushed in front (0x404E53 = 0x5F2540).
    if (a6) {
        MoverNode n;
        n.kind = 2;
        n.word8 = 0;
        n.pos = to;
        m.nodes.insert(m.nodes.begin(), n);
    }
    // +0x60 bit 7 (the stop bit) cleared.
    m.flags60 &= ~0x80u;
    car.dest_col = m.target.col;
    car.dest_row = m.target.row;
    car.stop_bit = false;
    body_ = nullptr;
}

bool TrafficMoverWorld::resolve_stop(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k,
                                     const MoverPos6& at, MoverPos6& out) {
    if (k >= ts.cars_.size() || ts.cars_[k].entity_index >= es.all().size()) return false;
    select_car(ts, es, rng, k);
    bool flag = false;
    const bool hit = resolve_6161E0(at, out, flag, 1);
    body_ = nullptr;
    return hit;
}

void TrafficMoverWorld::seat_614E10(TrafficSystem& ts, EntityStore& es, std::size_t k, bool fresh) {
    ts_ = &ts;
    es_ = &es;
    links_.w = this;
    if (k >= ts.cars_.size()) return;
    TrafficSystem::Car& car = ts.cars_[k];
    auto& all = es.all_mutable();
    if (car.entity_index >= all.size()) return;
    Entity& e = all[car.entity_index];
    VehicleMoverState& m = car.mv;
    const data::TrafficTypeRecord& t = type_of(e);
    const int hn = mover_heading_count(t);
    if (fresh) {
        // 0x60FCA0 (the ctor): no target (0x606340), no errand (+0x13C := 0, L106), +0x54 bits 0-2
        // clear, and its rand(0x2EB) in +0x54 bits 3-6 (the creator drew it into
        // Entity::ctor_gap54; 0 for a car whose creator does not draw it).
        m = VehicleMoverState{};
        m.flags54 = e.ctor_gap54;
        fit_seat_timers_of(m, e);
    }
    // the old target's cell (+0x12C) loses bits 7, 6 and 5 (a fresh car has none).
    if (m.target.col != 0xFFFF && m.target.row != 0xFFFF) {
        const std::size_t oi = cell_index(static_cast<std::int16_t>(m.target.col), static_cast<std::int16_t>(m.target.row));
        if (oi != kNpos) claims_[oi] &= ~0xE0u;
    }
    // +0x12C := the 0x6161E0 spiral's Pos: its cell, with the spiral's start subs (the
    // HQ / team Pos; 48 / 48 as hq_parking_cell takes them).: +0x4A by the cell's code
    // (the caller set the posed subs on the car, vt+4 L89); any other code keeps +0x4A, which the
    // recode's pose holds as the facing.
    m.target = MoverPos6{e.fine_col, e.fine_row, 48, 48};
    const Cell* cell = cell_at(e.fine_col, e.fine_row);
    switch (cell ? cell->shape : 0xFF) {
    case 0: case 8: m.heading = static_cast<std::uint8_t>(hn >> 1); break;
    case 1: case 9: m.heading = 0; break;
    case 2: case 10: m.heading = static_cast<std::uint8_t>((3 * hn) >> 2); break;
    case 3: case 11: m.heading = static_cast<std::uint8_t>(hn >> 2); break;
    default: m.heading = static_cast<std::uint8_t>(hn > 0 ? e.facing % hn : e.facing); break;
    }
    // the new cell held (+0x124 := it, +0x2C |= 0x80).
    const std::size_t ci = cell_index(e.fine_col, e.fine_row);
    if (ci != kNpos) claims_[ci] |= 0x80u;
    // L84: +0x48 := typeRec[4] + (+0x158 bit 2), read before L160 clears the bit.
    m.speed_target = static_cast<std::uint8_t>(t.b[4] + ((m.flags158 & 4u) ? 1 : 0));
    // the parts closed (+0x18 the record's count, phases 0xFF, dirs 0).
    if (ts.aux_ && ts.aux_->ready()) aux_reseat(e, *ts.aux_);
    // +0x50 := 4, +0x24 := 0, +0x49 := 4: both door-timer arrays zeroed.
    m.rate = 4;
    m.speed = 4;
    for (auto& d : m.door_a) d = MoverSeatTimer{};
    for (auto& d : m.door_b) d = MoverSeatTimer{};
    // state +0x4F := 0, the links +0x134 / +0x138 := none, +0x140 bits 0-7 := 0.
    m.state = 0;
    if (k < next_.size()) next_[k] = -1;
    if (k < prev_.size()) prev_[k] = -1;
    m.flags140 &= ~0xFFu;
    // L142: 0x4085F8 = 0x613680, the movement vector of +0x4A.
    mover_build_vector(m, t);
    // vertex +0x128 := -1, depth +0x144 := 12, leader +0x148 := none.
    m.vertex = -1;
    m.b144 = 12;
    if (k < leader_.size()) leader_[k] = -1;
    // +0x158 bits 0 / 2 / 1 cleared, +0x60 bit 6 cleared; +0x60 bit 7 := rand(0x2F3)
    // bit 0 (drawn by the caller's placement, park_new_car_at_hq; not held: a mounted car never
    // reads it, 0x611300 @0x61151E).
    m.flags158 &= ~7u;
    m.flags60 &= ~0xC0u;
    // The creator's +0x54 |= 4 (a fresh gang car).
    if (fresh) m.flags54 |= 4u;
    // vt+0x3C's wrapper (0x5FA380 / 0x6060B0): the facing := +0x4A (bias +0x4B := 0).
    m.bias = 0;
    e.facing = static_cast<std::uint8_t>(hn > 0 ? m.heading % hn : m.heading);
    e.heading_off = 0;
    car.col = e.fine_col;
    car.row = e.fine_row;
    car.dest_col = m.target.col;
    car.dest_row = m.target.row;
    car.stop_bit = false;
}

void TrafficMoverWorld::journey_617010(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k,
                                       MoverPos6& dest) {
    if (k >= ts.cars_.size() || ts.cars_[k].entity_index >= es.all().size()) return;
    select_car(ts, es, rng, k);
    VehicleMoverState& m = mv();
    if (m.errand_present && m.errand_tag == 4) {
        // 0x402BC1 pops the head (freed, 0x40103C); the caller's Pos6 := +0x12C.
        if (!m.nodes.empty()) mover_pop_node(m);
        dest = m.target;
    } else {
        m.dest15C = dest;
        journey_617090(m);  // 0x4035B2
    }
    TrafficSystem::Car& car = ts.cars_[k];
    car.dest_col = m.target.col;
    car.dest_row = m.target.row;
    body_ = nullptr;
}

// Lane squads r9: the car's vt+0x40 0x615730 from the squad's in-car switch (0x745E70,
// `call [eax+40h]` on +0xB8). The routine itself is the mover's (vehicle_mover.cpp); the car's
// target is mirrored into the list entry as 0x617010's caller does above.
void TrafficMoverWorld::arrive_615730(TrafficSystem& ts, EntityStore& es, IRng& rng, std::size_t k) {
    if (k >= ts.cars_.size() || ts.cars_[k].entity_index >= es.all().size()) return;
    select_car(ts, es, rng, k);
    VehicleMoverState& m = mv();
    mover_arrive_mounted_615730(m, *body_, *this);
    TrafficSystem::Car& car = ts.cars_[k];
    car.dest_col = m.target.col;
    car.dest_row = m.target.row;
    body_ = nullptr;
}

// 0x617090 (061/00617090.txt; @ = its disassembly). `this` is the selected car (cur_).
void TrafficMoverWorld::journey_617090(VehicleMoverState& m) {
    // (@0x6170AD-@0x6170FC): +0x158 bit 1, +0x54 bit 1, or a head of a kind other than 0 / 2
    // returns at once (+0x15C stays).
    if ((m.flags158 & 2u) != 0 || (m.flags54 & 2u) != 0) return;
    if (!m.nodes.empty() && m.nodes.front().kind != 0 && m.nodes.front().kind != 2) return;
    m.flags158 &= ~1u;   // L36
    Entity& e = es_->all_mutable()[ts_->cars_[cur_].entity_index];
    const MoverPos6 here = body_ ? body_->pos : pos_of(e);   // +4
    // the own cell's (+0x124) code: a lane or 0x36 clears +0x60 bit 6, any other sets it.
    if (const Cell* oc = cell_at(static_cast<std::int16_t>(here.col), static_cast<std::int16_t>(here.row))) {
        switch (oc->shape) {
        case 0: case 1: case 2: case 3: case 8: case 9: case 10: case 11: case 0x36:
            m.flags60 &= ~0x40u;
            break;
        default:
            m.flags60 |= 0x40u;
            break;
        }
    }
    if ((m.flags60 & 0x40u) != 0) return;   // L60: 0x6121F0 L149 / vt+4 retry it
    // the old target's cell loses +0x2C bits 6 and 5 (not 7).
    {
        std::uint8_t ty = 0;
        std::uint32_t w30 = 0;
        if (std::uint32_t* c = cell_claims(static_cast<std::int16_t>(m.target.col), static_cast<std::int16_t>(m.target.row), ty, w30))
            *c &= ~0x60u;
    }
    // +0x12C := 0x6161E0(+0x15C, &v22, 1), then 0x60C0D0 (0x407509) and 0x607B10
    // (0x4021DA) on it in place.
    MoverPos6 found;
    bool v22 = false;
    resolve_6161E0(m.dest15C, found, v22, 1);
    CarPos tp = car_pos(found);
    ts_->door_fix_60c0d0(tp, *rng_);
    lane_point_607b10(*ts_->grid_, tp, *rng_);
    m.target = mover_pos(tp);
    // the new target's cell |= 0x40, and 0x20 when mounted. GUARD: retail dereferences
    // the cell unchecked; off the map nothing is claimed.
    {
        std::uint8_t ty = 0;
        std::uint32_t w30 = 0;
        if (std::uint32_t* c = cell_claims(static_cast<std::int16_t>(m.target.col), static_cast<std::int16_t>(m.target.row), ty, w30)) {
            *c |= 0x40u;
            if ((m.flags54 & 4u) != 0) *c |= 0x20u;
        }
    }
    if (!m.nodes.empty()) {
        MoverNode& h = m.nodes.front();
        if (h.kind == 2) {
            h.word8 = 0x0101;   // +8 := +9 := 1 (the parked car pulls out)
        } else if (!v22) {
            if ((m.flags54 & 2u) != 0) {
                // (@0x61721C-@0x617336): a running script with a kind-2 node after the head:
                // the list's TAIL is popped (0x409606 = 0x5F2610) and freed, a PULL_OUT at +0x12C
                // appended (0x407B99 = 0x5F62E0), and the head's +8 word := 9 (PULL_OUT_2) when the
                // cell one step along +0x4A is a type-0 lane cell with no +0x2C bits 0-3 / 7 (L141: the
                // head, a kind-0 node).
                if (m.nodes.size() >= 2 && m.nodes[1].kind == 2) {
                    m.nodes.pop_back();
                    mover_push_pull_out(m, m.target);
                    MoverPos6 b = here;
                    const int hd = m.heading;
                    const int n = static_cast<std::uint8_t>(type_ ? mover_heading_count(*type_) : 16);
                    if (hd == 0) b.row = static_cast<std::uint16_t>(b.row - 1);
                    else if ((n >> 2) == hd) b.col = static_cast<std::uint16_t>(b.col + 1);
                    else if ((n >> 1) == hd) b.row = static_cast<std::uint16_t>(b.row + 1);
                    else if (((3 * n) >> 2) == hd) b.col = static_cast<std::uint16_t>(b.col - 1);
                    std::uint8_t ty = 0;
                    std::uint32_t w30 = 0;
                    const std::uint32_t* c = cell_claims(static_cast<std::int16_t>(b.col), static_cast<std::int16_t>(b.row), ty, w30);
                    if (c && ty == 0) {
                        switch (cell_code(static_cast<std::int16_t>(b.col), static_cast<std::int16_t>(b.row))) {
                        case 0: case 1: case 2: case 3: case 8: case 9: case 10: case 11:
                            if ((*c & 0x8Fu) == 0) m.nodes.front().word8 = 9;
                            break;
                        default:
                            break;
                        }
                    }
                    m.state = 1;   // L147, @0x617336
                }
            } else {
                m.nodes.clear();   // 0x408D1E = 0x5F2670, the list freed
                m.state = 1;
            }
        }
    } else {
        // a new kind-2 node at +4, +8 := +9 := 1, appended (0x404E53 = 0x5F2540).
        MoverNode a;
        a.kind = 2;
        a.pos = here;
        a.word8 = 0x0101;
        m.nodes.push_back(a);
    }
    // no errand -> a new kind-0 record (0x40567D = 0x5F7AC0).
    if (!m.errand_present) {
        m.errand_present = true;
        m.errand_tag = 0;
    }
    m.dest15C = MoverPos6{0xFFFF, 0xFFFF, 48, 48};   // L184: 0x40253B = 0x606340
}

void TrafficMoverWorld::notify_riders() {
    if (ts_ && cur_ < ts_->cars_.size()) ts_->rider_calls_.push_back(ts_->cars_[cur_].entity_index);
}

void TrafficMoverWorld::add_car() {
    next_.push_back(-1);
    prev_.push_back(-1);
    leader_.push_back(-1);
}

void TrafficMoverWorld::remove_car(TrafficSystem& ts, EntityStore& es, std::size_t k) {
    ts_ = &ts;
    es_ = &es;
    links_.w = this;
    if (k >= ts.cars_.size()) return;
    TrafficSystem::Car& car = ts.cars_[k];
    VehicleMoverState& m = car.mv;
    cur_ = k;
    if (car.entity_index < es.all().size()) {
        const Entity& e = es.all()[car.entity_index];
        // 0x618CD0: 0x614040 the directional nibble, 0x614400 the claim counters.
        mover_claim_clear(m, *this, e.fine_col, e.fine_row);
        mover_claims_drop(m, *this);
    }
    // the target's +0x2C bits 6, 7 and 5 cleared.
    if (m.target.col != 0xFFFF && m.target.row != 0xFFFF) {
        const std::size_t ti = cell_index(static_cast<std::int16_t>(m.target.col), static_cast<std::int16_t>(m.target.row));
        if (ti != kNpos) claims_[ti] &= ~0xE0u;
    }
    // GUARD: 0x618CD0 does not leave a vertex queue; a car still queued would leave a link to a
    // car that is never stepped again. The recode renumbers the links, so it leaves the queue.
    if (VertexQueue* q = vertex(m.vertex))
        if ((m.flags140 & 0x40u) != 0) vq_unlink(*q, links_, static_cast<int>(k));   // queued: bit 6
    const int ki = static_cast<int>(k);
    const auto fix = [ki](int& v) {
        if (v == ki) v = -1;
        else if (v > ki) --v;
    };
    for (int& v : next_) fix(v);
    for (int& v : prev_) fix(v);
    for (int& v : leader_) fix(v);
    for (std::size_t i = 0; i < verts_.size(); ++i) {
        if (!vert_present_[i]) continue;
        fix(verts_[i].head);
        fix(verts_[i].tail);
    }
    if (k < next_.size()) next_.erase(next_.begin() + static_cast<std::ptrdiff_t>(k));
    if (k < prev_.size()) prev_.erase(prev_.begin() + static_cast<std::ptrdiff_t>(k));
    if (k < leader_.size()) leader_.erase(leader_.begin() + static_cast<std::ptrdiff_t>(k));
    body_ = nullptr;
}

// city+0x940: the part's frame count for the facing (record `sprite` +12 -> +8 part + 4 -> +8
// facing + 2), the VehicleAuxTable's max; no table: 1.
int TrafficMoverWorld::seat_frame_count(std::int16_t sprite, int seat, std::uint8_t facing) {
    const VehicleAuxTable* t = ts_ ? ts_->aux_ : nullptr;
    if (!t || !t->ready() || sprite < 0 || seat < 0) return 1;
    return t->max_of(static_cast<std::uint16_t>(sprite), static_cast<std::size_t>(seat), facing);
}

std::uint32_t* TrafficMoverWorld::slot_claims(std::size_t slot) {
    const MoverSlot& s = mv().slots[slot];
    if (s.x == 0xFF) return nullptr;
    const Cell* c = ts_->grid_->at(s.x, s.y);
    if (!c || c->type != 0) return nullptr;
    const std::size_t i = cell_index(s.x, s.y);
    return i == kNpos ? nullptr : &claims_[i];
}

std::uint32_t* TrafficMoverWorld::claims_at(int col, int row, std::uint8_t& type) {
    std::uint32_t w30 = 0;
    return cell_claims(col, row, type, w30);
}

std::uint32_t* TrafficMoverWorld::cell_claims(int col, int row, std::uint8_t& type, std::uint32_t& word30) {
    const std::size_t i = cell_index(col, row);
    if (i == kNpos) return nullptr;
    const Cell* c = ts_->grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    if (!c) return nullptr;
    type = c->type;
    word30 = c->word30;
    return &claims_[i];
}

int TrafficMoverWorld::vertex_type(std::uint32_t index) {
    return index < verts_.size() && vert_present_[index] ? verts_[index].type : -1;
}

void TrafficMoverWorld::cell_objects(int col, int row, std::vector<MoverCellObject>& out) {
    out.clear();
    const auto& all = es_->all();
    for (std::size_t j = 0; j < ts_->cars_.size(); ++j) {
        const TrafficSystem::Car& c = ts_->cars_[j];
        if (c.entity_index >= all.size()) continue;
        const Entity& e = all[c.entity_index];
        if (e.fine_col != col || e.fine_row != row) continue;
        MoverCellObject o;
        o.id = static_cast<int>(j);
        o.cls = e.raw_tag;
        o.b79 = c.mv.state;
        out.push_back(o);
    }
}

int TrafficMoverWorld::rand(int) { return static_cast<int>(rng_->next_u32()); }

void TrafficMoverWorld::leave_vertex(std::int32_t vertex) {
    if (VertexQueue* q = this->vertex(vertex)) vq_leave(*q, links_, static_cast<int>(cur_));
}

// vt+4 = 0x615E80 (061/00615E80.txt): the vertex leave when the car holds a grant (+0x128 >= 0,
// +0x140 bit 7) and the new cell has no gate (+0x2C bit 4); the own cell +0x124 follows +4;
// class 8 stops there; +0x54 bit 0 := the block's type is 34-37; then 0x617090 (+0x60 bit 6) and
// the arrival routine (+0x158 bit 0).
void TrafficMoverWorld::set_pos(const MoverPos6& p) {
    VehicleMoverState& m = mv();
    Entity& e = es_->all_mutable()[ts_->cars_[cur_].entity_index];
    const std::uint8_t cls = body_ ? body_->cls : e.raw_tag;
    auto place = [&]() {
        e.fine_col = p.col;
        e.fine_row = p.row;
        e.sub_x = p.sx;
        e.sub_y = p.sy;
        if (body_) body_->pos = p;
    };
    if (cls == 9 || cls == 10) { place(); return; }
    const std::size_t ci = cell_index(static_cast<std::int16_t>(p.col), static_cast<std::int16_t>(p.row));
    if (m.vertex >= 0 && (m.flags140 & 0x80u) != 0 && (ci == kNpos || (claims_[ci] & 0x10u) == 0)) {
        leave_vertex(m.vertex);
        m.vertex = -1;
    }
    if (cls == 8) { place(); return; }
    const CityGrid& g = *ts_->grid_;
    const std::size_t blk = static_cast<std::size_t>(static_cast<std::int16_t>(p.row) / 5) * g.width() +
                            static_cast<std::size_t>(static_cast<std::int16_t>(p.col) / 5);
    const std::uint32_t z = blk < g.width() * g.height() ? g.block_zone(blk) : 0u;
    if (z >= 34 && z <= 37) m.flags54 |= 1u;
    else m.flags54 &= ~1u;
    place();
    if ((m.flags60 & 0x40u) != 0) journey_617090(m);
    if ((m.flags158 & 1u) != 0 && body_) {
        if ((m.flags54 & 4u) != 0) mover_arrive_mounted_615730(m, *body_, *this);
        else mover_arrive_615970(m, *body_, *this);
    }
}

int TrafficMoverWorld::leader_target_speed(int leader) {
    if (leader < 0 || static_cast<std::size_t>(leader) >= ts_->cars_.size()) return 0xFF;
    return ts_->cars_[static_cast<std::size_t>(leader)].mv.speed_target;
}

VertexQueue* TrafficMoverWorld::vertex(std::int32_t index) {
    if (index < 0 || static_cast<std::size_t>(index) >= verts_.size() || !vert_present_[static_cast<std::size_t>(index)])
        return nullptr;
    return &verts_[static_cast<std::size_t>(index)];
}

void TrafficMoverWorld::step(int budget) {
    if (body_ && type_) (void)mover_step_6121F0(mv(), *body_, *this, *type_, budget);
}

int TrafficMoverWorld::cell_code(int col, int row) {
    if (cell_index(col, row) == kNpos) return -1;
    const Cell* c = ts_->grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    return c ? c->shape : -1;
}

const Cell* TrafficMoverWorld::cell_at(int col, int row) const {
    if (cell_index(col, row) == kNpos) return nullptr;
    return ts_->grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
}

// 0x6161E0 (thunk 0x408D2D), 061/006161E0.txt; addresses below are its disassembly.
//   - out := from; *a4 (flag) := 1 (0x6161E0-0x616234).
//   - The route walk (0x616224-0x6168BC) when the list holds a kind-0 node: from the lane-change
//     node's Pos6 (a kind-1 head with +8 = 10 / 11) or the car's +4, shifted by +0x158 bits 3-4 /
//     5-6 when a kind-1 run leads and neither axis matches the first kind-0 node, step along each
//     kind-0 node's dx / dy to it, then on to the next (a corner step when both axes differ). A
//     cell that is not the first step, lies in 5 <= x < 200 - 5, 5 <= y < 320 - 5 (city[180] /
//     city[181], 200 / 320), holds no +0x2C bits 5-7 and has a lane code whose partner cell is
//     missing, not type 0, or free inside the same bounds is a hit; an avenue cell (code 0x36)
//     with a5 set stops the walk without one. A hit off the avenue, not with the car on the
//     node: out := the hit cell, its subs by the code; the list is cut after that node, the node
//     takes out's Pos6 and its +9 byte is cleared; returns 1 with the flag still 1.
//   - Otherwise LABEL_109 (0x6168DC): flag := 0, the parking spiral from out, first step by the
//     heading +0x4A (N / 4, N / 2, 3N / 4 of typeRec[0]; 0 north) or the car's cell code, else
//     rand(0x2F5..0x2F7) (no own cell: rand(0x2F8..0x2FA)).
// The kind-2 arm at 0x6162A5 (0x5F2670 on a kind-2 node) is dead code: the walk above it stops
// only on a kind-0 node.
bool TrafficMoverWorld::resolve_6161E0(const MoverPos6& from, MoverPos6& out, bool& flag, int a5) {
    constexpr int kWalkW = 200, kWalkH = 320;   // city[180] / city[181]
    VehicleMoverState& m = mv();
    std::vector<MoverNode>& list = m.nodes;
    const MoverPos6 car = body_ ? body_->pos : pos_of(es_->all()[ts_->cars_[cur_].entity_index]);
    out = from;
    flag = true;
    const auto claims = [&](int x, int y) { return claims_[cell_index(x, y)]; };
    const MoverPos6 p0 =
        (!list.empty() && list[0].kind == 1 && (list[0].word8 == 10 || list[0].word8 == 11)) ? list[0].pos : car;
    std::size_t ni = 0;
    int lead = 0;
    while (ni < list.size() && list[ni].kind != 0) {   // 0x616280: node +0x10 (0x5F2500)
        ++lead;
        ++ni;
    }
    if (ni < list.size()) {
        int x = static_cast<std::int16_t>(p0.col), y = static_cast<std::int16_t>(p0.row);
        if (lead != 0 && static_cast<std::int16_t>(list[ni].pos.col) != x &&
            static_cast<std::int16_t>(list[ni].pos.row) != y) {   // 0x6162D1-0x6162F1
            x += static_cast<std::int32_t>(m.flags158 << 27) >> 30;
            y += static_cast<std::int32_t>(m.flags158 << 25) >> 30;
        }
        bool hit = false, avenue = false;
        int steps = 0;
        const auto partner = [&](int nx, int ny, bool x_in, bool y_in) {
            const Cell* n = cell_at(nx, ny);
            if (!n || n->type != 0) return true;
            return (claims(nx, ny) & 0xE0u) == 0 && x_in && y_in;
        };
        for (;;) {
            const int sdx = static_cast<std::int8_t>(list[ni].dx), sdy = static_cast<std::int8_t>(list[ni].dy);
            // GUARD: retail steps forever when a leg never meets its node (the walk leaves the map
            // and no cell can hit); 4,096 steps is past any leg on a 200 x 160 map.
            for (int guard = 0; (x != static_cast<std::int16_t>(list[ni].pos.col) ||
                                 y != static_cast<std::int16_t>(list[ni].pos.row)) && guard < 4096;
                 ++guard) {
                if (hit) break;
                const Cell* c = cell_at(x, y);
                if (c && c->type == 0) {
                    const bool base = (claims(x, y) & 0xE0u) == 0 && steps > 0 && x >= 5 && kWalkW - 5 > x &&
                                      y >= 5 && kWalkH - 5 > y;
                    switch (c->shape) {
                    case 0: case 8:
                        if (base) hit = partner(x + 1, y, x + 1 >= 5 && kWalkW - 5 > x + 1, kWalkH - 5 > y);
                        break;
                    case 1: case 9:
                        if (base) hit = partner(x - 1, y, x - 1 >= 5 && kWalkW - 5 > x - 1, kWalkH - 5 > y);
                        break;
                    case 2: case 0xA:
                        if (base) hit = partner(x, y + 1, kWalkW - 5 > x, y + 1 >= 5 && kWalkH - 5 > y + 1);
                        break;
                    case 3: case 0xB:
                        if (base) hit = partner(x, y - 1, kWalkW - 5 > x, y - 1 >= 5 && kWalkH - 5 > y - 1);
                        break;
                    case 0x36:   // 0x6166CC
                        if (a5 != 0) {
                            hit = true;
                            avenue = true;
                        }
                        break;
                    default:
                        break;
                    }
                }
                if (!hit) {
                    x += sdx;
                    y += sdy;
                }
                ++steps;
            }
            if (hit) break;
            do {   // 0x61670D: the next kind-0 node
                ++ni;
            } while (ni < list.size() && list[ni].kind != 0);
            if (ni >= list.size()) break;
            if (static_cast<std::int16_t>(list[ni].pos.col) != x && static_cast<std::int16_t>(list[ni].pos.row) != y) {
                x += sdx;   // 0x616746: the corner step, with the leg's step
                y += sdy;
            }
        }
        if (hit && !avenue) {   // 0x616768
            const Cell* c = cell_at(x, y);
            if (c && c->shape != 0x36 && (car.col != list[ni].pos.col || list[ni].pos.row != car.row)) {
                switch (c->shape) {
                case 0: case 8: out.sx = 72; out.sy = 24; break;
                case 1: case 9: out.sx = 24; out.sy = 72; break;
                case 2: case 0xA: out.sx = 72; out.sy = 72; break;
                case 3: case 0xB: out.sx = 24; out.sy = 24; break;
                default: break;
                }
                out.col = static_cast<std::uint16_t>(x);
                out.row = static_cast<std::uint16_t>(y);
                list.resize(ni + 1);   // 0x616812-0x61689B: rotate up to the node, free the rest
                list[ni].pos = out;    // 0x6168A4: 0x606360
                list[ni].word8 &= 0x00FFu;   // 0x6168B3: +9 := 0
                return true;
            }
        }
    }
    // LABEL_109 (0x6168DC).
    flag = false;
    int sdx = 0, sdy = 0;
    const int h = m.heading;
    const int n = type_ ? type_->b[0] : 16;
    if (h == 0) {
        sdy = -1;
    } else if ((n >> 2) == h) {
        sdx = 1;
    } else if ((n >> 1) == h) {
        sdy = 1;
    } else if (((3 * n) >> 2) == h) {
        sdx = -1;
    } else {
        const Cell* own = cell_at(static_cast<std::int16_t>(car.col), static_cast<std::int16_t>(car.row));   // +0x124
        int axis_id = 0x2F8, xs_id = 0x2F9, ys_id = 0x2FA;
        bool drawn = true;
        if (own) {
            axis_id = 0x2F5;
            xs_id = 0x2F6;
            ys_id = 0x2F7;
            drawn = false;
            switch (own->shape) {
            case 0: case 8: sdy = 1; break;
            case 1: case 9: sdy = -1; break;
            case 2: case 0xA: sdx = 1; break;
            case 3: case 0xB: sdx = -1; break;
            default: drawn = true; break;
            }
        }
        if (drawn) {
            if ((rand(axis_id) & 1) != 0) sdx = (rand(xs_id) & 1) != 0 ? 1 : -1;
            else sdy = (rand(ys_id) & 1) != 0 ? 1 : -1;
        }
    }
    const CityGrid& g = *ts_->grid_;
    const int maxx = 5 * static_cast<int>(g.width()) - 5;    // 0x404CEB -> 0x664E10 (city[178])
    const int maxy = 5 * static_cast<int>(g.height()) - 5;   // city[179]
    const int fc = static_cast<std::int16_t>(from.col), fr = static_cast<std::int16_t>(from.row);
    int x = static_cast<std::int16_t>(out.col), y = static_cast<std::int16_t>(out.row);
    int run = 1, step = 0;
    bool grow = false, found = false;
    for (int left = 10000;;) {
        x += sdx;
        y += sdy;
        if ((x != fc || y != fr) && x >= 5 && x < maxx && y >= 5 && y < maxy) {
            const Cell* c = cell_at(x, y);
            if (c && c->type == 0) {
                const std::uint32_t w = claims(x, y);
                if ((w & 0xE0u) == 0 && (w & 0x10u) == 0) {
                    int px = x, py = y;
                    bool lane = true;
                    switch (c->shape) {
                    case 0: case 8: px = x + 1; break;
                    case 1: case 9: px = x - 1; break;
                    case 2: case 0xA: py = y + 1; break;
                    case 3: case 0xB: py = y - 1; break;
                    default: lane = false; break;
                    }
                    if (lane) {
                        const Cell* pc = cell_at(px, py);
                        found = pc && pc->type == 0 && (claims(px, py) & 0xE0u) == 0;
                    }
                }
            }
        }
        if (++step == run) {   // 0x616C85: the turn
            step = 0;
            if (grow) ++run;
            if (sdx != 0) {
                sdy = sdx <= 0 ? -1 : 1;
                sdx = 0;
            } else {
                sdx = sdy <= 0 ? 1 : -1;
                sdy = 0;
            }
            grow = !grow;
        }
        if (found) break;
        if (--left == 0) break;
    }
    out.col = static_cast<std::uint16_t>(x);
    out.row = static_cast<std::uint16_t>(y);
    if (!found) return false;
    switch (cell_at(x, y)->shape) {   // 0x616D00
    case 0: case 8: out.sx = 72; out.sy = 24; break;
    case 1: case 9: out.sx = 24; out.sy = 72; break;
    case 2: case 0xA: out.sx = 72; out.sy = 72; break;
    case 3: case 0xB: out.sx = 24; out.sy = 24; break;
    default: break;
    }
    return true;
}

// 0x5F2F60 (005F2F60.txt) on the car's own list. The same-cell test returns 1 with
// nothing done; then the arms, 0x5F3560 and 0x5F31E0 over the whole list (both always run, their
// results ANDed in), and the terminal lane fix on the list's tail (a kind-1
// tail keeps its Pos6), `to` := the tail's Pos6.
bool TrafficMoverWorld::plan_on_list(std::vector<MoverNode>& list, const MoverPos6& from, MoverPos6& to, int a4,
                                     int dx, int dy) {
    if (to.col == from.col && to.sx == from.sx && to.row == from.row && to.sy == from.sy) return true;
    const CityGrid& g = *ts_->grid_;
    CarPlanner planner(g, ts_->river_);
    CarPos f = car_pos(from), t = car_pos(to);
    std::vector<CarRouteNode> fresh;
    int ok = planner.plan_arms(f, t, static_cast<std::uint8_t>(a4), dx, dy, fresh) ? 1 : 0;
    to = mover_pos(t);
    for (const CarRouteNode& n : fresh) {
        MoverNode mn;
        mn.kind = n.kind;
        mn.pos = mover_pos(n.pos);
        mn.dx = static_cast<std::uint8_t>(n.dx);
        mn.dy = static_cast<std::uint8_t>(n.dy);
        list.push_back(mn);
    }
    ok &= route_lane_subs_5F3560(list, from, g, *rng_) ? 1 : 0;
    ok &= route_corner_nodes_5F31E0(list, from) ? 1 : 0;
    if (!list.empty()) {
        MoverNode& tail = list.back();
        CarPos tp = car_pos(tail.pos);
        planner.terminal_fix(tp, static_cast<std::int8_t>(tail.dx), static_cast<std::int8_t>(tail.dy));
        tail.pos = mover_pos(tp);
        to = tail.pos;
    }
    return ok != 0;
}

// 0x618360 (thunk 0x40940D), 061/00618360.txt; addresses below are its disassembly.
void TrafficMoverWorld::build_route_618360(VehicleMoverState& m, const MoverPos6& from, MoverPos6& to) {
    if (to.col == from.col && to.row == from.row) return;   // 0x618387-0x61839E: returns 1
    const MoverPos6 car = body_ ? body_->pos : pos_of(es_->all()[ts_->cars_[cur_].entity_index]);
    std::vector<MoverNode>& list = m.nodes;
    // 0x6183A3-0x618559: the planner's start S (from) and heading (var_D dx, var_19 dy): the list's
    // first node when it is kind 0; else the first kind-0 node before any kind 2 (S takes its
    // cross-axis sub); else by the car's own cell code (+0x124), else by the heading +0x4A.
    MoverPos6 s = from;
    int dx = 0, dy = 0;
    if (!list.empty() && list[0].kind == 0) {
        dx = static_cast<std::int8_t>(list[0].dx);
        dy = static_cast<std::int8_t>(list[0].dy);
    } else {
        std::size_t k = 0;
        while (k < list.size() && list[k].kind != 0 && list[k].kind != 2) ++k;
        if (k < list.size() && list[k].kind == 0) {
            dx = static_cast<std::int8_t>(list[k].dx);
            dy = static_cast<std::int8_t>(list[k].dy);
            if (dx != 0) s.sy = list[k].pos.sy;
            else s.sx = list[k].pos.sx;
        } else {
            const auto pull = [](std::int8_t v) -> std::int8_t { return v >= 48 ? 72 : 24; };
            const Cell* own = cell_at(static_cast<std::int16_t>(car.col), static_cast<std::int16_t>(car.row));
            switch (own ? own->shape : 0xFF) {
            case 0: case 8: dx = 0; dy = 1; s.sx = 72; break;
            case 1: case 9: dx = 0; dy = -1; s.sx = 24; break;
            case 2: case 0xA: dx = -1; dy = 0; s.sy = 72; break;
            case 3: case 0xB: dx = 1; dy = 0; s.sy = 24; break;
            default: {
                const int h = m.heading;
                const int n = type_ ? type_->b[0] : 16;   // typeRec[0] (+0x120 -> byte 0)
                if (h == 0) {
                    dx = 0; dy = -1; s.sx = pull(s.sx);
                } else if ((n >> 2) == h) {
                    dx = 1; dy = 0; s.sy = pull(s.sy);
                } else if ((n >> 1) == h) {
                    dx = 0; dy = 1; s.sx = pull(s.sx);
                } else if (((3 * n) >> 2) == h) {
                    dx = -1; dy = 0; s.sy = pull(s.sy);
                } else {
                    dx = 0; dy = 0; s.sx = pull(s.sx); s.sy = pull(s.sy);
                }
                break;
            }
            }
        }
    }
    // 0x61855B-0x618572: a building target (0x6064C0) takes 0x60C0D0 and 0x607B10 in place.
    if (ts_->building_6064c0(static_cast<std::int16_t>(to.col), static_cast<std::int16_t>(to.row))) {
        CarPos t = car_pos(to);
        ts_->door_fix_60c0d0(t, *rng_);
        lane_point_607b10(*ts_->grid_, t, *rng_);
        to = mover_pos(t);
    }
    // 0x618577-0x61866B: a leading kind-1 run is kept (S takes the next node's col / sub_x when
    // +0x158 bits 3-4 are set, else its row / sub_y; the rest of the list is freed); a list that is
    // all kind 1 stays; a list with no kind-1 head is cleared (0x5F2670).
    std::size_t lead = 0;
    while (lead < list.size() && list[lead].kind == 1) ++lead;
    if (lead != 0) {
        if (lead < list.size()) {
            if ((m.flags158 & 0x18u) != 0) {
                s.col = list[lead].pos.col;
                s.sx = list[lead].pos.sx;
            } else {
                s.row = list[lead].pos.row;
                s.sy = list[lead].pos.sy;
            }
            list.resize(lead);
        }
    } else {
        list.clear();
    }
    mover_claim_clear(m, *this, static_cast<std::int16_t>(car.col), static_cast<std::int16_t>(car.row));   // 0x614040
    (void)plan_on_list(list, s, to, 0, dx, dy);   // 0x61868C: 0x5F2F60 (a4 = 0)
    // 0x618691-0x6187CF: the park split. With a kind-0 tail and an earlier kind-0 node: one cell
    // back from the tail along its step; on a type-0 cell whose code (byte table 0x618A08: 0/1/8/9
    // the y lanes, 2/3/A/B the x lanes, else by the tail's axis) sees the earlier node off that
    // cell's line, a copy of the tail (0x5F7DC0) is appended with +9 |= 1 (the park request) and
    // the tail itself ends on the cell back.
    if (!list.empty() && list.back().kind == 0) {
        const std::size_t t = list.size() - 1;
        std::size_t p = t;
        bool have = false;
        while (p > 0) {
            --p;
            if (list[p].kind == 0) {
                have = true;
                break;
            }
        }
        if (have) {
            MoverPos6 back = list[t].pos;
            const int tdx = static_cast<std::int8_t>(list[t].dx), tdy = static_cast<std::int8_t>(list[t].dy);
            if (tdx != 0) back.col = static_cast<std::uint16_t>(back.col - tdx);
            else back.row = static_cast<std::uint16_t>(back.row - tdy);
            const Cell* c = cell_at(static_cast<std::int16_t>(back.col), static_cast<std::int16_t>(back.row));
            if (c && c->type == 0) {
                const bool off_row = static_cast<std::int16_t>(list[p].pos.row) != static_cast<std::int16_t>(back.row);
                const bool off_col = static_cast<std::int16_t>(list[p].pos.col) != static_cast<std::int16_t>(back.col);
                bool split = false;
                switch (c->shape) {
                case 0: case 1: case 8: case 9: split = off_row && tdy != 0; break;
                case 2: case 3: case 0xA: case 0xB: split = off_col && tdx != 0; break;
                default: split = tdy != 0 ? off_row : off_col; break;
                }
                if (split) {
                    MoverNode copy = list[t];   // 0x5F7DC0 on a kind-0 node: every field
                    list[t].pos = back;
                    copy.word8 = static_cast<std::uint16_t>(copy.word8 | 0x100u);
                    list.push_back(copy);
                }
            }
        }
    }
    // 0x6187D3-0x618876: the old target's cell drops +0x2C bit 6 (and bit 5 when mounted, +0x54
    // bit 2), +0x12C := to, the new target's cell takes them (type-0 cells only).
    const std::uint32_t mark = (m.flags54 & 4u) != 0 ? 0x60u : 0x40u;
    if (const Cell* c = cell_at(static_cast<std::int16_t>(m.target.col), static_cast<std::int16_t>(m.target.row));
        c && c->type == 0)
        claims_[cell_index(static_cast<std::int16_t>(m.target.col), static_cast<std::int16_t>(m.target.row))] &= ~mark;
    m.target = to;
    if (const Cell* c = cell_at(static_cast<std::int16_t>(to.col), static_cast<std::int16_t>(to.row)); c && c->type == 0)
        claims_[cell_index(static_cast<std::int16_t>(to.col), static_cast<std::int16_t>(to.row))] |= mark;
    // 0x61887C: 0x6145C0 rebuilds the lookahead from the new list.
    const int leader = mover_build_lookahead(m, *this, static_cast<std::int16_t>(car.col),
                                             static_cast<std::int16_t>(car.row), car.sx, car.sy);
    if (body_) body_->leader = leader;
    ++ts_->plans_made_;
}

bool TrafficMoverWorld::arrival_5F5BE0(MoverPos6& probe, const MoverPos6& to) {
    CarPlanner planner(*ts_->grid_, ts_->river_);
    CarPos p = car_pos(probe);
    const bool r = planner.arrival(p, car_pos(to));
    probe = mover_pos(p);
    return r;
}

// 0x6121F0: 0x606AF0 from the car (TrafficSystem::pick_destination, the building
// sample), 0x60C0D0 on it (door_step_60c0d0), 0x607B10 (lane_point_607b10). GUARD: when the
// recode's hang probe gives up, the car's own Pos6 (the caller's loop then draws again).
MoverPos6 TrafficMoverWorld::pick_lane_point(const MoverPos6& from) {
    const int fc = static_cast<std::int16_t>(from.col), fr = static_cast<std::int16_t>(from.row);
    int bc = 0, br = 0;
    if (!ts_->pick_destination(&fc, &fr, *rng_, bc, br)) return from;
    CarPos door;
    if (!ts_->door_step_60c0d0(bc, br, rng_, door)) return from;
    lane_point_607b10(*ts_->grid_, door, *rng_);
    return mover_pos(door);
}

void TrafficMoverWorld::plan_5F2F60(VehicleMoverState& m, const MoverPos6& from, MoverPos6& to, int a4, int dx, int dy) {
    (void)plan_on_list(m.nodes, from, to, a4, dx, dy);
}

// 0x5F3560 (thunk 0x401B68), 05F/005F3560.txt. `prev` is retail's a3 (the word at the previous
// node's +6, the first from `from`); the avenue band test loops the four records city+800 (columns)
// / city+1072 (rows), 5 * rec <= v <= 5 * rec + 4; rand ids are 0x408D96's.
bool route_lane_subs_5F3560(std::vector<MoverNode>& list, const MoverPos6& from, const CityGrid& g, IRng& rng) {
    std::size_t i = 0;
    while (i < list.size() && list[i].kind != 0) ++i;   // the first kind-0 node (node +0x10 walk)
    if (i >= list.size()) return true;
    const auto in_band = [&](bool col, int v) {
        for (int k = 0; k < 4; ++k) {
            const int b = col ? g.avenue_col(k) : g.avenue_row(k);
            if (5 * b <= v && v <= 5 * b + 4) return true;
        }
        return false;
    };
    const auto pick = [&]() -> std::int8_t { return (rng.next_u32() & 1u) == 0 ? 72 : 24; };   // rand(id) & 1
    // The avenue rule: outside every band -> `none`; at band offset 0 -> `at0`, 4 -> `at4`
    // (kStay = no write), otherwise one rand draw.
    constexpr int kStay = -1;
    const auto avenue = [&](bool col, int v, int none, int at0, int at4, std::int8_t& sub) {
        if (!in_band(col, v)) {
            sub = static_cast<std::int8_t>(none);
            return;
        }
        const int r = static_cast<std::int16_t>(v) % 5;
        if (r == 0) {
            if (at0 != kStay) sub = static_cast<std::int8_t>(at0);
        } else if (r == 4) {
            if (at4 != kStay) sub = static_cast<std::int8_t>(at4);
        } else {
            sub = pick();
        }
    };
    std::int8_t psx = from.sx, psy = from.sy;
    for (; i < list.size(); ++i) {
        MoverNode& v = list[i];
        const int vdx = static_cast<std::int8_t>(v.dx), vdy = static_cast<std::int8_t>(v.dy);
        if (i + 1 == list.size()) {   // no +0x10 next: the tail, by its own step
            if (vdx != 0) {
                v.pos.sy = psy;
                v.pos.sx = vdx <= 0 ? 72 : 24;
            } else {
                v.pos.sx = psx;
                v.pos.sy = vdy <= 0 ? 72 : 24;
            }
            break;
        }
        const MoverNode& n = list[i + 1];
        const int ndx = static_cast<std::int8_t>(n.dx), ndy = static_cast<std::int8_t>(n.dy);
        const int col = static_cast<std::int16_t>(v.pos.col), row = static_cast<std::int16_t>(v.pos.row);
        const Cell* c = (col < 0 || row < 0) ? nullptr : g.at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
        if (!c || c->type != 0) return false;   // 0x402851 null or vt+0x20 != 0
        const int code = c->shape;
        if (vdx != 0 && ndy != 0) {   // an x step turning onto y: sub_x by the turn, sub_y carried
            v.pos.sy = psy;
            if (vdx == -1) {
                if (ndy == 1) {
                    switch (code) {
                    case 0: case 2: case 7: case 8: case 0xA: case 0xF: case 0x13: v.pos.sx = 72; break;
                    case 0x36: avenue(true, col, 72, 72, kStay, v.pos.sx); break;   // rand(0x2FF)
                    default: return false;
                    }
                } else {
                    switch (code) {
                    case 6: case 14: v.pos.sx = 24; break;
                    case 0x36: avenue(true, col, 24, kStay, 24, v.pos.sx); break;   // rand(0x300)
                    default: return false;
                    }
                }
            } else if (ndy == 1) {
                switch (code) {
                case 4: case 12: v.pos.sx = 72; break;
                case 0x36: avenue(true, col, 72, 72, kStay, v.pos.sx); break;   // rand(0x301)
                default: return false;
                }
            } else {
                switch (code) {
                case 1: case 3: case 5: case 9: case 0xB: case 0xD: case 0x11: v.pos.sx = 24; break;
                case 0x36: avenue(true, col, 24, kStay, 24, v.pos.sx); break;   // rand(0x302)
                default: return false;
                }
            }
        } else if (vdy == 0 || ndx == 0) {   // no turn: the +6 word := a3, both subs carried
            v.pos.sx = psx;
            v.pos.sy = psy;
        } else {   // a y step turning onto x: sub_y by the turn, sub_x carried
            v.pos.sx = psx;
            if (vdy == 1) {
                if (ndx != -1) {
                    switch (code) {
                    case 0: case 3: case 4: case 8: case 0xB: case 0xC: case 0x10: v.pos.sy = 24; break;
                    case 0x36: avenue(false, row, 24, kStay, 24, v.pos.sy); break;   // rand(0x304)
                    default: return false;
                    }
                } else {
                    switch (code) {
                    case 7: case 15: v.pos.sy = 72; break;
                    case 0x36: avenue(false, row, 72, 72, kStay, v.pos.sy); break;   // rand(0x303)
                    default: return false;
                    }
                }
            } else if (ndx == -1) {
                switch (code) {
                case 1: case 2: case 6: case 9: case 0xA: case 0xE: case 0x12: v.pos.sy = 72; break;
                case 0x36: avenue(false, row, 72, 72, kStay, v.pos.sy); break;   // rand(0x305)
                default: return false;
                }
            } else {
                switch (code) {
                case 5: case 13: v.pos.sy = 24; break;
                case 0x36: avenue(false, row, 24, kStay, 24, v.pos.sy); break;   // rand(0x306)
                default: return false;
                }
            }
        }
        psx = v.pos.sx;   // LABEL_122: a3 := this node's +6 word
        psy = v.pos.sy;
    }
    return true;
}

// 0x5F31E0 (thunk 0x407F77), 05F/005F31E0.txt and its disassembly. The pass's second point (var_1C,
// set from `from` and from each node) is never read: only the pull-back point var_24 is stored.
bool route_corner_nodes_5F31E0(std::vector<MoverNode>& list, const MoverPos6& from) {
    (void)from;
    if (list.size() < 2) return false;   // 0x5F3214
    std::size_t a = 0;
    while (a < list.size() && list[a].kind != 0) ++a;
    if (a >= list.size()) return false;
    for (std::size_t b = a + 1; b < list.size();) {
        const int adx = static_cast<std::int8_t>(list[a].dx), ady = static_cast<std::int8_t>(list[a].dy);
        const int bdx = static_cast<std::int8_t>(list[b].dx), bdy = static_cast<std::int8_t>(list[b].dy);
        bool corner = false;
        std::uint16_t script = 0;
        MoverXPos p = mover_widen(list[a].pos);   // 0x609A90
        if (adx != 0 && bdy != 0) {   // 0x5F3265-0x5F33AD
            script = adx == -1 ? (bdy == -1 ? 0 : 1) : (bdy == -1 ? 1 : 0);
            p.sx = static_cast<std::int16_t>(p.sx - 48 * adx);
            corner = true;
        } else if (ady != 0 && bdx != 0) {   // 0x5F33B2-0x5F34FE
            script = ady == -1 ? (bdx == -1 ? 1 : 0) : (bdx == -1 ? 0 : 1);
            p.sy = static_cast<std::int16_t>(p.sy - 48 * ady);
            corner = true;
        }
        if (corner) {
            mover_normalise(p);                 // 0x609A00
            list[a].pos = mover_narrow(p);      // 0x606390
            MoverNode k;                        // 0x5F22B0 + 0x5F2270: Pos6 0x606340 {-1, -1, 48, 48}
            k.kind = 1;
            k.pos = MoverPos6{0xFFFF, 0xFFFF, 48, 48};
            k.word8 = script;
            list.insert(list.begin() + static_cast<std::ptrdiff_t>(b), k);
            ++b;
        }
        a = b;   // 0x5F350C: on from the second node of the pair
        ++b;
    }
    return true;
}

}  // namespace goc::core
