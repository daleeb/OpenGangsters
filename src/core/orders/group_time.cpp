// 0x4917D0 GroupTime, 0x5679E0 order time, 0x492E80 / 0x413A50
// "only this much" (see group_time.h for the decoded contract).
#include "core/orders/group_time.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace goc::core {

namespace {

int crime_time_of(const OrderTimeEnv& env, OrderKind k) {
    const auto row = static_cast<std::size_t>(k);
    if (env.crimes && row < env.crimes->size()) return (*env.crimes)[row].order_time;
    return 0;
}

// The point-travel term of 0x5679E0 (LABEL_24 / LABEL_49 / LABEL_50): by car
// 16 per fine cell of |dx| + |dy|; on foot 24 with the order-flag bit 4,
// else 48.
int travel(const Order& o, int dx, int dy, bool car) {
    const int ax = std::abs(dx), ay = std::abs(dy);
    if (car) return 16 * ax + 16 * ay;
    if (o.flags & kOrderPlanned) return 24 * ax + 24 * ay;   // (+0xC & 0x10) >> 4
    return 48 * ax + 48 * ay;
}

// The 0x60AD60 ring walk: from (bx, by) find the nearest set cell of `work` (visit
// order: the centre, then per ring v the 4 axis points, the 8·(v-1) edge points,
// the 4 corners), clear it and move there.
bool take_nearest(OrderArea& work, int& bx, int& by) {
    // sub_4023B0(40, 32, ...): the original's city in blocks; a custom game's bigger one is walked whole.
    const int W = std::max(40, static_cast<int>(work.w)), H = std::max(32, static_cast<int>(work.h));
    const auto visit = [&](int x, int y) {
        if (!work.test(x, y)) return false;
        const std::size_t i = static_cast<std::size_t>(y) * work.w + static_cast<std::size_t>(x);
        work.bits[i >> 3] = static_cast<std::uint8_t>(work.bits[i >> 3] & ~(0x80u >> (i & 7)));
        bx = x;
        by = y;
        return true;
    };
    if (visit(bx, by)) return true;
    const int a1 = bx, a2 = by;
    for (int v = 1;; ++v) {
        if (a1 - v < 0 && v + a1 >= W && v + a2 >= H && a2 - v < 0) return false;
        if (visit(a1, a2 + v) || visit(a1, a2 - v) || visit(a1 + v, a2) ||
            visit(a1 - v, a2))
            return true;
        for (int t = 1; t < v; ++t)
            if (visit(a1 + t, a2 + v) || visit(a1 + t, a2 - v) ||
                visit(a1 - t, a2 + v) || visit(a1 - t, a2 - v) ||
                visit(a1 + v, a2 + t) || visit(a1 + v, a2 - t) ||
                visit(a1 - v, a2 + t) || visit(a1 - v, a2 - t))
                return true;
        if (visit(a1 + v, a2 + v) || visit(a1 + v, a2 - v) ||
            visit(a1 - v, a2 + v) || visit(a1 - v, a2 - v))
            return true;
    }
}

// The walk with the 0x567930 visitor, over blocks: it adds 480·|Δx|/k +
// 480·|Δy|/k (k = 4 by car, else 2) for the way there.
bool tour_step(OrderArea& work, int& bx, int& by, bool car, int& acc) {
    const int k = car ? 4 : 2;
    const int x = bx, y = by;
    if (!take_nearest(work, bx, by)) return false;
    acc += 480 * std::abs(bx - x) / k;
    acc += 480 * std::abs(by - y) / k;
    return true;
}

// 0x412BE0 / 0x4131B0: visit set cells in the same row-major order as
// OrderArea::test. Skip empty bytes, respecting short buffers and padding.
template<class Visit>
void selected_cells(const OrderArea& a, Visit visit) {
    const auto n = static_cast<std::size_t>(a.w) * a.h;
    const auto bytes = std::min(a.bits.size(), (n + 7) / 8);
    for (std::size_t i = 0; i < bytes; ++i) {
        const auto byte = a.bits[i];
        if (!byte) {   // most of an area is empty: on by eight bytes while they are, too
            for (std::uint64_t eight = 0; i + 8 < bytes; i += 8) {
                std::memcpy(&eight, &a.bits[i + 1], sizeof eight);
                if (eight) break;
            }
            continue;
        }
        for (unsigned bit = 0; bit < 8; ++bit) {
            if (!(byte & (0x80u >> bit))) continue;
            const auto k = i * 8 + bit;
            if (k < n) visit(static_cast<int>(k % a.w), static_cast<int>(k / a.w));
        }
    }
}

// 0x412BE0: the 40x32 block set of a 200x160 cell area (a block is set when
// any of its 25 cells is).
OrderArea blocks_of(const OrderArea& cells) {
    OrderArea b;
    b.resize(static_cast<std::uint16_t>(std::max(40, cells.w / 5)),
             static_cast<std::uint16_t>(std::max(32, cells.h / 5)));
    selected_cells(cells, [&](int x, int y) { b.set(x / 5, y / 5); });
    return b;
}

// The order's block-resolution set for the tour (a one-point record when
// the order carries no picked area, as OrderSystem::seed_area builds it).
OrderArea tour_blocks(const Order& o, bool cell_mode, const OrderTimeEnv& env) {
    if (o.area.empty()) {
        OrderArea b;
        b.resize(static_cast<std::uint16_t>(env.grid ? std::max(40u, env.grid->width()) : 40u),
                 static_cast<std::uint16_t>(env.grid ? std::max(32u, env.grid->height()) : 32u));
        if (o.dest_col != 0xFFFF) b.set(o.dest_col / 5, o.dest_row / 5);
        return b;
    }
    if (cell_mode) return blocks_of(o.area);
    return o.area;
}

bool cell_set(const Order& o, int x, int y) {
    if (o.area.empty()) return o.dest_col == x && o.dest_row == y;
    return o.area.test(x, y);
}

// 0x568080: the building masters of class 1..11 among the 8 cells around a
// block's centre (rows/cols 1..3, the centre (2,2) skipped).
int explore_masters(const OrderTimeEnv& env, int bx, int by) {
    const CityGrid* grid = env.grid;
    if (!grid) return 0;
    int n = 0;
    for (int r = 1; r < 4; ++r)
        for (int c = 1; c < 4; ++c) {
            if (r == 2 && c == 2) continue;
            const int fc = bx * 5 + c, fr = by * 5 + r;
            if (fc < 0 || fr < 0) continue;
            const Cell* cell = grid->at(static_cast<std::uint32_t>(fc),
                                        static_cast<std::uint32_t>(fr));
            if (!cell || cell->type < 1 || cell->type >= 12) continue;
            if (env.is_anchor && cell->type >= 6 && cell->type <= 8) {
                if (env.is_anchor(fc, fr)) ++n;
                continue;
            }
            if (cell->master_col == 0xFFFF ||
                (cell->master_col == fc && cell->master_row == fr))
                ++n;
        }
    return n;
}

const Entity* person_target(const Order& o, const OrderTimeEnv& env) {
    if (!env.entities || o.target_index1 == 0) return nullptr;
    const auto& all = env.entities->all();
    if (o.target_index1 > all.size()) return nullptr;
    return &all[o.target_index1 - 1];
}

// ---- the pass-3 bin-packer (see group_time.h) --------------------

// The 6-byte position {i16 col, i16 row, i8 sub_x, i8 sub_y} (0x606340 init:
// col/row -1, sub 48/48); col -1 = invalid.
struct Pos {
    int col = -1, row = -1;
    int sx = 48, sy = 48;
    bool valid() const { return col != -1; }
};

// 0x60ACF0: the sub-pixel Euclidean distance (96 world px per fine cell).
int pos_dist(const Pos& a, const Pos& b) {
    const long long dx = 96LL * (b.col - a.col) - a.sx + b.sx;
    const long long dy = 96LL * (b.row - a.row) - a.sy + b.sy;
    return static_cast<int>(std::sqrt(static_cast<double>(dx * dx + dy * dy)));
}

// 0x411FF0: the mean set-bit coordinate (unsigned sums / count); false when
// the bitmap is empty (the out words are left alone).
bool area_centre(const OrderArea& a, int& x, int& y) {
    unsigned sx = 0, sy = 0, n = 0;
    selected_cells(a, [&](int xx, int yy) {
        sx += static_cast<unsigned>(xx);
        sy += static_cast<unsigned>(yy);
        ++n;
    });
    if (n == 0) return false;
    x = static_cast<int>(sx / n);
    y = static_cast<int>(sy / n);
    return true;
}

// The order's cell-resolution selection (0xF/0x13 without a person, 0x12):
// the picked 200x160 set, else the one-point record of its destination.
// A cell set is 200 wide or more, a block set never.
OrderArea cell_area(const Order& o, const OrderTimeEnv& env) {
    if (!o.area.empty() && o.area.w >= 200) return o.area;
    OrderArea c;
    c.resize(static_cast<std::uint16_t>(env.grid ? env.grid->search_w() : 200),
             static_cast<std::uint16_t>(env.grid ? env.grid->search_h() : 160));
    if (o.dest_col != 0xFFFF) c.set(o.dest_col, o.dest_row);
    return c;
}

Pos entity_pos(const Entity& e) {
    Pos p;
    p.col = e.fine_col;
    p.row = e.fine_row;
    p.sx = e.sub_x;
    p.sy = e.sub_y;
    return p;
}

// 0x5674D0 (this = order+4): where the order happens.
Pos order_location(const Order& o, const OrderTimeEnv& env) {
    Pos p;   // 0x40253B: (-1, -1), sub 48/48
    const auto dest = [&]() {
        Pos d;
        d.col = o.dest_col == 0xFFFF ? -1 : o.dest_col;
        d.row = o.dest_row == 0xFFFF ? -1 : o.dest_row;
        d.sx = o.dest_sub_x;
        d.sy = o.dest_sub_y;
        return d;
    };
    const auto snapped = [&](Pos q) {   // default arm: 0x608B00, sub 0x3030
        snap_walkable(q.col, q.row, env);
        q.sx = 48;
        q.sy = 48;
        return q;
    };
    switch (static_cast<int>(o.kind)) {
        case 0x00: case 0x01: case 0x02: case 0x06: case 0x08: case 0x09:
        case 0x0D: case 0x10: case 0x11: case 0x15: case 0x19: case 0x1B:
        case 0x1C: case 0x1F:
            return dest();
        case 0x07: case 0x0C: case 0x0E: case 0x17: {   // block centre * 5 + 2
            area_centre(tour_blocks(o, false, env), p.col, p.row);
            p.col = static_cast<std::int16_t>(5 * p.col + 2);
            p.row = static_cast<std::int16_t>(5 * p.row + 2);
            return snapped(p);
        }
        case 0x0F: case 0x13:
            if (const Entity* t = person_target(o, env)) return entity_pos(*t);
            area_centre(cell_area(o, env), p.col, p.row);
            return snapped(p);
        case 0x12:
            area_centre(cell_area(o, env), p.col, p.row);
            return snapped(p);
        case 0x14: case 0x18: case 0x1A:
            if (const Entity* t = person_target(o, env)) return entity_pos(*t);
            return p;   // retail dereferences +0x1C unconditionally
        default:
            return snapped(p);
    }
}

// One order as the packer sees it: the team record's +0x68 / +0x5C / +0x64.
struct Binned {
    const Order* o = nullptr;
    int seq = 0;      // +0x68 (the booking counter): its place in TeamList::orders
    std::size_t src = 0;   // the team.orders entry, for its +0x58
    int slots = 1;    // +0x5C
    int dist = 0;     // +0x64
};

// 0x493D10: +0x68 descending.
int cmp_seq(const Binned* p, const Binned* e) {
    if (e->seq <= p->seq) return (e->seq == p->seq) - 1;
    return 1;
}

// 0x4939D0: the pass-2 group sort, the assignee's +0x40 id ascending (signed); a record with no
// assignee compares equal to everything.
int cmp_assignee_id(const OrderTimeEnv& env, const GroupTimeTeam& team, const Binned* p,
                    const Binned* e) {
    const auto who = [&](const Binned* b) -> std::uint32_t {
        return b->src < team.assignees.size() ? team.assignees[b->src] : 0u;
    };
    // The key is the person's id; a rig with no entity store keys on the entity index itself.
    const auto key = [&](std::uint32_t w) -> std::int32_t {
        if (env.entities && w <= env.entities->all().size())
            return static_cast<std::int32_t>(env.entities->all()[w - 1].id);
        return static_cast<std::int32_t>(w);
    };
    const std::uint32_t a = who(p), c = who(e);
    if (a == 0 || c == 0) return 0;
    const std::int32_t ia = key(a), ic = key(c);
    if (ia >= ic) return ia > ic ? 1 : 0;
    return -1;
}

// 0x499820 (thunk 0x406F23): the team's start over a record list. Candidates: the gang's HQ
// point, then each Office premises of the +0x1FC list in list order; a candidate's route is the
// sum of 0x60ACF0 from the position to each record's 0x5674D0 location in LIST order (0x499D30
// reads one record twice, so it never reorders), a location with col -1 adding nothing but still
// becoming the position; the later candidate wins only when strictly shorter (L157).
std::vector<Pos> team_bases(const GroupTimeTeam& team) {
    std::vector<Pos> out(1);
    out[0].col = team.hq_col;
    out[0].row = team.hq_row;
    out[0].sx = team.hq_sub_x;
    out[0].sy = team.hq_sub_y;
    for (const auto& [col, row] : team.offices) {
        Pos st;   // 0x606340: sub 48 / 48
        st.col = col;
        st.row = row;
        out.push_back(st);
    }
    return out;
}

int base_route(Pos at, const std::vector<const Order*>& recs, const OrderTimeEnv& env) {
    int sum = 0;
    for (std::size_t i = 0; i < recs.size(); ++i) {
        // 0x499820,142-153 compares the first remaining order
        // against every other one. 0x499D30 actually resolves that
        // first order twice, as do the distance and position reads.
        const Pos loc = order_location(*recs[i], env);
        if (loc.valid() && env.rng && env.rng->imported_play()) {
            for (std::size_t k = 1; k < 2 * (recs.size() - i); ++k)
                (void)order_location(*recs[i], env);
        }
        if (loc.valid()) sum += pos_dist(at, loc);
        at = loc;
    }
    return sum;
}

Pos team_start_pos(const GroupTimeTeam& team, const std::vector<const Order*>& recs,
                   const OrderTimeEnv& env) {
    if (!team.route_start) {
        Pos given;
        given.col = team.from_col;
        given.row = team.from_row;
        given.sx = team.from_sub_x;
        given.sy = team.from_sub_y;
        return given;
    }
    const std::vector<Pos> bases = team_bases(team);
    Pos best = bases[0];
    int best_sum = base_route(best, recs, env);
    for (std::size_t i = 1; i < bases.size(); ++i) {
        const int sum = base_route(bases[i], recs, env);
        if (best_sum > sum) {
            best_sum = sum;
            best = bases[i];
        }
    }
    return best;
}

// May the team start from another base than 0x499820's?
bool tries_every_base(const GroupTimeTeam& team, const OrderTimeEnv& env) {
    return env.grid && env.grid->fix_original_bugs() && team.route_start && !team.offices.empty();
}

// The team's bases but `taken`, the shortest way over `recs` first. `still` must not draw.
std::vector<Pos> other_bases(const GroupTimeTeam& team, const Pos& taken,
                             const std::vector<const Order*>& recs, const OrderTimeEnv& still) {
    std::vector<std::pair<int, Pos>> by_way;
    for (const Pos& b : team_bases(team))
        if (b.col != taken.col || b.row != taken.row) by_way.emplace_back(base_route(b, recs, still), b);
    std::stable_sort(by_way.begin(), by_way.end(),
                     [](const auto& p, const auto& e) { return p.first < e.first; });
    std::vector<Pos> out;
    for (const auto& [way, b] : by_way) out.push_back(b);
    return out;
}

Pos group_start_pos(const GroupTimeTeam& team, const std::vector<const Order*>& recs,
                    const OrderTimeEnv& env) {
    const Pos first = team_start_pos(team, recs, env);
    if (!tries_every_base(team, env)) return first;
    const OrderTimeEnv still = env.without_draws();
    const auto fits = [&](const Pos& from) {
        int sum = 0;
        for (const Order* o : recs) {
            const int t = order_time_cost(*o, from.col, from.row, team.car, still);
            sum += t;
            if (t < 0 || sum > still.week()) return false;
        }
        return true;
    };
    if (fits(first)) return first;
    for (const Pos& b : other_bases(team, first, recs, still))
        if (fits(b)) return b;
    return first;
}

struct Packer {
    const GroupTimeTeam& team;
    const OrderTimeEnv& env;
    int free = 0;                                  // +0x240
    int rem = 0;                                   // +0x24C
    Pos team_pos;                                  // +0x250 (mutated)
    std::vector<std::vector<const Binned*>> cell;  // +0x248 rows x 24 slots
    std::vector<Pos> row_pos;                      // row record +0x0E
    std::vector<GroupTimePlacement>* placement = nullptr;   // Where each order went

    // 0x499B80: the order's start position.
    Pos start_of(const Binned& b) const {
        const Pos loc = order_location(*b.o, env);
        const int crew = b.o->crew;
        if (!loc.valid() || free <= crew) return team_pos;
        int best = -1, at = 0;
        for (int k = 0; k < crew; ++k) {
            const int d = pos_dist(row_pos[static_cast<std::size_t>(k)], loc);
            if (d > best) {
                best = d;
                at = k;
            }
        }
        return row_pos[static_cast<std::size_t>(at)];
    }

    // The original looks at the first row's first slot alone and writes the order over whatever
    // the other rows and later slots hold (0x493230, 0x493730). With the fixes on all of them count.
    bool taken(int r, int s, const Binned& b) const {
        if (!env.grid || !env.grid->fix_original_bugs()) return false;
        for (int j = 0; j < b.o->crew; ++j)
            for (int q = 0; q < b.slots && s + q < kGroupTimeSlots; ++q)
                if (cell[static_cast<std::size_t>(r + j)][static_cast<std::size_t>(s + q)]) return true;
        return false;
    }

    // 0x493730: some free cell whose crew rows and slot run stay on the grid.
    bool fits_anywhere(const Binned& b) const {
        for (int s = 0; s < kGroupTimeSlots; ++s)
            for (int r = 0; r < free; ++r) {
                if (cell[static_cast<std::size_t>(r)][static_cast<std::size_t>(s)]) continue;
                if (r + b.o->crew <= free && (b.slots <= 0 || s + b.slots <= kGroupTimeSlots) &&
                    !taken(r, s, b))
                    return true;
            }
        return false;
    }

    // 0x493A30 (this[147] = rem): the rows-left fit first, then crew desc,
    // slots desc, distance asc.
    int cmp_fit(const Binned* p, const Binned* e) const {
        const int pc = p->o->crew, ec = e->o->crew;
        if (pc <= rem && ec > rem) return -1;
        if (pc > rem && ec <= rem) return 1;
        if (ec < pc) return -1;
        if (ec > pc) return 1;
        if (e->slots < p->slots) return -1;
        if (e->slots > p->slots) return 1;
        if (e->dist >= p->dist) return (e->dist <= p->dist) - 1;
        return 1;
    }

    void clear_cells(const Binned* b, int r, int s) {
        for (int j = 0; j < b->o->crew; ++j)
            for (int q = 0; q < b->slots; ++q)
                if (s + q < kGroupTimeSlots) {
                    auto& c = cell[static_cast<std::size_t>(r + j)][static_cast<std::size_t>(s + q)];
                    if (c == b) c = nullptr;
                }
    }

    // 0x493230.
    int pack(std::vector<Binned*>& list) {
        retail_list_sort(list, cmp_seq, env.rng);
        for (int s = 0; s < kGroupTimeSlots && !list.empty(); ++s) {
            for (int r = 0; r < free && !list.empty(); ++r) {
                if (cell[static_cast<std::size_t>(r)][static_cast<std::size_t>(s)]) continue;
                rem = free - r;
                for (int k = 0; k < rem; ++k) {
                    Pos& rp = row_pos[static_cast<std::size_t>(k)];
                    rp = team_pos;
                    if (s >= 2) {   // s == 1: the dec-to-zero quirk keeps +0x250
                        const Binned* prev = cell[static_cast<std::size_t>(r + k)]
                                                 [static_cast<std::size_t>(s - 1)];
                        if (prev) {
                            const Pos prior = order_location(*prev->o, env);
                            if (prior.valid()) rp = prior;
                        }
                    }
                }
                for (Binned* b : list) {
                    team_pos = start_of(*b);
                    const Pos loc = order_location(*b->o, env);
                    b->dist = loc.valid() ? pos_dist(team_pos, loc) : 0;
                    const int t = order_time_cost(*b->o, team_pos.col, team_pos.row,
                                                  team.car, env);
                    b->slots = t / (env.week() / kGroupTimeSlots) + 1;
                }
                retail_list_sort(list, [this](const Binned* p, const Binned* e) {
                    return cmp_fit(p, e);
                }, env.rng);
                bool placed = false, skipped = false;
                for (std::size_t i = 0; i < list.size() && !placed; ++i) {
                    Binned* b = list[i];
                    const int crew = b->o->crew;
                    if (crew + r > free) {
                        if (r > 0) skipped = true;
                        continue;
                    }
                    if (taken(r, s, *b)) {
                        skipped = true;
                        continue;
                    }
                    for (int j = 0; j < crew; ++j)
                        for (int q = 0; q < b->slots; ++q) {
                            if (s + q >= kGroupTimeSlots) return kRefusalNotEnoughTime;
                            cell[static_cast<std::size_t>(r + j)][static_cast<std::size_t>(s + q)] = b;
                        }
                    bool all = true;
                    for (const Binned* other : list)
                        if (other != b && !fits_anywhere(*other)) all = false;
                    if (all) {
                        if (placement && b->seq >= 0 &&
                            static_cast<std::size_t>(b->seq) < placement->size())
                            (*placement)[static_cast<std::size_t>(b->seq)] = GroupTimePlacement{r, s};
                        list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                        r += crew - 1;
                        placed = true;
                    } else {
                        clear_cells(b, r, s);
                    }
                }
                if (!placed && !skipped) return kRefusalNotEnoughTime;
            }
        }
        return list.empty() ? 0 : kRefusalNotEnoughPeople;
    }
};

}  // namespace

bool snap_walkable(int& col, int& row, const OrderTimeEnv& env) {
    if (!env.walkable) return false;
    const int x = col, y = row;
    const auto hit = [&](int c, int r) {
        if (!env.walkable(c, r)) return false;
        col = c;
        row = r;
        return true;
    };
    for (int v = 0;; ++v) {
        if (x - v < 0 && x + v >= (env.grid ? env.grid->search_w() : 200) &&
            y + v >= (env.grid ? env.grid->search_h() : 160) && y - v < 0)
            return false;
        if (hit(x, y + v) || hit(x, y - v) || hit(x + v, y) || hit(x - v, y)) return true;
        for (int t = 1; t < v; ++t)
            if (hit(x + t, y + v) || hit(x + t, y - v) || hit(x - t, y + v) ||
                hit(x - t, y - v) || hit(x + v, y + t) || hit(x + v, y - t) ||
                hit(x - v, y + t) || hit(x - v, y - t))
                return true;
        if (hit(x + v, y + v) || hit(x + v, y - v) || hit(x - v, y + v) ||
            hit(x - v, y - v))
            return true;
    }
}

int order_time_cost(const Order& o, int from_col, int from_row, bool car,
                    const OrderTimeEnv& env) {
    const int ct = crime_time_of(env, o.kind);   // city+0x16F8 + 32·kind
    const int k = static_cast<int>(o.kind);
    const auto dest_travel = [&]() {
        if (o.dest_col == 0xFFFF) return 0;
        return travel(o, static_cast<int>(o.dest_col) - from_col,
                      static_cast<int>(o.dest_row) - from_row, car);
    };
    switch (k) {
        case 0x00: {   // GoTo: the whole budget, or -1 out of reach
            const int t = dest_travel();
            return t <= env.week() ? env.week() : -1;
        }
        case 0x07:   // Collect: per visited block CT + 400
        case 0x0C: { // Explore: per block masters·(CT + 200) + 200
            OrderArea work = tour_blocks(o, false, env);
            int bx = from_col / 5, by = from_row / 5;
            int acc = 0;
            while (work.count() > 0) {
                if (!tour_step(work, bx, by, car, acc)) break;
                if (k == 0x07)
                    acc += ct + 400;
                else
                    acc += explore_masters(env, bx, by) * (ct + 200) + 200;
            }
            return acc;
        }
        case 0x0F:   // Recruit / Intimidate: a person target travels there,
        case 0x13:   // else the cell-area tour
        case 0x12: { // Extort: always the cell-area tour
            if (k != 0x12) {
                if (const Entity* p = person_target(o, env))
                    return ct + travel(o, static_cast<int>(p->fine_col) - from_col,
                                       static_cast<int>(p->fine_row) - from_row,
                                       car);
                if (o.target_id != 0) return ct + dest_travel();
            }
            OrderArea work = tour_blocks(o, true, env);
            int bx = from_col / 5, by = from_row / 5;
            int acc = 0;
            const int per = ct + (k == 0x12 ? 260 : 240);
            // Every set cell of the block counts (0x567EFB-0x567F41), for every gang alike. A listed
            // order holds one cell per building (0x49C890, World::reduce_booked_area), so that is
            // one visit per shop however many cells it covers.
            while (work.count() > 0) {
                if (!tour_step(work, bx, by, car, acc)) break;
                int cells = 0;
                for (int i = 0; i < 5; ++i)
                    for (int j = 0; j < 5; ++j)
                        if (cell_set(o, bx * 5 + i, by * 5 + j)) ++cells;
                acc += cells * per + 200;
            }
            return acc;
        }
        case 0x11: {   // BribePerson: travel to the target's position
            if (const Entity* p = person_target(o, env))
                return ct + travel(o, static_cast<int>(p->fine_col) - from_col,
                                   static_cast<int>(p->fine_row) - from_row, car);
            return ct + dest_travel();
        }
        case 0x08: case 0x0A: case 0x15: case 0x19: case 0x1B: case 0x1C:
        case 0x1F:
            return ct + dest_travel();
        default:   // the crime time alone
            return ct;
    }
}

void collect_tour_fill(Order& o, OrderArea& work, int from_col, int from_row,
                       const OrderTimeEnv& env) {
    int x = from_col, y = from_row;
    while (work.count() > 0) {
        OrderArea left = work;
        int acc = 0;
        if (!tour_step(left, x, y, false, acc)) break;
        o.area.set(x, y);
        if (order_time_cost(o, from_col, from_row, false, env) > env.week()) {
            o.area.clear_bit(x, y);
            break;
        }
        work.clear_bit(x, y);
    }
    int cx = 0, cy = 0;
    if (area_centre(o.area, cx, cy)) {
        o.dest_col = static_cast<std::uint16_t>(5 * cx + 2);
        o.dest_row = static_cast<std::uint16_t>(5 * cy + 2);
    }
}

namespace {

// 0x493D40's own test (its switch @0x493E53).
bool splits_over_crew(const Order& o) {
    switch (o.kind) {
        case OrderKind::Recruit: case OrderKind::IntimidatePerson:
            if (o.target_index1 != 0) return false;
            break;
        case OrderKind::CollectProtection: case OrderKind::Explore:
        case OrderKind::ExtortBusiness:
            break;
        default:
            return false;
    }
    return o.crew != 1 && o.area.count() > 0;
}

// 0x494270: one route out of `left`, `cells` of them still set. The walk starts at the team's fine
// cell whatever the area's own grid (@0x4942DF), 40 x 32 blocks included.
void fill_route(Order& route, OrderArea& left, int& cells, const TeamStart& start, bool car,
                const OrderTimeEnv& env) {
    int x = start.col, y = start.row;
    for (bool first = true; cells > 0; first = false) {
        if (!take_nearest(left, x, y)) {
            cells = 0;
            return;
        }
        route.area.set(x, y);
        if (order_time_cost(route, start.col, start.row, car, env) > env.week()) {
            if (first) {   // @0x494371: it stays in the route, the only cell
                --cells;
            } else {       // @0x494349: it goes back for the next route
                route.area.clear_bit(x, y);
                left.set(x, y);
            }
            return;
        }
        --cells;
    }
}

}  // namespace

TeamStart team_start(const GroupTimeTeam& team, const std::vector<const Order*>& recs,
                     const OrderTimeEnv& env) {
    const Pos p = team_start_pos(team, recs, env);
    return TeamStart{p.col, p.row, p.sx, p.sy};
}

TeamStart group_start(const GroupTimeTeam& team, const std::vector<const Order*>& recs,
                      const OrderTimeEnv& env) {
    const Pos p = group_start_pos(team, recs, env);
    return TeamStart{p.col, p.row, p.sx, p.sy};
}

std::vector<std::size_t> TeamList::walk() const {
    std::vector<std::size_t> out;
    out.reserve(orders.size());
    for (std::size_t i = routes_from; i-- > 0;) out.push_back(i);
    for (std::size_t i = routes_from; i < orders.size(); ++i) out.push_back(i);
    return out;
}

namespace {

// The team's orders as 0x4917D0 walks them, the newest first (0x493D10: +0x68 descending).
struct SortedOrders {
    std::vector<std::size_t> at;      // places in team.orders
    std::vector<const Order*> recs;   // the same orders
    SortedOrders(const GroupTimeTeam& team, const OrderTimeEnv& env) : at(team.orders.size()) {
        for (std::size_t i = 0; i < at.size(); ++i) at[i] = i;
        retail_list_sort(at, [](std::size_t p, std::size_t e) {
            return e > p ? 1 : e < p ? -1 : 0;
        }, env.rng);
        for (const std::size_t i : at) recs.push_back(team.orders[i]);
    }
};

// 0x493D40 over the team's orders, from one start.
TeamList list_from(const GroupTimeTeam& team, const std::vector<std::size_t>& sorted,
                   const TeamStart& start, const OrderTimeEnv& env) {
    TeamList out;
    out.start = start;
    for (std::size_t i = 0; i < team.orders.size(); ++i) {
        if (splits_over_crew(*team.orders[i])) continue;
        out.orders.push_back(team.orders[i]);
        out.source.push_back(i);
    }
    out.routes_from = out.orders.size();
    for (const std::size_t i : sorted) {
        const Order& o = *team.orders[i];
        if (!splits_over_crew(o)) continue;
        OrderArea left = o.area;
        int cells = left.count();
        const std::size_t first = out.routes.size();
        while (cells > 0) {
            Order r = o;
            r.area.clear_all();
            fill_route(r, left, cells, out.start, team.car, env);
            out.routes.push_back(std::move(r));
            // One route more than there are men is enough for the -2: the rest is not made.
            if (out.routes.size() - first > o.crew) break;
        }
        const std::size_t n = out.routes.size() - first;
        for (std::size_t j = 0; j < n; ++j) {
            Order& r = out.routes[first + j];
            r.crew = static_cast<std::uint8_t>(o.crew / n + (j < o.crew % n ? 1 : 0));
            out.orders.push_back(&r);
            out.source.push_back(i);
        }
    }
    return out;
}

// For time and people only. Money, guns and dynamite are the same from every base and have
// refusals of their own; without them booking and the start of the week ask the same question.
GroupTimeTeam time_and_people(const GroupTimeTeam& team) {
    GroupTimeTeam t = team;
    t.cash = 1LL << 60;
    t.others_money = 0;
    t.ai_gang = true;   // no guns test
    t.bombs = 1 << 20;
    t.commit = false;
    return t;
}

bool short_of_time_or_people(int r) {
    return r == kRefusalNotEnoughTime || r == kRefusalNotEnoughPeople;
}

// `list` made again from the first other base where it fits the week; false when there is none.
// `no_time`: seen from one of those, a place is farther than a week however many people there are.
bool fit_from_another_base(const GroupTimeTeam& team, const SortedOrders& sorted,
                           const OrderTimeEnv& still, TeamList& list, bool& no_time) {
    const GroupTimeTeam ask = time_and_people(team);
    Pos taken;
    taken.col = list.start.col;
    taken.row = list.start.row;
    for (const Pos& b : other_bases(team, taken, sorted.recs, still)) {
        TeamList other = list_from(team, sorted.at, TeamStart{b.col, b.row, b.sx, b.sy}, still);
        const int r = group_time_check(ask, other, still, nullptr);
        if (r == kRefusalNotEnoughTime)
            for (const Order* o : other.orders) {
                const int t = order_time_cost(*o, b.col, b.row, team.car, still);
                if (t < 0 || t > still.week()) no_time = true;
            }
        if (r < 0) continue;
        list = std::move(other);
        return true;
    }
    return false;
}

}  // namespace

TeamList team_list(const GroupTimeTeam& team, const OrderTimeEnv& env) {
    const SortedOrders sorted(team, env);
    TeamList out = list_from(team, sorted.at, team_start(team, sorted.recs, env), env);
    if (!tries_every_base(team, env)) return out;
    const OrderTimeEnv still = env.without_draws();
    bool no_time = false;
    if (short_of_time_or_people(group_time_check(time_and_people(team), out, still, nullptr)))
        fit_from_another_base(team, sorted, still, out, no_time);
    return out;
}

int group_time_check(const GroupTimeTeam& team, const OrderTimeEnv& env) {
    const SortedOrders sorted(team, env);
    TeamList list = list_from(team, sorted.at, team_start(team, sorted.recs, env), env);
    const int r = group_time_check(team, list, env, nullptr);
    if (!short_of_time_or_people(r) || !tries_every_base(team, env)) return r;
    const OrderTimeEnv still = env.without_draws();
    bool no_time = false;
    if (fit_from_another_base(team, sorted, still, list, no_time))
        return group_time_check(team, list, still, nullptr);
    // From the one base the people are short, from the other the way is too long: more people would not
    // help, and the player is told so. The rivals keep the original's answer (at -2 they give the team a car).
    return no_time && !team.ai_gang ? kRefusalNotEnoughTime : r;
}

int order_distance_from(const Order& o, int col, int row, const OrderTimeEnv& env) {
    const Pos loc = order_location(o, env);
    if (!loc.valid()) return 0;
    Pos from;
    from.col = col;
    from.row = row;
    return pos_dist(from, loc);
}

bool order_place(const Order& o, const OrderTimeEnv& env, int& col, int& row) {
    switch (static_cast<int>(o.kind)) {
        case 0x03: case 0x04: case 0x05: case 0x0A: case 0x0B: case 0x16: case 0x1D: case 0x1E:
            return false;
        default: break;
    }
    const Pos loc = order_location(o, env);
    if (!loc.valid()) return false;
    col = loc.col;
    row = loc.row;
    return true;
}

int group_time_check(const GroupTimeTeam& team, const TeamList& list, const OrderTimeEnv& env,
                     std::vector<GroupTimePlacement>* placed) {
    if (placed) placed->assign(list.orders.size(), GroupTimePlacement{});
    long long money = team.others_money;
    // Team +0x19C is the count this run leaves (0x4917D0 L157 zeroes it, case 0x19
    // ++ and, on the -6 refusal, -- before the return), kept on every return path.
    int bombs_used = 0;
    struct BombCountStamp {
        const GroupTimeTeam& t;
        const int& n;
        ~BombCountStamp() { t.bombs_counted = n; }
    } bomb_count_stamp{team, bombs_used};
    int whole_week_crew = 0;
    std::vector<Binned> recs(list.orders.size());
    for (std::size_t i = 0; i < recs.size(); ++i) {
        recs[i].o = list.orders[i];
        recs[i].seq = static_cast<int>(i);
        recs[i].src = list.source[i];
    }
    std::vector<Binned*> sorted;
    for (const std::size_t i : list.walk()) sorted.push_back(&recs[i]);
    // L196: 0x499820 over the sorted list gave team +0x250, the pass-1 start.
    Pos start1;
    start1.col = list.start.col;
    start1.row = list.start.row;
    start1.sx = list.start.sub_x;
    start1.sy = list.start.sub_y;
    Pos left = start1;   // team +0x250 as this run leaves it (stamped on every return)
    struct LeftStamp {
        const GroupTimeTeam& t;
        const Pos& p;
        const Pos& p1;
        ~LeftStamp() {
            t.left_set = true;
            t.left_col = p.col;
            t.left_row = p.row;
            t.left_sub_x = p.sx;
            t.left_sub_y = p.sy;
            t.pass1_col = p1.col;
            t.pass1_row = p1.row;
        }
    } left_stamp{team, left, start1};
    // The four bin lists (@0x491B41, packed in this order).
    std::vector<Binned*> bins[4];
    // The +0x58 records, in pass-1 order (LABEL_33 appends them as it walks).
    std::vector<Binned*> pref;
    const auto assignee_of = [&](const Binned* b) -> std::uint32_t {
        return b->src < team.assignees.size() ? team.assignees[b->src] : 0u;
    };
    for (Binned* b : sorted) {
        const Order& o = *b->o;
        if (o.crew == 0) return kRefusalNotEnoughPeople;   // @0x491CF1
        switch (o.kind) {
            case OrderKind::BuyPremises: case OrderKind::DeliverMoney:
            case OrderKind::SetUpBusiness: case OrderKind::BribePerson:
                money += o.money;
                if (team.cash < money) return kRefusalNotEnoughMoney;   // -7
                break;
            case OrderKind::Ambush: case OrderKind::KillPerson:
                if (!team.ai_gang && static_cast<int>(o.crew) > team.guns)
                    return kRefusalNotEnoughGuns;   // -12
                break;
            case OrderKind::BombBusiness:
                ++bombs_used;   // team +0x19C
                if (team.bombs < bombs_used) {
                    --bombs_used;   // L325: --(+0x19C) before LABEL_110 -> -6
                    return kRefusalNotEnoughBombs;   // -6
                }
                break;
            default:
                break;
        }
        if (o.kind == OrderKind::AdjustProtection) continue;
        if (assignee_of(b) != 0) {   // LABEL_33
            pref.push_back(b);
            continue;
        }
        const int t = order_time_cost(o, start1.col, start1.row, team.car, env);
        if (t < 0) return t;
        if (t > env.week()) return kRefusalNotEnoughTime;   // @0x492160
        if (t == env.week()) {
            whole_week_crew += o.crew;
            continue;
        }
        const bool b2 = (o.flags & kOrderAreaSmall) != 0;     // +0x0C bit 2
        const bool b8 = (o.flags & kOrderNoDistract) != 0;    // +0x0C bit 8
        bins[b2 ? (b8 ? 1 : 0) : (b8 ? 3 : 2)].push_back(b);
    }
    // Pass 2. L560: the +0x58 records are sorted by the assignee's
    // +0x40 id with 0x4A1FB0 (0x4939D0; it draws the LCG like every list sort). A new assignee
    // opens a group (his person must be on the team, 0x407054, else -4 @0x4924AE); closing a
    // group runs 0x499820 over its records for the group's own start (L580 / L715) and puts
    // team +0x250 back to the pass-1 start. Then each group's records are priced from that start.
    retail_list_sort(pref, [&](const Binned* p, const Binned* e) {
        return cmp_assignee_id(env, team, p, e);
    }, env.rng);
    struct Group {
        std::uint32_t who = 0;
        std::vector<const Order*> recs;
        Pos start;
    };
    std::vector<Group> groups;
    for (const Binned* b : pref) {
        const std::uint32_t who = assignee_of(b);
        if (groups.empty() || groups.back().who != who) {
            if (std::find(team.members.begin(), team.members.end(), who) == team.members.end())
                return kRefusalNotOnTeam;   // @0x4924AE
            groups.push_back(Group{who, {}, {}});
        }
        groups.back().recs.push_back(b->o);
    }
    int group_crew = 0;
    for (Group& gr : groups) {
        gr.start = group_start_pos(team, gr.recs, env);
        int most = 0;
        for (const Order* o : gr.recs) most = std::max<int>(most, o->crew);
        group_crew += most;
    }
    for (const Group& gr : groups) {
        left = gr.start;   // team +0x250 := the group's start before its sum
        int sum = 0;
        for (const Order* o : gr.recs) {
            sum += order_time_cost(*o, gr.start.col, gr.start.row, team.car, env);
            if (sum > env.week()) return kRefusalNotEnoughTime;   // @0x4926EE
        }
    }
    // Nothing restores +0x250 after the sum loop, so 0x4917D0's packer starts at the last
    // group's start (the pass-1 start with no group). 0x48FF60 has no sum loop and resets
    // +0x250 after every group: its packer starts at the pass-1 start.
    if (team.commit) left = start1;
    // pass 3 (@0x4925B6): team+0x1AC - Σwhole-week crew - Σgroup crew + 1.
    const int free = team.people - whole_week_crew - group_crew + 1;
    if (free < 0) return kRefusalNotEnoughPeople;
    Packer pk{team, env};
    pk.placement = placed;
    pk.free = free;
    pk.team_pos = left;
    pk.cell.assign(static_cast<std::size_t>(free),
                   std::vector<const Binned*>(kGroupTimeSlots, nullptr));
    pk.row_pos.assign(static_cast<std::size_t>(free), Pos{});
    for (auto& bin : bins) {
        const int r = pk.pack(bin);
        left = pk.team_pos;   // the packer writes team +0x250 as it starts each order
        if (r < 0) return r;
    }
    // the used share of the team's person-time.
    long long used = static_cast<long long>(kGroupTimeSlots) * (whole_week_crew + group_crew);
    for (const auto& row : pk.cell)
        for (const Binned* c : row)
            if (c) ++used;
    const long long total = static_cast<long long>(kGroupTimeSlots) * (team.people + 1);
    return static_cast<int>(used * env.week() / total);
}

void trim_area_nearest(OrderArea& a, int n, int x, int y) {
    if (n <= 0) {
        for (std::uint8_t& b : a.bits) b = 0;
        return;
    }
    int remove = a.count() - n;
    if (remove <= 0) return;
    // 0x4131B0: the set bits' bounding box.
    int x0 = a.w, y0 = a.h, x1 = -1, y1 = -1;
    selected_cells(a, [&](int xx, int yy) {
        if (xx < x0) x0 = xx;
        if (xx > x1) x1 = xx;
        if (yy < y0) y0 = yy;
        if (yy > y1) y1 = yy;
    });
    const auto clear_bit = [&](int xx, int yy) {
        const std::size_t i = static_cast<std::size_t>(yy) * a.w + static_cast<std::size_t>(xx);
        a.bits[i >> 3] = static_cast<std::uint8_t>(a.bits[i >> 3] & ~(0x80u >> (i & 7)));
    };
    const auto row_has = [&](int yy) {
        for (int xx = x0; xx <= x1; ++xx) if (a.test(xx, yy)) return true;
        return false;
    };
    const auto col_has = [&](int xx) {
        for (int yy = y0; yy <= y1; ++yy) if (a.test(xx, yy)) return true;
        return false;
    };
    while (remove > 0) {
        bool done = false;
        for (int guard = 0; !done && guard < 4 * (a.w + a.h); ++guard) {
            const int d[4] = {std::abs(y0 - y), std::abs(y1 - y), std::abs(x0 - x),
                              std::abs(x1 - x)};
            int best = 0, edge = 0;
            for (int i = 0; i < 4; ++i)
                if (best < d[i]) { best = d[i]; edge = i; }
            if (edge < 2) {   // a row edge: scan x0..x1
                const int yy = edge == 0 ? y0 : y1;
                for (int xx = x0; xx <= x1 && !done; ++xx)
                    if (a.test(xx, yy)) { clear_bit(xx, yy); done = true; }
                if (done) {   // shrink that edge while it is empty
                    if (edge == 0) { while (y0 <= y1 && !row_has(y0)) ++y0; }
                    else { while (y1 >= y0 && !row_has(y1)) --y1; }
                } else if (edge == 0) ++y0; else --y1;
            } else {          // a column edge: scan y0..y1
                const int xx = edge == 2 ? x0 : x1;
                for (int yy = y0; yy <= y1 && !done; ++yy)
                    if (a.test(xx, yy)) { clear_bit(xx, yy); done = true; }
                if (done) {
                    if (edge == 2) { while (x0 <= x1 && !col_has(x0)) ++x0; }
                    else { while (x1 >= x0 && !col_has(x1)) --x1; }
                } else if (edge == 2) ++x0; else --x1;
            }
        }
        if (!done) return;
        --remove;
    }
}

int only_this_much(GroupTimeTeam& team, Order* order, const OrderTimeEnv& env) {
    switch (order->kind) {
        case OrderKind::CollectProtection: case OrderKind::Explore:
        case OrderKind::Recruit: case OrderKind::ExtortBusiness:
        case OrderKind::IntimidatePerson:
            break;
        default:
            return -1;   // @0x492F0D
    }
    // ORDER-02: a single building has nothing nearer in it, and its block's bitmap is no cell set.
    if (order->area.empty() && (order->kind == OrderKind::ExtortBusiness ||
                                ((order->kind == OrderKind::Recruit || order->kind == OrderKind::IntimidatePerson) &&
                                 order->target_index1 == 0 && order->target_id == 0)))
        return kRefusalNotEnoughPeople;
    const bool cell_mode = order->area.w >= 200;   // 0x412620 == 200: a cell set, not a block set
    const OrderArea original = order->area.empty() ? tour_blocks(*order, false, env)
                                                   : order->area;
    const OrderArea blocks = cell_mode ? blocks_of(original) : original;
    // team +0x250 / 5, read once before the trials (@0x492F7E / @0x4930C0): what the refused run
    // left behind.
    const int bx = (team.left_set ? team.left_col : team.from_col) / 5;
    const int by = (team.left_set ? team.left_row : team.from_row) / 5;
    // One trial: the n nearest blocks (0x413A50, from the full set each
    // time), re-masked onto the cells in cell mode (0x402D06).
    const auto apply = [&](int n) {
        OrderArea t = blocks;
        trim_area_nearest(t, n, bx, by);
        if (cell_mode) {
            OrderArea c = original;
            selected_cells(original, [&](int xx, int yy) {
                if (!t.test(xx / 5, yy / 5)) c.clear_bit(xx, yy);
            });
            order->area = c;
        } else {
            order->area = t;
        }
        return group_time_check(team, env);
    };
    int lo = 0, hi = blocks.count();
    int mid = hi >> 1;
    int r = -1;
    if (mid == 0) {
        r = apply(1);
    } else {
        while (mid != hi && mid != lo) {
            if (apply(mid) >= 0) lo = mid; else hi = mid;
            mid = (hi + lo) >> 1;
        }
        if (mid == 0) {
            r = apply(1);
        } else {
            r = -1;
            while (r < 0 && mid > 0) r = apply(mid--);
        }
    }
    if (r < 0) {
        order->area = original;
        return kRefusalNotEnoughPeople;   // -2 @0x4931D6
    }
    return kRefusalOnlyThisMuch;          // -10 @0x4931AE
}

}  // namespace goc::core
