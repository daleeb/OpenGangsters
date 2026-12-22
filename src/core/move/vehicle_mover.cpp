// S3a: see vehicle_mover.h. Every routine below is a line-for-line transcription of the
// retail function named on it (<bucket>/<addr>.txt; copies of the
// pseudocode relied on are *.txt).
#include "core/move/vehicle_mover.h"

#include "core/move/vertex_queue.h"

#include <cstdio>
#include <cstdlib>

namespace goc::core {

bool& mover_spin_fatal() {
    static bool fatal = false;
    return fatal;
}

namespace {

// See kMoverPassCap (vehicle_mover.h). True when `passes` has hit the cap (the caller ends its loop).
bool mover_spin_hit(int& passes, const char* where, const VehicleMoverState& m, const MoverXPos& p) {
    if (++passes < kMoverPassCap) return false;
    const MoverNode* h = m.nodes.empty() ? nullptr : &m.nodes.front();
    std::fprintf(stderr,
                 "MOVER SPIN in %s: %d passes; state %d nodes %zu pos (%d,%d,%d,%d) head kind %d (%d,%d,%d,%d) "
                 "d (%d,%d) errand %d/%d flags54 %08X flags60 %08X flags158 %08X\n",
                 where, passes, static_cast<int>(m.state), m.nodes.size(), p.col, p.row, p.sx, p.sy,
                 h ? static_cast<int>(h->kind) : -1, h ? static_cast<int>(h->pos.col) : -1,
                 h ? static_cast<int>(h->pos.row) : -1, h ? static_cast<int>(h->pos.sx) : -1,
                 h ? static_cast<int>(h->pos.sy) : -1, h ? static_cast<int>(h->dx) : 0, h ? static_cast<int>(h->dy) : 0,
                 static_cast<int>(m.errand_present), static_cast<int>(m.errand_tag),
                 static_cast<unsigned>(m.flags54), static_cast<unsigned>(m.flags60), static_cast<unsigned>(m.flags158));
    std::fflush(stderr);
    if (mover_spin_fatal()) std::abort();
    return true;
}

// Field aliases of the vector words +0x64 .. +0x7C (0x613680 writes them).
constexpr std::size_t kRatioX = 0;    // +0x64
constexpr std::size_t kRatioY = 1;    // +0x68
constexpr std::size_t kSignX = 2;     // +0x6C
constexpr std::size_t kSignY = 3;     // +0x70
constexpr std::size_t kCarry = 4;     // +0x74
constexpr std::size_t kMinorSign = 5; // +0x78
constexpr std::size_t kRemain = 6;    // +0x7C

constexpr std::uint32_t kScriptRunning = 2;   // +0x54 bit 1

// HIWORD / LOWORD of the 32-bit product (retail multiplies in 32 bits).
inline std::uint16_t hiword(std::int32_t v) { return static_cast<std::uint16_t>(static_cast<std::uint32_t>(v) >> 16); }
inline std::uint16_t loword(std::int32_t v) { return static_cast<std::uint16_t>(static_cast<std::uint32_t>(v)); }
inline void add16(std::int16_t& w, int d) { w = static_cast<std::int16_t>(w + d); }

// The heading mod N loops of 0x6137D0 / 0x6138A0 / 0x613DC0 op 7: add, then wrap by N.
std::uint8_t wrap_heading(int i, int n) {
    if (n <= 0) return static_cast<std::uint8_t>(i);   // N = 0 never occurs in a type record
    while (i < 0) i += n;
    while (i >= n) i -= n;
    return static_cast<std::uint8_t>(i);
}

const data::VehicleScriptStep* script_step(const MoverCtx& c, std::uint16_t id, std::uint16_t step) {
    const data::VehicleScript* s = c.scripts ? c.scripts->script(id) : nullptr;
    if (!s || step >= s->steps.size()) return nullptr;
    return &s->steps[step];
}

std::size_t script_steps(const MoverCtx& c, std::uint16_t id) {
    const data::VehicleScript* s = c.scripts ? c.scripts->script(id) : nullptr;
    return s ? s->steps.size() : 0;
}

// 0x613350 (twice): after the pop, a next kind-0 node asking to park (+9 bit 0) gets +9
// bit 1 set unless the lookahead cell +0x98 (a type-0 cell, vt+0x20 == 0) is placed-and-unclaimed
// (+0x2C bit 7 set and no nibble bits 0-3), when bit 1 is cleared.
void refresh_park_request(VehicleMoverState& m, const MoverCtx& c) {
    if (m.nodes.empty()) return;
    MoverNode& n = m.nodes.front();
    if (n.kind != 0) return;
    std::uint8_t b9 = static_cast<std::uint8_t>(n.word8 >> 8);
    if ((b9 & 1) == 0) return;
    if (!c.next_cell || c.next_cell_type != 0) return;
    const std::uint32_t w = c.next_cell_claims;
    if ((w & 0x80u) == 0 || (w & 0xFu) != 0)
        b9 = static_cast<std::uint8_t>(b9 | 2);
    else
        b9 = static_cast<std::uint8_t>(b9 & 0xFD);
    n.word8 = static_cast<std::uint16_t>((n.word8 & 0x00FFu) | (static_cast<std::uint16_t>(b9) << 8));
}

}  // namespace

// 0x609A90 (thunk 0x405024): words = col, row, (s8) sub_x, (s8) sub_y.
MoverXPos mover_widen(const MoverPos6& p) {
    return MoverXPos{static_cast<std::int16_t>(p.col), static_cast<std::int16_t>(p.row), p.sx, p.sy};
}

// 0x606390 (thunk 0x408BA2): col, row words; the low bytes of the sub words.
MoverPos6 mover_narrow(const MoverXPos& p) {
    return MoverPos6{static_cast<std::uint16_t>(p.col), static_cast<std::uint16_t>(p.row),
                     static_cast<std::int8_t>(p.sx), static_cast<std::int8_t>(p.sy)};
}

// 0x6099E0 (thunk 0x406B4F).
MoverXPos mover_unset_xpos() { return MoverXPos{-1, -1, 48, 48}; }

// 0x609A00 (thunk 0x408D69): a sub outside 0..95 (unsigned test) re-bases through col + 200.
void mover_normalise(MoverXPos& p) {
    if (static_cast<std::uint16_t>(p.sx) >= 0x60u) {
        const int v = 96 * (p.col + 200) + p.sx;
        p.col = static_cast<std::int16_t>(static_cast<std::int16_t>(v / 96) - 200);
        p.sx = static_cast<std::int16_t>(v % 96);
    }
    if (static_cast<std::uint16_t>(p.sy) >= 0x60u) {
        const int v = 96 * (p.row + 200) + p.sy;
        p.row = static_cast<std::int16_t>(static_cast<std::int16_t>(v / 96) - 200);
        p.sy = static_cast<std::int16_t>(v % 96);
    }
}

// 0x613680 (thunk 0x4085F8).
void mover_build_vector(VehicleMoverState& m, const data::TrafficTypeRecord& t) {
    const auto& tan = data::vehicle_tan16();
    const int v2 = static_cast<int>(m.heading) << t.b[7];
    int v3 = 1;                                            // the x sign
    if (v2 == 0 || v2 >= 128) v3 = (v2 <= 128 ? 1 : 0) - 1;
    int v5;                                                // the y sign
    if (v2 > 64 && v2 < 192) v5 = 1;
    else if (v2 < 64 || v2 > 192) v5 = -1;
    else v5 = 0;
    if ((v2 < 32 || v2 >= 96) && (v2 < 160 || v2 >= 224)) {
        m.vec[kRatioY] = 0x10000;
        const int idx = (v2 < 32 || (v2 < 224 && v2 >= 128)) ? (v2 & 0x1F) : 32 - (v2 & 0x1F);
        m.vec[kRatioX] = tan[static_cast<std::size_t>(idx)];
    } else {
        m.vec[kRatioX] = 0x10000;
        int idx;
        if (v2 >= 96) idx = v2 >= 192 ? (v2 & 0x1F) : 32 - (v2 & 0x1F);
        else if (v2 >= 64) idx = v2 & 0x1F;
        else idx = 32 - (v2 & 0x1F);
        m.vec[kRatioY] = tan[static_cast<std::size_t>(idx)];
    }
    const std::int32_t ry = m.vec[kRatioY], rx = m.vec[kRatioX];
    m.vec[kSignX] = v3;
    m.vec[kSignY] = v5;
    m.vec[kMinorSign] = v5;
    m.vec[kCarry] = 0;
    if (ry > rx) m.vec[kMinorSign] = v3;
    m.rate = ry == rx ? static_cast<std::uint8_t>((2 * m.speed + 2) / 3) : m.speed;
}

// 0x613DC0 (thunk 0x408049): run the current step's sub-steps from +0x5C while their trigger is
// >= the remaining length `remaining`.
void mover_run_substeps(VehicleMoverState& m, const MoverCtx& c, int remaining) {
    const data::VehicleScriptStep* st = script_step(c, m.script_id, m.script_step);
    if (!st || !c.type) return;
    const int n = mover_heading_count(*c.type);
    const std::size_t count = st->subs.size();
    while (m.script_sub < count) {
        const data::VehicleScriptSub& s = st->subs[m.script_sub];
        if (static_cast<int>(s.trigger) < remaining) break;
        switch (s.op) {
        case 0:   // set the speed (+0x49) and the rate (2/3 on a diagonal)
            m.speed = s.arg;
            m.rate = m.vec[kRatioX] == m.vec[kRatioY] ? static_cast<std::uint8_t>((2 * s.arg + 2) / 3) : s.arg;
            break;
        case 1: {   // add to the speed, clamped 1..5
            const std::uint8_t v = static_cast<std::uint8_t>(m.speed + s.arg);
            m.speed = v == 0 ? 1 : (v > 5 ? 5 : v);
            m.rate = m.vec[kRatioX] == m.vec[kRatioY] ? static_cast<std::uint8_t>((2 * m.speed + 2) / 3) : m.speed;
            break;
        }
        case 2:   // set the facing bias +0x4B
            m.bias = s.arg;
            break;
        case 3: {   // add to the bias, mod N (signed bytes)
            std::int8_t b = static_cast<std::int8_t>(static_cast<std::int8_t>(m.bias) + static_cast<std::int8_t>(s.arg));
            if (b < 0) {
                bool neg;
                do {
                    neg = static_cast<std::int8_t>(n + b) < 0;
                    b = static_cast<std::int8_t>(b + n);
                } while (neg);
            }
            while (b >= n) b = static_cast<std::int8_t>(b - n);
            m.bias = static_cast<std::uint8_t>(b);
            break;
        }
        case 5:   // the wait +0x5E
            m.wait = s.arg;
            break;
        case 7:   // turn the heading by the (unsigned) arg mod N, rebuild the vector
            m.heading = wrap_heading(static_cast<int>(m.heading) + s.arg, n);
            mover_build_vector(m, *c.type);
            break;
        default:
            break;
        }
        ++m.script_sub;
    }
}

// 0x613B60 (thunk 0x407A8B): advance along the current segment by `budget`. Returns 0 when the
// segment goes on, else the leftover (-1 for an exact finish; +0x7C = 0).
int mover_segment_step(VehicleMoverState& m, const MoverCtx& c, int budget, MoverXPos& p) {
    const std::int32_t remain = m.vec[kRemain];
    int ret;
    int d;
    if (budget < remain) {
        m.vec[kRemain] = remain - budget;
        d = budget;
        ret = 0;
    } else {
        ret = budget == remain ? -1 : budget - remain;
        d = remain;
    }
    const std::int32_t rx = m.vec[kRatioX];
    auto y_full = [&] {
        if (m.vec[kSignY] > 0) add16(p.sy, d);
        else add16(p.sy, -d);
    };
    if (rx == 0) {
        y_full();
    } else if (rx == 0x10000) {
        if (m.vec[kSignX] <= 0) add16(p.sx, -d);
        else add16(p.sx, d);
        const std::int32_t ry = m.vec[kRatioY];
        if (ry == 0) {
        } else if (ry != 0x10000) {   // y minor: HIWORD steps, the low word carried against 0x10000
            const std::int32_t prod = ry * d;
            if (m.vec[kSignY] <= 0) add16(p.sy, -hiword(prod));
            else add16(p.sy, hiword(prod));
            m.vec[kCarry] += loword(prod);
            while (m.vec[kCarry] >= 0x10000) {
                add16(p.sy, static_cast<std::int16_t>(m.vec[kMinorSign]));
                m.vec[kCarry] -= 0x10000;
            }
        } else {
            y_full();
        }
    } else {   // x minor: HIWORD steps, the low word carried against the y ratio
        const std::int32_t prod = rx * d;
        if (m.vec[kSignX] <= 0) add16(p.sx, -hiword(prod));
        else add16(p.sx, hiword(prod));
        m.vec[kCarry] += loword(prod);
        const std::int32_t ry = m.vec[kRatioY];
        if (ry <= m.vec[kCarry]) {
            do {
                add16(p.sx, static_cast<std::int16_t>(m.vec[kMinorSign]));
                m.vec[kCarry] -= ry;
            } while (m.vec[kCarry] >= ry);
        }
        y_full();
    }
    if (budget >= remain) m.vec[kRemain] = 0;
    mover_run_substeps(m, c, m.vec[kRemain]);
    mover_normalise(p);
    return ret;
}

// 0x6137D0 (thunk 0x40470F).
void mover_start_script(VehicleMoverState& m, const MoverCtx& c, std::uint16_t id) {
    if (!c.type) return;
    const std::uint32_t f54 = m.flags54;
    const int base = (f54 & 1u) ? c.type->b[5] : c.type->b[4];
    std::uint16_t v7 = id;
    if ((m.flags158 & 4u) != 0 && m.speed > base) {   // the fast turn becomes the skid
        if (id == 0) v7 = data::kScriptSkidRight1;
        else if (id == 1) v7 = data::kScriptSkidLeft1;
    }
    m.script_id = v7;
    m.script_step = 0;
    m.script_sub = 0;
    m.flags54 = f54 | kScriptRunning;
    m.bias = 0;
    const data::VehicleScriptStep* st = script_step(c, v7, 0);
    if (!st) return;   // not in retail: a script id past the manager or with no steps (never stock)
    m.vec[kRemain] = st->len;
    m.heading = wrap_heading(static_cast<int>(m.heading) + static_cast<std::int8_t>(st->turn),
                             mover_heading_count(*c.type));
    mover_build_vector(m, *c.type);
    mover_run_substeps(m, c, m.vec[kRemain]);
}

// 0x6138A0 (thunk 0x4043E0).
int mover_play_script(VehicleMoverState& m, const MoverCtx& c, int budget, MoverXPos& p, std::uint8_t scale) {
    if (m.nodes.empty()) {
        m.flags54 &= ~kScriptRunning;
        return 0;
    }
    if (m.wait != 0) {
        if (scale < m.wait) {
            m.wait = static_cast<std::uint8_t>(m.wait - scale);
            return 0;
        }
        m.wait = 0;
    }
    if (!c.type) return budget;
    const int n = mover_heading_count(*c.type);
    const std::size_t count = script_steps(c, m.script_id);
    if (m.script_step < count) {
        int passes = 0;
        while (budget > 0) {
            if (mover_spin_hit(passes, "0x6138A0", m, p)) return 0;
            const int r = mover_segment_step(m, c, budget, p);
            budget = r;
            if (r != 0) {
                if (r < 0) budget = 0;
                m.bias = 0;
                ++m.script_step;
                if (m.script_step >= count) break;
                m.script_sub = 0;
                const data::VehicleScriptStep* st = script_step(c, m.script_id, m.script_step);
                m.vec[kRemain] = st->len;
                m.heading = wrap_heading(static_cast<int>(m.heading) + static_cast<std::int8_t>(st->turn), n);
                mover_build_vector(m, *c.type);
                mover_run_substeps(m, c, m.vec[kRemain]);
            }
            if (m.script_step >= count) break;
        }
    }
    if (m.script_step != count) return budget;
    // The end: rate := speed, bias 0, script flag off, the kind-1 node popped, then the
    // cross sub from the next kind-0 node (+-12 with +0x158 bit 7) or snapped to the lane point.
    m.rate = m.speed;
    m.bias = 0;
    m.flags54 &= ~kScriptRunning;
    mover_pop_node(m);
    const bool wide = (m.flags158 & 0x80u) != 0;
    if (!m.nodes.empty()) {
        const MoverNode& nd = m.nodes.front();
        if (nd.kind != 0) return budget;
        if (nd.dx != 0) {
            const std::int16_t v = nd.pos.sy;
            p.sy = v;
            if (wide) p.sy = static_cast<std::int16_t>(v >= 48 ? v + 12 : v - 12);
            return budget;
        }
        const std::int16_t v = nd.pos.sx;
        p.sx = v;
        if (wide) p.sx = static_cast<std::int16_t>(v >= 48 ? v + 12 : v - 12);
        return budget;
    }
    if (m.heading == 0 || (n >> 1) == m.heading) {   // a north / south leg: the x lane point
        if (p.sx >= 48) p.sx = wide ? 84 : 72;
        else p.sx = wide ? 12 : 24;
    } else {
        if (p.sy >= 48) p.sy = wide ? 84 : 72;
        else p.sy = wide ? 12 : 24;
    }
    return budget;
}

// 0x613350 (thunk 0x404A34): drive along the head node's axis (x when node +10 != 0).
int mover_axis_step(VehicleMoverState& m, const MoverCtx& c, int budget, MoverXPos& p) {
    if (m.nodes.empty() || !c.type) return 0;
    const MoverNode nd = m.nodes.front();
    const int n = mover_heading_count(*c.type);
    const bool x_leg = nd.dx != 0;
    const int node_sub = x_leg ? nd.pos.sx : nd.pos.sy;
    const int node_cell = x_leg ? static_cast<std::int16_t>(nd.pos.col) : static_cast<std::int16_t>(nd.pos.row);
    const std::int16_t cur_sub = x_leg ? p.sx : p.sy;
    const int cur_cell = x_leg ? p.col : p.row;
    const std::int8_t dir = static_cast<std::int8_t>(x_leg ? nd.dx : nd.dy);
    const int raw = node_sub + 96 * (node_cell - cur_cell);
    int dist = raw - cur_sub;
    int adist = std::abs(dist);
    int sign = dist < 0 ? -1 : (raw != cur_sub ? 1 : 0);
    if (adist > budget && dir == sign) {
        if (x_leg) {
            if (dir <= 0) {
                p.sx = static_cast<std::int16_t>(cur_sub - budget);
                m.heading = static_cast<std::uint8_t>((3 * n) >> 2);
            } else {
                p.sx = static_cast<std::int16_t>(budget + cur_sub);
                m.heading = static_cast<std::uint8_t>(n >> 2);
            }
        } else {
            if (dir <= 0) {
                m.heading = 0;
                p.sy = static_cast<std::int16_t>(cur_sub - budget);
            } else {
                p.sy = static_cast<std::int16_t>(budget + cur_sub);
                m.heading = static_cast<std::uint8_t>(n >> 1);
            }
        }
        mover_normalise(p);
        return 0;
    }
    if (x_leg) m.heading = static_cast<std::uint8_t>(dir <= 0 ? (3 * n) >> 2 : n >> 2);
    else m.heading = static_cast<std::uint8_t>(dir <= 0 ? 0 : n >> 1);
    if (dir != sign) adist = 0;
    p = mover_widen(nd.pos);
    mover_pop_node(m);
    m.flags54 &= ~kScriptRunning;
    refresh_park_request(m, c);
    return adist == budget ? -1 : budget - adist;
}

// 0x618C50 -> 0x5F25B0 (unlink the head) + 0x5F2320 (back to the free pool).
bool mover_pop_node(VehicleMoverState& m) {
    if (m.nodes.empty()) return false;
    m.nodes.erase(m.nodes.begin());
    return true;
}

// 0x617490 (thunk 0x401596).
int mover_reach_edge(const VehicleMoverState& m, std::int8_t& sx, std::int8_t& sy, int& budget) {
    if (m.vec[kRatioX] == 0x10000) {
        if (m.vec[kSignX] <= 0) {
            if (sx <= budget) { budget -= sx; sx = 0; return 1; }
        } else {
            const int d = 95 - sx;
            if (d <= budget) { sx = 95; budget -= d; return 1; }
        }
    } else if (m.vec[kSignY] <= 0) {
        if (sy <= budget) { budget -= sy; sy = 0; return 1; }
    } else {
        const int d = 95 - sy;
        if (d <= budget) { sy = 95; budget -= d; return 1; }
    }
    return 0;
}

namespace {

// The shared body of 0x616F50 / 0x617540: `lo` / `hi` are the stop subs (0 / 95, or the gap).
int edge_test(const VehicleMoverState& m, std::int8_t& sx, std::int8_t& sy, int dist, int margin, int lo, int hi) {
    if (m.vec[kRatioX] == 0x10000) {
        if (m.vec[kSignX] > 0) {
            const int v = dist + sx;
            if (hi - margin < v) {
                if (hi >= v) return -1;
                sx = static_cast<std::int8_t>(hi);
                return 0;
            }
            return 1;
        }
        const int v = sx - dist;
        if (lo + margin <= v) return 1;
        if (lo <= v) return -1;
        sx = static_cast<std::int8_t>(lo);
        return 0;
    }
    const std::int32_t sgn = m.vec[kSignY];
    if (sgn == 0) return 1;
    if (sgn <= 0) {
        const int v = sy - dist;
        if (lo + margin <= v) return 1;
        if (lo <= v) return -1;
        sy = static_cast<std::int8_t>(lo);
        return 0;
    }
    const int v = dist + sy;
    if (hi - margin >= v) return 1;
    if (hi >= v) return -1;
    sy = static_cast<std::int8_t>(hi);
    return 0;
}

}  // namespace

// 0x616F50 (thunk 0x406FFF). The x-major test has no zero-sign arm: sign <= 0 runs the
// negative branch, as here.
int mover_edge_brake(const VehicleMoverState& m, std::int8_t& sx, std::int8_t& sy, int dist, int margin) {
    return edge_test(m, sx, sy, dist, margin, 0, 95);
}

// 0x617540 (thunk 0x403D3C): the edges held short by the per-car gap (+0x54 bits 3-6).
int mover_edge_stop_short(const VehicleMoverState& m, std::int8_t& sx, std::int8_t& sy, int dist, int margin) {
    const int gap = static_cast<int>((m.flags54 & 0x78u) >> 3);
    return edge_test(m, sx, sy, dist, margin, gap, 95 - gap);
}

// 0x6144D0's four tests, each `(w ^ (w + step)) & mask` folded in unless the counter is 15.
std::uint32_t mover_claim_bump_word(std::uint32_t w, std::uint32_t f) {
    if ((f & 4u) != 0 && ((w >> 8) & 0xFu) != 15u) w ^= (w ^ (w + 0x100u)) & 0xF00u;
    if ((f & 1u) != 0 && ((w >> 8) & 0xF0u) != 0xF0u) w ^= (w ^ (w + 0x1000u)) & 0xF000u;
    if ((f & 8u) != 0 && (w & 0xF00000u) != 0xF00000u) w ^= (w ^ (w + 0x100000u)) & 0xF00000u;
    if ((f & 2u) != 0 && (w & 0xF0000u) != 0xF0000u) w ^= (w ^ (w + 0x10000u)) & 0xF0000u;
    return w;
}

// 0x614400's four tests: the counter drops unless it is 0.
std::uint32_t mover_claim_drop_word(std::uint32_t w, std::uint32_t f) {
    if ((f & 4u) != 0 && (w & 0xF00u) != 0) w ^= (w ^ (w - 0x100u)) & 0xF00u;
    if ((f & 1u) != 0 && (w & 0xF000u) != 0) w ^= (w ^ (w - 0x1000u)) & 0xF000u;
    if ((f & 8u) != 0 && (w & 0xF00000u) != 0) w ^= (w ^ (w - 0x100000u)) & 0xF00000u;
    if ((f & 2u) != 0 && (w & 0xF0000u) != 0) w ^= (w ^ (w - 0x10000u)) & 0xF0000u;
    return w;
}

namespace {

template <typename F>
void for_lookahead(const VehicleMoverState& m, MoverCells& cells, F f) {
    std::size_t i = 0;
    do {
        if (i >= m.slots.size() || m.slots[i].x == 0xFF) break;
        if (std::uint32_t* w = cells.slot_claims(i)) *w = f(*w, m.slots[i].flags);
        ++i;
    } while (m.b144 > i);
}

// The lane-change arm of 0x614340 / 0x614040: a kind-1 head node playing CHANGE_TO_LEFT_LANE /
// CHANGE_TO_RIGHT_LANE (10 / 11) whose cross coordinate (row on an x leg, col on a y leg) is not
// the car's own resolves 0x402851(col, row); a type-0 cell there takes the complement nibble.
std::uint32_t* lane_change_cell(const VehicleMoverState& m, MoverCells& cells, int col, int row) {
    if (m.nodes.empty()) return nullptr;
    const MoverNode& n = m.nodes.front();
    if (n.kind != 1 || (n.word8 != 10 && n.word8 != 11)) return nullptr;
    if (n.dx != 0) {
        if (static_cast<std::int16_t>(n.pos.row) == row) return nullptr;
    } else if (static_cast<std::int16_t>(n.pos.col) == col) {
        return nullptr;
    }
    std::uint8_t type = 0xFF;
    std::uint32_t* w = cells.claims_at(col, row, type);
    return (w && type == 0) ? w : nullptr;
}

}  // namespace

void mover_claims_bump(const VehicleMoverState& m, MoverCells& cells) {
    for_lookahead(m, cells, mover_claim_bump_word);
}

void mover_claims_drop(const VehicleMoverState& m, MoverCells& cells) {
    for_lookahead(m, cells, mover_claim_drop_word);
}

void mover_claim_set(const VehicleMoverState& m, MoverCells& cells, int col, int row) {
    std::uint32_t* own = cells.slot_claims(0);   // +0x8C
    if (!own) return;
    const std::uint32_t f = m.slots[0].flags;   // +0x88
    *own |= f & 0xFu;
    if (std::uint32_t* w = lane_change_cell(m, cells, col, row)) *w |= ~f & 0xFu;
}

void mover_claim_clear(const VehicleMoverState& m, MoverCells& cells, int col, int row) {
    std::uint32_t* own = cells.slot_claims(0);
    if (!own) return;
    const std::uint32_t f = m.slots[0].flags & 0xFFu;
    *own &= ~f | 0xFFFFFFF0u;
    if (std::uint32_t* w = lane_change_cell(m, cells, col, row)) *w &= ~(~f & 0xFFu) | 0xFFFFFFF0u;
}

// 0x614100, branch for branch. `nsx` / `nsy` are the node's +6 / +7 (the low / high byte
// of its +6 word).
int mover_lookahead_mask(std::int8_t sx, std::int8_t sy, std::int8_t dx, std::int8_t dy, const MoverNode* node) {
    if (!node) {
        if (dx) return sy >= 48 ? 10 : 5;
        return sx >= 48 ? 6 : 9;
    }
    const std::int8_t nsx = node->pos.sx, nsy = node->pos.sy;
    const std::int8_t ndx = static_cast<std::int8_t>(node->dx), ndy = static_cast<std::int8_t>(node->dy);
    if (dx) {
        if (ndx) return nsy >= 48 ? 10 : 5;
        if (dx >= 0) {
            if (sy >= 48) return ndy <= 0 ? (nsx >= 48 ? 14 : 9) : (nsx >= 48 ? 10 : 8);
            if (ndy >= 0) return nsx >= 48 ? 7 : 9;
            return nsx >= 48 ? 5 : 1;
        }
        if (sy >= 48) return ndy <= 0 ? (nsx >= 48 ? 6 : 11) : (nsx >= 48 ? 2 : 10);
        if (ndy >= 0) return nsx >= 48 ? 6 : 13;
        return (nsx < 48 ? 1 : 0) + 4;
    }
    if (ndy) return nsx >= 48 ? 6 : 9;
    if (dy >= 0) {
        if (sx >= 48) return ndx <= 0 ? (nsy >= 48 ? 14 : 5) : (nsy >= 48 ? 6 : 4);
        if (ndx >= 0) return nsy >= 48 ? 11 : 5;
        return nsy >= 48 ? 9 : 1;
    }
    if (sx >= 48) return ndx <= 0 ? (nsy >= 48 ? 10 : 7) : (nsy >= 48 ? 2 : 6);
    if (ndx >= 0) return nsy >= 48 ? 10 : 13;
    return (nsy < 48 ? 1 : 0) + 8;
}

namespace {

// The walk state of 0x6145C0: v43[0] (dx high byte / dy low byte), v43[1] / v43[2] (col, row
// words), v44 (the sub bytes), v45 / v46 (the current node's Pos6).
struct LookWalk {
    std::int8_t dx = 0, dy = 0;
    std::int16_t col = 0, row = 0;
    std::int8_t sx = 0, sy = 0;
    std::int16_t ncol = 0, nrow = 0;
    std::int8_t nsx = 0, nsy = 0;
    bool at_node() const { return ncol == col && nrow == row; }
    void take_node(const MoverNode& n) {
        ncol = static_cast<std::int16_t>(n.pos.col);
        nrow = static_cast<std::int16_t>(n.pos.row);
        nsx = n.pos.sx;
        nsy = n.pos.sy;
    }
};

const MoverNode* nth_node(const VehicleMoverState& m, std::size_t i) {   // 0x5F25F0
    return i < m.nodes.size() ? &m.nodes[i] : nullptr;
}

// The turn class 0x6145C0 stores in a slot's bits 9-10: 0 straight or
// none, else 1 / 2 by the old and the new direction.
int turn_class(const LookWalk& w, const MoverNode& n) {
    const std::int8_t ndx = static_cast<std::int8_t>(n.dx), ndy = static_cast<std::int8_t>(n.dy);
    if (!w.dx) {
        if (ndy) return 0;
        if (w.dy > 0) return (ndx < 0 ? 1 : 0) + 1;
        return (ndx > 0 ? 1 : 0) + 1;
    }
    if (ndx) return 0;
    if (w.dx <= 0) return (ndy < 0 ? 1 : 0) + 1;
    return (ndy > 0 ? 1 : 0) + 1;
}

// The corner look of: a later kind-0 node turning off both axes whose cross
// coordinate the walk has not reached yet.
bool corner_ahead(const LookWalk& w, const MoverNode& n) {
    const std::int8_t ndx = static_cast<std::int8_t>(n.dx), ndy = static_cast<std::int8_t>(n.dy);
    return ndx != w.dx && ndy != w.dy &&
           ((w.dx && static_cast<std::int16_t>(n.pos.col) != w.ncol) ||
            (w.dy && static_cast<std::int16_t>(n.pos.row) != w.nrow));
}

void write_slot(VehicleMoverState& m, MoverWorld& w, std::size_t i, const LookWalk& k, int mask, int cls) {
    MoverSlot& s = m.slots[i];
    s.x = static_cast<std::uint8_t>(k.col);
    s.y = static_cast<std::uint8_t>(k.row);
    s.flags = (s.flags & ~0xFu) | (static_cast<std::uint32_t>(mask) & 0xFu);
    s.flags = (s.flags & ~0x600u) | ((static_cast<std::uint32_t>(cls) << 9) & 0x600u);
    std::uint8_t type = 0xFF;
    std::uint32_t word30 = 0;
    std::uint32_t* claims = w.cell_claims(k.col, k.row, type, word30);
    if (claims && type == 0 && (*claims & 0x10u) != 0) {   // a gated junction cell
        const int vt = w.vertex_type((word30 & 0xFFE0u) >> 5);
        if (vt >= 0 && vt <= 6 && m.b144 < 9) m.b144 = 9;
    }
}

void clear_slot(MoverSlot& s) {
    s.x = 0xFF;
    s.y = 0xFF;
    s.flags &= ~0xFu;
}

}  // namespace

// 0x6145C0, line by line.
int mover_build_lookahead(VehicleMoverState& m, MoverWorld& w, int col, int row, std::int8_t sx, std::int8_t sy) {
    std::size_t v48 = 0;
    // v52: the old own cell (+0x8C, slot 0's) was a gated junction cell and the car is queued.
    const std::uint32_t* old_own = m.slots[0].x != 0xFF ? w.slot_claims(0) : nullptr;
    const bool v52 = old_own && (*old_own & 0x10u) != 0 && (m.flags140 & 0x40u) != 0;
    mover_claims_drop(m, w);   // 0x407CF7 -> 0x614400 over the old lookahead
    m.b144 = 5;
    LookWalk k;
    k.col = static_cast<std::int16_t>(col);
    k.row = static_cast<std::int16_t>(row);
    k.sx = sx;
    k.sy = sy;
    const MoverNode* v4 = nth_node(m, 0);
    if (v4) {
        if (v4->kind == 1 && (v4->word8 == 10 || v4->word8 == 11)) {   // a lane change: its cross line
            if (v4->dx) {
                k.row = static_cast<std::int16_t>(v4->pos.row);
                k.sy = v4->pos.sy;
            } else {
                k.col = static_cast<std::int16_t>(v4->pos.col);
                k.sx = v4->pos.sx;
            }
        }
        do {
            if (v4->kind == 0) break;
            v4 = nth_node(m, ++v48);
        } while (v4);
    }
    std::size_t v47 = 0;
    if (!v4) {
        for (auto& s : m.slots) clear_slot(s);
    } else {
        k.dx = static_cast<std::int8_t>(v4->dx);
        k.dy = static_cast<std::int8_t>(v4->dy);
        k.take_node(*v4);
        int v8 = 0, v11 = 0;
        bool to_l42 = false;
        if (!k.at_node()) {
            v11 = 0;
            v8 = mover_lookahead_mask(k.sx, k.sy, k.dx, k.dy, v4);
            to_l42 = true;
        }
        if (!to_l42) {
            k.col = k.ncol;
            k.row = k.nrow;
            k.sx = k.nsx;
            k.sy = k.nsy;
            std::size_t v7 = v48;
            bool corner = false;
            while (true) {
                v4 = nth_node(m, ++v7);
                if (!v4) break;
                if (v4->kind == 0) {
                    if (corner_ahead(k, *v4)) {
                        k.ncol = static_cast<std::int16_t>(k.ncol + k.dx);
                        k.nrow = static_cast<std::int16_t>(k.nrow + k.dy);
                        v4 = nth_node(m, v48);
                        v11 = 0;
                        v8 = mover_lookahead_mask(k.sx, k.sy, k.dx, k.dy, v4);
                        corner = true;
                    }
                    break;
                }
            }
            if (!corner) {
                v48 = v7;
                v8 = mover_lookahead_mask(k.sx, k.sy, k.dx, k.dy, v4);
                if (!v4) {
                    v11 = 0;
                    k.dx = k.dy = 0;
                } else {
                    k.take_node(*v4);
                    v11 = turn_class(k, *v4);
                    k.dx = static_cast<std::int8_t>(v4->dx);
                    k.dy = static_cast<std::int8_t>(v4->dy);
                }
            }
        }
        // L42: slot 0 (the own cell).
        write_slot(m, w, 0, k, v8, v11);
        v47 = 1;
        k.col = static_cast<std::int16_t>(k.col + k.dx);
        k.row = static_cast<std::int16_t>(k.row + k.dy);
        while (v4) {
            const std::size_t i = v47;
            ++v47;
            int v19 = 0;
            if (!k.at_node()) {
                v19 = mover_lookahead_mask(k.sx, k.sy, k.dx, k.dy, v4);
                v11 = 0;   // L77
            } else {
                k.col = k.ncol;
                k.row = k.nrow;
                k.sx = k.nsx;
                k.sy = k.nsy;
                std::size_t v18 = v48;
                bool corner = false;
                while (true) {
                    v4 = nth_node(m, ++v18);
                    if (!v4) break;
                    if (v4->kind == 0) {
                        if (corner_ahead(k, *v4)) {
                            k.ncol = static_cast<std::int16_t>(k.ncol + k.dx);
                            k.nrow = static_cast<std::int16_t>(k.nrow + k.dy);
                            v4 = nth_node(m, v48);
                            v19 = mover_lookahead_mask(k.sx, k.sy, k.dx, k.dy, v4);
                            corner = true;   // to L78 with v11 as it was
                        }
                        break;
                    }
                }
                if (!corner) {
                    v48 = v18;
                    v19 = mover_lookahead_mask(k.sx, k.sy, k.dx, k.dy, v4);
                    if (!v4) {
                        k.dx = k.dy = 0;
                        v11 = 0;
                    } else {
                        k.take_node(*v4);
                        v11 = turn_class(k, *v4);
                        k.dx = static_cast<std::int8_t>(v4->dx);
                        k.dy = static_cast<std::int8_t>(v4->dy);
                    }
                }
            }
            write_slot(m, w, i, k, v19, v11);   // L78
            k.col = static_cast<std::int16_t>(k.col + k.dx);
            k.row = static_cast<std::int16_t>(k.row + k.dy);
            if (v47 >= 12) break;
        }
        for (std::size_t j = v47; j < 12; ++j) clear_slot(m.slots[j]);
    }
    // L94: claim the new lookahead, set the own nibble, find the leader.
    mover_claims_bump(m, w);
    mover_claim_set(m, w, col, row);
    int leader = -1;
    std::vector<MoverCellObject> objs;
    for (std::size_t n = 1; m.b144 > n; ++n) {
        const MoverSlot& s = m.slots[n];
        const std::size_t after = n + 1;   // retail's v47 after its increment
        if (s.x == 0xFF) continue;
        const std::uint32_t* c = w.slot_claims(n);
        if (!c || (*c & s.flags & 0xFu) == 0) continue;
        objs.clear();
        w.cell_objects(s.x, s.y, objs);
        if (objs.empty()) continue;
        for (const MoverCellObject& o : objs)
            if ((o.cls == 8 || (o.cls >= 12 && o.cls <= 13)) && leader < 0 && after < 4) {
                leader = o.id;
                if (!o.b79) leader = -1;
            }
        if (leader >= 0 && (m.flags158 & 4u) == 0) break;
    }
    if (leader < 0)   // no leader: a new stop-short gap, +0x54 bits 3-6
        m.flags54 = (m.flags54 & ~0x78u) | ((static_cast<std::uint32_t>(w.rand(0x2F2)) << 3) & 0x78u);
    if (v52 && m.vertex >= 0) {
        const std::uint32_t* own = m.slots[0].x != 0xFF ? w.slot_claims(0) : nullptr;
        if (!own || (*own & 0x10u) == 0) {
            w.leave_vertex(m.vertex);
            m.vertex = -1;
        }
    }
    return leader;
}

namespace {

std::uint8_t diag_rate(const VehicleMoverState& m, std::uint8_t v) {   // `+0x68 == +0x64 ? 2/3 : 1`
    return m.vec[kRatioY] == m.vec[kRatioX] ? static_cast<std::uint8_t>((2 * v + 2) / 3) : v;
}

// 0x611300: the lane bits +0x140 bits 4-5 from the vertex type, the approach (bits 2-3)
// and the car's x % 5 / y % 5 and subs.
void lane_phase(VehicleMoverState& m, const MoverBody& b, int vtype) {
    const std::uint32_t f = m.flags140;
    const int approach = static_cast<int>((f & 0xCu) >> 2);
    const int xr = static_cast<std::int16_t>(b.pos.col) % 5, yr = static_cast<std::int16_t>(b.pos.row) % 5;
    auto set = [&](std::uint32_t v) { m.flags140 = (f & ~0x30u) | (v << 4); };
    auto near_far = [&](int r, std::int8_t sub) {   // the `0 / 1 / 2` arm
        if (r == 0) set(0);
        else if (r == 1) set(sub >= 48 ? 2u : 1u);
        else if (r == 2) set(3);
    };
    auto far_near = [&](int r, std::int8_t sub) {   // the `2 / 3 / 4` arm
        if (r == 2) set(3);
        else if (r == 3) set(sub < 48 ? 2u : 1u);
        else if (r == 4) set(0);
    };
    switch (vtype) {
    case 0:
        switch (approach) {
        case 0: near_far(xr, b.pos.sx); break;
        case 1: near_far(yr, b.pos.sy); break;
        case 2: far_near(xr, b.pos.sx); break;
        case 3: far_near(yr, b.pos.sy); break;
        default: break;
        }
        break;
    case 1: case 2: case 3:
        switch (approach) {
        case 0: near_far(xr, b.pos.sx); break;
        case 1: set(0); break;
        case 2: far_near(xr, b.pos.sx); break;
        case 3: set(0); break;
        default: break;
        }
        break;
    case 4: case 5: case 6:
        switch (approach) {
        case 0: set(0); break;
        case 1: near_far(yr, b.pos.sy); break;
        case 2: set(0); break;
        case 3: far_near(yr, b.pos.sy); break;
        default: break;
        }
        break;
    case 7: case 8: case 9: case 10: case 11: case 12: case 13: case 14: case 15:
        set(0);
        break;
    default:
        break;
    }
}

}  // namespace

// 0x611300, transcribed with its own control flow (the labels are the decompile's; the claim and
// junction block was checked against the disassembly 0x61174E-0x611997). Map: v103 = the step
// budget, v101 = the brake distance, v105 = "may accelerate", v102 = the type record's speed.
void mover_tick_611300(VehicleMoverState& m, MoverBody& b, MoverTickWorld& w, const data::TrafficTypeRecord& t) {
    std::uint8_t v102 = 0;
    int v103 = 0, v101 = 0, v105 = 1, turn_cls = 0;
    std::uint32_t* own = nullptr;
    std::uint32_t* next = nullptr;
    int r = 0;
    // the rider list loses its dead members (class >= 0x10, +0x24 & 0x38000000).
    w.prune_followers();
    // a deferred set-pos (+0x54 bit 7) at the object's own Pos6.
    if ((m.flags54 & 0x80u) != 0) {
        w.set_pos(b.pos);
        m.flags54 &= ~0x80u;
    }
    if ((m.flags54 & 4u) == 0) m.flags158 &= ~4u;   // not mounted
    if (b.cls == 9 || b.cls == 10) return;
    v102 = (m.flags54 & 1u) ? t.b[5] : t.b[4];
    if ((m.flags60 & 0x80u) != 0 && (m.flags54 & 4u) == 0) return;   // the K21 stop
    // the seat frames run to their record's end (class 8 has none).
    if (b.cls != 8) {
        for (std::size_t i = 0; i < b.seat_frame.size() && i < b.seat_rate.size(); ++i) {
            const std::int8_t v = static_cast<std::int8_t>(b.seat_frame[i] + b.seat_rate[i]);
            b.seat_frame[i] = v;
            if (v < 0) {
                b.seat_rate[i] = 0;
                b.seat_frame[i] = -1;
            } else {
                const int n = w.seat_frame_count(b.sprite, static_cast<int>(i), b.facing);
                if (n <= v) {
                    b.seat_frame[i] = static_cast<std::int8_t>(n - 1);
                    b.seat_rate[i] = 0;
                }
            }
        }
    }
    // the two door-timer arrays (+0x14C / +0x150), typeRec[10] units each: frame += scale,
    // timer -= scale; the frame wraps at its animation record's count (record 34 for sprites 8 /
    // 16 / 17 / 18, 36 for 9 / 13, 35 for 14, else 0; row unit (+1 on the second array), or +2
    // for 9 / 13 / 14, -1 for the rest); a negative timer clears the unit. Retail never arms a unit
    // (0x617840 is unreferenced; MoverSeatTimer), so every unit is skipped here, as in retail.
    for (int arr = 0; arr < 2; ++arr) {
        std::vector<MoverSeatTimer>& d = arr == 0 ? m.door_a : m.door_b;
        const std::size_t units = t.b[10];
        for (std::size_t u = 0; u < units && u < d.size(); ++u) {
            MoverSeatTimer& e = d[u];
            if (!e.b0) continue;
            const std::uint8_t sc = w.scale();
            e.b1 = static_cast<std::uint8_t>(e.b1 + sc);
            e.w2 = static_cast<std::uint16_t>(e.w2 - sc);
            int anim = 0, sub = -1;
            switch (b.sprite) {
            case 8: case 16: case 17: case 18: anim = 34; sub = arr + static_cast<int>(u); break;
            case 9: case 13: anim = 36; sub = (arr ? 2 : 0) + static_cast<int>(u); break;
            case 14: anim = 35; sub = (arr ? 2 : 0) + static_cast<int>(u); break;
            default: anim = 0; sub = -1; break;
            }
            if (w.door_frame_count(anim, sub, b.facing) <= e.b1) e.b1 = 0;
            if (static_cast<std::int16_t>(e.w2) < 0) e = MoverSeatTimer{};
        }
    }
    if (b.cls != 8) {
        // wait until every seat frame is 0xFF, and for an errand (+0x13C).
        bool all = true;
        for (const std::int8_t f : b.seat_frame) all = all && static_cast<std::uint8_t>(f) == 0xFF;
        if (!all) return;
        if (!m.errand_present) return;
    } else {
        m.state = 4;   // L259
    }
    // the budget, with its jitter draw, and the brake distance.
    v103 = m.rate * w.scale();
    if ((w.rand(0x2ED) & 0x1F) == 0) ++v103;
    v101 = m.rate + ((m.rate * (m.rate + 1)) >> 1);
    own = m.slots[0].x != 0xFF ? w.slot_claims(0) : nullptr;    // +0x8C
    next = m.slots[1].x != 0xFF ? w.slot_claims(1) : nullptr;   // +0x98
    if (!own || (*own & 0x10u) != 0) goto L251;
    if (!next) goto L266;
    if ((*next & 0x10u) == 0) goto L251;
    // Approaching a junction (own cell free of the gate, the next one gated).
    if ((*next & m.slots[1].flags & 0xFu) != 0) {
        {
            std::int8_t sx = b.pos.sx, sy = b.pos.sy;
            r = mover_edge_stop_short(m, sx, sy, v103, v101);   // 0x403D3C -> 0x617540
            b.pos.sx = sx;
            b.pos.sy = sy;
        }
        if (r == -1) {
            v105 = 0;
        } else if (r == 0) {
            m.speed = 0;
            m.rate = 0;
            return;
        } else if (r == 1) {
            v105 = 1;
            const std::uint8_t lim = b.leader >= 0 ? static_cast<std::uint8_t>(w.leader_target_speed(b.leader))
                                                   : static_cast<std::uint8_t>(v102 + ((m.flags158 & 4u) ? 1 : 0));
            if (b.leader < 0 || m.speed_target > lim) m.speed_target = lim;
        }
    }
    // L113: count the claimed / free lookahead cells through the junction.
    {
        int claimed = 0, free_ = 0;
        bool first = true;
        for (std::size_t i = 1; i < 12; ++i) {
            const MoverSlot& s = m.slots[i];
            const std::uint32_t* c = s.x != 0xFF ? w.slot_claims(i) : nullptr;
            if (!c) break;
            if (!turn_cls) turn_cls = static_cast<int>((s.flags >> 9) & 3u);
            const bool hit = (*c & s.flags & 0xFu) != 0;
            if (first) {
                if ((*c & 0x10u) == 0) {
                    first = false;
                    if (hit) ++claimed;
                    ++free_;
                } else if (hit) {
                    ++claimed;
                }
            } else {
                if ((*c & 0x10u) != 0) break;
                if (hit) ++claimed;
                ++free_;
            }
        }
        if (!(free_ > claimed || (!claimed && !free_))) {
            // Through the junction is blocked: give up the grant, re-queue, brake for the edge.
            if ((m.flags140 & 0x40u) != 0 && (m.flags140 & 0x80u) != 0) {
                m.flags140 &= ~0x80u;
                if (m.vertex >= 0)
                    if (VertexQueue* q = w.vertex(m.vertex)) vq_requeue(*q, w.vertex_cars(), w.self_car());
            }
            {
                std::int8_t sx = b.pos.sx, sy = b.pos.sy;
                r = mover_edge_brake(m, sx, sy, v103, v101);   // 0x406FFF -> 0x616F50
                b.pos.sx = sx;
                b.pos.sy = sy;
            }
            if (r == -1) {
                v105 = 0;
            } else if (r == 0) {
                m.speed = 0;
                m.rate = 0;
                if (b.cls == 8) m.state = 0;
                return;
            } else if (r == 1) {
                const std::uint8_t lim = b.leader >= 0 ? static_cast<std::uint8_t>(w.leader_target_speed(b.leader))
                                                       : static_cast<std::uint8_t>(v102 + ((m.flags158 & 4u) ? 1 : 0));
                if (b.leader < 0 || m.speed_target > lim) m.speed_target = lim;
                v105 = 1;
            }
        }
    }
    // L148: the junction request.
    if ((m.flags140 & 0x40u) == 0) {
        m.flags54 &= 0xFFFFFF87u;   // the stop-short gap cleared
        std::uint32_t w30 = 0;
        if (next) {
            std::uint8_t ty = 0;
            w.cell_claims(m.slots[1].x, m.slots[1].y, ty, w30);
        }
        m.flags140 = (m.flags140 & ~0xCu) | (w30 & 0xCu);
        if (turn_cls == 0) m.flags140 = (m.flags140 & ~3u) | 1u;
        else if (turn_cls == 1) m.flags140 = (m.flags140 & ~3u) | 2u;
        else if (turn_cls == 2) m.flags140 &= ~3u;
        const std::uint32_t vi = (w30 & 0xFFE0u) >> 5;
        VertexQueue* q = w.vertex(static_cast<std::int32_t>(vi));
        if (q) lane_phase(m, b, q->type);   // retail dereferences the slot unchecked
        m.vertex = static_cast<std::int32_t>(vi);
    }
    // L239: queue at the vertex; granted -> no edge test.
    {
        bool granted = false;
        if (m.vertex >= 0)
            if (VertexQueue* q = w.vertex(m.vertex)) granted = vq_enter(*q, w.vertex_cars(), w.self_car()) != 0;
        if (m.vertex < 0 || granted) goto L283;
    }
    {
        std::int8_t sx = b.pos.sx, sy = b.pos.sy;
        r = mover_edge_brake(m, sx, sy, v103, v101);
        b.pos.sx = sx;
        b.pos.sy = sy;
    }
    if (r == -1) {
        v105 = 0;
        goto L283;
    }
    if (r == 0) {
        m.speed = 0;
        m.rate = 0;
        if (b.cls == 8) m.state = 0;
        return;
    }
    if (r != 1) goto L283;
    goto L277;

L251:   // not approaching a junction
    if (!next) goto L277;
    if ((m.slots[1].flags & *next & 0xFu) != 0) {
        {
            std::int8_t sx = b.pos.sx, sy = b.pos.sy;
            r = mover_edge_stop_short(m, sx, sy, v103, v101);
            b.pos.sx = sx;
            b.pos.sy = sy;
        }
        if (r == -1) {
            v105 = 0;   // then 0x404D59 -> 0x618D50, an empty stub
            goto L283;
        }
        if (r == 0) {
            m.speed = 0;
            m.rate = 0;
            if (b.cls == 8) m.state = 0;
            return;
        }
        if (r != 1) goto L283;
        if (b.leader >= 0) {
            const std::uint8_t lt = static_cast<std::uint8_t>(w.leader_target_speed(b.leader));
            if (m.speed_target > lt) m.speed_target = lt;
        } else {
            m.speed_target = static_cast<std::uint8_t>(v102 + ((m.flags158 & 4u) ? 1 : 0));
        }
        v105 = b.cls != 8;   // L265
        goto L283;
    }
L266:   // a placed car on the next cell at the edge: drive round it (a kind-1 node, script 5)
    if (next && (*next & 0x80u) != 0) {
        std::int8_t sx = b.pos.sx, sy = b.pos.sy;
        const int hit = mover_reach_edge(m, sx, sy, v103);   // 0x401596 -> 0x617490
        b.pos.sx = sx;
        b.pos.sy = sy;
        if (hit && !m.nodes.empty()) {
            const MoverNode& h = m.nodes.front();
            if ((m.slots[1].x != static_cast<std::int16_t>(h.pos.col) ||
                 m.slots[1].y != static_cast<std::int16_t>(h.pos.row)) &&
                h.kind == 0) {
                MoverNode nd;   // 0x5F22B0 + 0x5F2270, then 0x5F2540 (push front)
                nd.kind = 1;
                nd.pos = b.pos;
                nd.word8 = data::kScriptDriveAround;
                nd.dx = h.dx;
                nd.dy = h.dy;
                m.nodes.insert(m.nodes.begin(), nd);
            }
        }
    }
L277:   // match the leader's target speed, or the type's
    if (b.leader >= 0) {
        const std::uint8_t lt = static_cast<std::uint8_t>(w.leader_target_speed(b.leader));
        if (m.speed_target > lt) m.speed_target = lt;
    } else {
        m.speed_target = static_cast<std::uint8_t>(v102 + ((m.flags158 & 4u) ? 1 : 0));
    }
    v105 = 1;
L283:
    if (v105 && !m.nodes.empty() && m.nodes.front().kind == 4) {
        std::uint8_t ty = 0;
        std::uint32_t w30 = 0;
        const std::uint32_t* cur = w.cell_claims(static_cast<std::int16_t>(b.pos.col),
                                                 static_cast<std::int16_t>(b.pos.row), ty, w30);   // +0x124
        if (cur) {   // retail reads the +0x124 cell's +0x2C whatever its type
            if ((*cur & 0x10u) != 0) m.nodes.front().word8 = static_cast<std::uint16_t>((m.nodes.front().word8 & 0xFF00u) | 0xFFu);
            else v105 = 0;
        }
    }
    if (!v105) {   // L299: slow down (class 8 to 0, the rest to 1)
        const std::uint8_t v = m.speed;
        if (b.cls == 8) m.speed = v <= 1 ? 0 : static_cast<std::uint8_t>(v - 1);
        else m.speed = v <= 1 ? 1 : static_cast<std::uint8_t>(v - 1);
    } else {        // one step toward +0x48
        const std::uint8_t tgt = m.speed_target, v = m.speed;
        if (tgt >= v) {
            m.speed = static_cast<std::uint8_t>(v + 1);
            if (tgt < m.speed) m.speed = tgt;
        } else {
            m.speed = static_cast<std::uint8_t>(v - 1);
            if (tgt > m.speed) m.speed = tgt;
        }
    }
    m.rate = diag_rate(m, m.speed);
    w.step(v103);   // 0x401D2A -> 0x6121F0
}

// 0x5F62E0: a fresh node (kind 1, +8 word 3) at `at`, linked at the tail.
void mover_push_pull_out(VehicleMoverState& m, const MoverPos6& at) {
    MoverNode n;
    n.kind = 1;
    n.pos = at;
    n.word8 = data::kScriptPullOut;
    m.nodes.push_back(n);
}

// 0x5F7E30 over 0x5F7DC0.
void mover_append_nodes(VehicleMoverState& m, const std::vector<MoverNode>& src) {
    for (const MoverNode& a : src) {
        MoverNode n;
        n.kind = a.kind;
        n.pos = a.pos;
        if (a.kind == 0 || a.kind == 2 || a.kind == 1) n.word8 = a.word8;
        n.dx = a.dx;
        n.dy = a.dy;
        n.d12 = a.d12;
        m.nodes.push_back(n);
    }
}

// 0x5F6410: the U_TURN test is `col equal and row differs, or col differs and row equal`.
void mover_park_nodes(VehicleMoverState& m, const MoverPos6& target, std::uint8_t a3, std::uint8_t a4,
                      const MoverPos6& from) {
    const bool same_col = from.col == target.col, same_row = from.row == target.row;
    if (same_col != same_row) {
        MoverNode u;
        u.kind = 1;
        u.pos = target;
        u.word8 = data::kScriptUTurn;
        m.nodes.push_back(u);
    }
    MoverNode p;
    p.kind = 1;
    p.pos = target;
    p.word8 = data::kScriptPark;
    m.nodes.push_back(p);
    MoverNode a;
    a.kind = 2;
    a.pos = target;
    a.word8 = static_cast<std::uint16_t>(a3 | (a4 << 8));
    m.nodes.push_back(a);
}

namespace {

// The target move both arrival routines end with: the old +0x12C cell loses bits 7 / 6 / 5, the
// new target is set, its cell loses bit 7 and gains bit 6 (and bit 5 when mounted).
void move_target(VehicleMoverState& m, MoverRouteWorld& w, const MoverPos6& to) {
    std::uint8_t ty = 0;
    std::uint32_t w30 = 0;
    if (std::uint32_t* c = w.cell_claims(static_cast<std::int16_t>(m.target.col), static_cast<std::int16_t>(m.target.row), ty, w30))
        *c &= ~0xE0u;
    m.target = to;
    if (std::uint32_t* c = w.cell_claims(static_cast<std::int16_t>(m.target.col), static_cast<std::int16_t>(m.target.row), ty, w30)) {
        *c = (*c & ~0x80u) | 0x40u;
        if ((m.flags54 & 4u) != 0) *c |= 0x20u;
    }
}

}  // namespace

// 0x615730, from its disassembly (0x615730-0x61591C).
void mover_arrive_mounted_615730(VehicleMoverState& m, const MoverBody& b, MoverRouteWorld& w) {
    m.flags60 &= ~0x40u;
    if (m.nodes.empty() || m.nodes.front().kind == 2) return;
    const int code = w.cell_code(static_cast<std::int16_t>(b.pos.col), static_cast<std::int16_t>(b.pos.row));   // +0x124
    if (code >= 0) {
        switch (code) {
        case 0: case 1: case 2: case 3: case 8: case 9: case 10: case 11: case 0x36:
            m.flags158 &= ~1u;
            break;
        default:
            m.flags158 |= 1u;
            break;
        }
    }
    if ((m.flags158 & 3u) != 0 || (m.flags54 & 2u) != 0 || (!m.nodes.empty() && m.nodes.front().kind != 0)) {
        if ((m.flags158 & 2u) == 0) m.flags158 |= 1u;
        return;
    }
    MoverPos6 found;
    bool flag = false;
    if (!w.resolve_6161E0(b.pos, found, flag, 1)) return;
    if (!flag) {
        w.build_route_618360(m, b.pos, found);
        w.resolve_6161E0(b.pos, found, flag, 0);
    }
    if (flag) move_target(m, w, found);
    else w.build_route_618360(m, b.pos, found);
    if (m.nodes.empty()) {
        mover_park_nodes(m, m.target, 0, 0, found);
        m.state = 6;
    }
    m.flags158 |= 2u;
}

// 0x615970, from its disassembly (0x615970-0x615B3B): the target moves only when the resolve
// still reports its flag clear after the route build (the reverse of 0x615730).
void mover_arrive_615970(VehicleMoverState& m, const MoverBody& b, MoverRouteWorld& w) {
    if (b.cls == 8) return;
    if (m.nodes.empty()) return;
    const std::uint8_t kind = m.nodes.front().kind;
    if (kind == 2) return;
    if ((m.flags54 & 4u) != 0) return;
    const int code = w.cell_code(static_cast<std::int16_t>(b.pos.col), static_cast<std::int16_t>(b.pos.row));
    if (code >= 0) {
        switch (code) {
        case 0: case 1: case 2: case 3: case 8: case 9: case 10: case 11: case 0x25: case 0x26: case 0x36:
            m.flags158 &= ~1u;
            break;
        default:
            m.flags158 |= 1u;
            break;
        }
    }
    if ((m.flags158 & 3u) != 0 || (m.flags54 & 2u) != 0 || kind != 0) return;
    // code 0x36 then asks 0x404D59 -> 0x618D50, which returns 0: no effect.
    MoverPos6 found;
    bool flag = false;
    if (!w.resolve_6161E0(b.pos, found, flag, 1)) return;
    if (!flag) {
        w.build_route_618360(m, b.pos, found);
        w.resolve_6161E0(b.pos, found, flag, 0);
        if (!flag) move_target(m, w, found);
    }
    if (m.nodes.empty()) {
        mover_park_nodes(m, m.target, 1, 30, found);
        m.state = 6;
    }
    m.flags158 |= 2u;
}

// ---- stage 5b: 0x6121F0 (L = the line
// from the PSEUDOCODE marker, declarations included; copy
// w51l500_s5_006121F0.txt) ----

namespace {

bool lane_code(int code) {   // the +41 codes 0-3 / 8-11, the straight lanes
    return (code >= 0 && code <= 3) || (code >= 8 && code <= 11);
}

// one cell along the heading: 0 north (row - 1), N/4 east (col + 1), N/2
// south (row + 1), 3N/4 west (col - 1); any other heading stays.
void heading_cell_step(const VehicleMoverState& m, const data::TrafficTypeRecord& t, MoverPos6& p) {
    const int h = m.heading, n = static_cast<std::uint8_t>(mover_heading_count(t));
    if (h == 0) p.row = static_cast<std::uint16_t>(p.row - 1);
    else if ((n >> 2) == h) p.col = static_cast<std::uint16_t>(p.col + 1);
    else if ((n >> 1) == h) p.row = static_cast<std::uint16_t>(p.row + 1);
    else if (((3 * n) >> 2) == h) p.col = static_cast<std::uint16_t>(p.col - 1);
}

std::uint32_t* cell_at(MoverWorld& w, const MoverPos6& p, std::uint8_t& type) {
    std::uint32_t w30 = 0;
    type = 0;
    return w.cell_claims(static_cast<std::int16_t>(p.col), static_cast<std::int16_t>(p.row), type, w30);
}

// The car's own cell +0x124 (0x615E80 keeps it on the cell at +4). Retail dereferences it with no
// test; a null here (no cell) reads as 0 and drops the write.
std::uint32_t* own_cell(MoverWorld& w, const MoverBody& b) {
    std::uint8_t ty = 0;
    return cell_at(w, b.pos, ty);
}

std::uint32_t own_claims(MoverWorld& w, const MoverBody& b) {
    const std::uint32_t* c = own_cell(w, b);
    return c ? *c : 0u;
}

void own_and(MoverWorld& w, const MoverBody& b, std::uint32_t mask) {
    if (std::uint32_t* c = own_cell(w, b)) *c &= mask;
}

// The MoverCtx the leaf routines read: the type, the script manager and the +0x98 slot-1 cell.
MoverCtx step_ctx(const VehicleMoverState& m, MoverStepWorld& w, const data::TrafficTypeRecord& t) {
    MoverCtx c;
    c.type = &t;
    c.scripts = w.scripts();
    if (m.slots[1].x != 0xFF) {
        std::uint8_t ty = 0;
        std::uint32_t w30 = 0;
        if (const std::uint32_t* p = w.cell_claims(m.slots[1].x, m.slots[1].y, ty, w30)) {
            c.next_cell = true;
            c.next_cell_type = ty;
            c.next_cell_claims = *p;
        }
    }
    return c;
}

// the park nodes at `target` from `from`: 0 / 0 mounted, else
// 1 and (rand(id) & 0x7F) + 64 (the parked wait).
void park_here(VehicleMoverState& m, MoverStepWorld& w, const MoverPos6& target, const MoverPos6& from, int rand_id) {
    if ((m.flags54 & 4u) != 0) {
        mover_park_nodes(m, target, 0, 0, from);
    } else {
        const int a4 = (w.rand(rand_id) & 0x7F) + 64;
        mover_park_nodes(m, target, 1, static_cast<std::uint8_t>(a4), from);
    }
}

}  // namespace

int mover_step_6121F0(VehicleMoverState& m, MoverBody& b, MoverStepWorld& w, const data::TrafficTypeRecord& t,
                      int budget) {
    // the working position v88 = widen(+4); state 1 restarts as 4.
    MoverXPos xp = mover_widen(b.pos);
    if (m.state == 1) m.state = 4;
    int passes = 0;
    while (budget > 0) {
        if (passes + 1 >= kMoverPassCap)
            std::fprintf(stderr, "  scripts %s script %d step %d budget %d wait %d slot1 (%d,%d) speed %d heading %d n %d "
                         "type b4 %d b5 %d vec %d %d %d %d %d %d %d\n",
                         w.scripts() ? "loaded" : "NULL", static_cast<int>(m.script_id),
                         static_cast<int>(m.script_step), budget, static_cast<int>(m.wait),
                         static_cast<int>(m.slots[1].x), static_cast<int>(m.slots[1].y), static_cast<int>(m.speed),
                         static_cast<int>(m.heading), mover_heading_count(t), static_cast<int>(t.b[4]),
                         static_cast<int>(t.b[5]), m.vec[0], m.vec[1], m.vec[2], m.vec[3], m.vec[4], m.vec[5], m.vec[6]);
        if (mover_spin_hit(passes, "0x6121F0", m, xp)) return 0;
        // the slot-1 cell (+0x98) is parked on (+0x2C bit 7): at the cell edge this tick
        // (0x617490 on +8 / +9), a head kind-0 node off that cell gets a DRIVE_AROUND (script 5)
        // pushed in front of it, at +4 with the head's dx / dy (0x5F22B0 / 0x5F2270 / 0x5F2540).
        {
            const std::uint32_t* nc = m.slots[1].x != 0xFF ? w.slot_claims(1) : nullptr;
            if (nc && (*nc & 0x80u) != 0) {
                std::int8_t sx = b.pos.sx, sy = b.pos.sy;
                const int hit = mover_reach_edge(m, sx, sy, budget);
                b.pos.sx = sx;
                b.pos.sy = sy;
                if (hit && !m.nodes.empty()) {
                    const MoverNode& h = m.nodes.front();
                    if ((m.slots[1].x != static_cast<std::int16_t>(h.pos.col) ||
                         m.slots[1].y != static_cast<std::int16_t>(h.pos.row)) &&
                        h.kind == 0) {
                        MoverNode nd;
                        nd.kind = 1;
                        nd.word8 = data::kScriptDriveAround;
                        nd.pos = b.pos;
                        nd.dx = h.dx;
                        nd.dy = h.dy;
                        m.nodes.insert(m.nodes.begin(), nd);
                    }
                }
            }
        }
        // L148: v96 = the head, taken BEFORE the two calls below (they only append). v96k is what
        // L876 / L880 read of it: its kind, -1 for none. A node freed by 0x5F2320 keeps its kind
        // byte (the free pool links through +16), so a popped head still answers its kind.
        const bool had_head = !m.nodes.empty();
        int v96k = had_head ? m.nodes.front().kind : -1;
        if ((m.flags60 & 0x40u) != 0) w.journey_617090(m);
        if ((m.flags158 & 1u) != 0) {
            if ((m.flags54 & 4u) != 0) mover_arrive_mounted_615730(m, b, w);   // vt+0x40
            else mover_arrive_615970(m, b, w);
        }
        const bool mounted = (m.flags54 & 4u) != 0;
        if (had_head && !m.nodes.empty()) {
            // an errand-2 record with +0x10 bit 8 drops it, and bit 7 too when the line
            // 0x609200 to its object fails.
            if (m.errand_present && m.errand_tag == 2) {
                if (std::uint32_t* f = w.errand_flags()) {
                    if ((*f & 0x100u) != 0) {
                        *f &= ~0x100u;
                        if (!w.errand_line_609200() && (*f & 0x80u) != 0) *f &= ~0x80u;
                    }
                }
            }
            // the +0x5E wait counts down by the scale; still waiting returns at once.
            if (m.wait != 0) {
                const std::uint8_t sc = w.scale();
                if (sc < m.wait) {
                    m.wait = static_cast<std::uint8_t>(m.wait - sc);
                    return 0;   // retail returns the city pointer here (unused)
                }
                m.wait = 0;
            }
            MoverNode& h = m.nodes.front();
            switch (h.kind) {
            case 0:
            case 4: {
                // +0x158 bits 3-4 := the head's dx, bits 5-6 := its dy (low two bits).
                m.flags158 = (m.flags158 & ~0x18u) | ((static_cast<std::uint32_t>(h.dx) << 3) & 0x18u);
                m.flags158 = (m.flags158 & ~0x60u) | ((static_cast<std::uint32_t>(h.dy) << 5) & 0x60u);
                const MoverCtx c = step_ctx(m, w, t);
                const int r = mover_axis_step(m, c, budget, xp);   // 0x404A34 -> 0x613350
                budget = r;
                if (r != 0) {
                    if (r < 0) budget = 0;
                    v96k = m.nodes.empty() ? -1 : m.nodes.front().kind;
                    if (!m.nodes.empty()) {
                        const MoverNode& f = m.nodes.front();
                        const std::uint8_t b9 = static_cast<std::uint8_t>(f.word8 >> 8);
                        if (f.kind == 0 && (b9 & 1) != 0 && (b9 & 2) != 0) {
                            // a kind-0 node asking to park, cleared to park: pop it, park
                            // on the spot (rand(0x2EE) unmounted), state 6, the PARK node becomes
                            // script 8 (PULL_IN_2).
                            mover_pop_node(m);   // 0x402BC1 -> 0x5F25B0, freed
                            const MoverPos6 here = mover_narrow(xp);
                            park_here(m, w, here, here, 0x2EE);
                            m.state = 6;
                            m.nodes.front().word8 = data::kScriptPullIn2;
                            v96k = m.nodes.front().kind;
                        }
                    }
                }
                break;
            }
            case 1: {
                // start the head's script unless one runs (+0x54 bit 1), play it; when it
                // has ended, an errand-2 record gets +0x10 bit 8.
                const MoverCtx c = step_ctx(m, w, t);
                if ((m.flags54 & kScriptRunning) == 0) mover_start_script(m, c, h.word8);
                budget = mover_play_script(m, c, budget, xp, w.scale());
                if ((m.flags54 & kScriptRunning) == 0 && m.errand_present && m.errand_tag == 2)
                    if (std::uint32_t* f = w.errand_flags()) *f |= 0x100u;
                break;
            }
            case 2: {
                // arrive: the own cell not yet held (+0x2C bit 7) -> clear the nibble
                // (0x614040), drop the counters (0x614400), normalise, move to the spot (vt+4),
                // hold the cell (bit 7 on, bit 6 off, bit 5 off when mounted), state 0; a mounted
                // car not on a journey tells its riders; an errand-4 record queues a kind-3 node.
                if ((own_claims(w, b) & 0x80u) == 0) {
                    mover_claim_clear(m, w, static_cast<std::int16_t>(b.pos.col), static_cast<std::int16_t>(b.pos.row));
                    mover_claims_drop(m, w);
                    mover_normalise(xp);
                    if (static_cast<std::int16_t>(b.pos.col) != xp.col || static_cast<std::int16_t>(b.pos.row) != xp.row) {
                        b.pos = mover_narrow(xp);
                        w.set_pos(b.pos);
                    }
                    if (std::uint32_t* c = own_cell(w, b)) {
                        *c |= 0x80u;
                        *c &= ~0x40u;
                        if (mounted) *c &= ~0x20u;
                    }
                    m.state = 0;
                    if (mounted && (m.flags60 & 0x40u) == 0) w.notify_riders();
                    if (m.errand_present && m.errand_tag == 4) {
                        MoverNode k3;   // 0x5F22B0 / 0x5F2270, kind 3 at +4, 0x5F2570 (push back)
                        k3.kind = 3;
                        k3.pos = b.pos;
                        m.nodes.push_back(k3);
                    }
                }
                MoverNode& hd = m.nodes.front();   // still the kind-2 node (kind 3 went to the back)
                const std::uint8_t b8 = static_cast<std::uint8_t>(hd.word8);
                const std::uint8_t b9 = static_cast<std::uint8_t>(hd.word8 >> 8);
                if (b8 == 1) {
                    const std::uint8_t sc = w.scale();
                    if (sc > b9) {
                        // no slot-0 cell (+0x8C) -> slot 0 := the own cell, with the
                        // approach nibble of its lane code (0 / 8 -> 6, 1 / 9 -> 9, 2 / 10 -> 5,
                        // 3 / 11 -> 10).
                        const std::uint32_t* s0 = m.slots[0].x != 0xFF ? w.slot_claims(0) : nullptr;
                        if (!s0) {
                            m.slots[0].x = static_cast<std::uint8_t>(b.pos.col);
                            m.slots[0].y = static_cast<std::uint8_t>(b.pos.row);
                            std::uint32_t nib = 0xFFu;
                            switch (w.cell_code(static_cast<std::int16_t>(b.pos.col), static_cast<std::int16_t>(b.pos.row))) {
                            case 0: case 8: nib = 6; break;
                            case 1: case 9: nib = 9; break;
                            case 2: case 10: nib = 5; break;
                            case 3: case 11: nib = 10; break;
                            default: break;
                            }
                            if (nib != 0xFFu) m.slots[0].flags = (m.slots[0].flags & ~0xFu) | nib;
                        }
                        // the own cell's counters the slot-0 nibble selects.
                        const std::uint32_t oc = own_claims(w, b);
                        const std::uint32_t f = m.slots[0].flags;
                        std::uint32_t v44 = 0;
                        if ((f & 4u) != 0) v44 = (oc & 0xF00u) >> 8;
                        if ((f & 1u) != 0) v44 += (oc & 0xF000u) >> 12;
                        if ((f & 8u) != 0) v44 += (oc & 0xF00000u) >> 20;
                        if ((f & 2u) != 0) v44 += (oc & 0xF0000u) >> 16;
                        if (v44 != 0) {
                            budget = 0;
                        } else {
                            // pull out: pop the kind-2 node, free the cell, set the
                            // nibble (0x614340) and the counters (0x6144D0), wait 32.
                            mover_pop_node(m);
                            own_and(w, b, ~0x80u);
                            mover_claim_set(m, w, static_cast<std::int16_t>(b.pos.col), static_cast<std::int16_t>(b.pos.row));
                            mover_claims_bump(m, w);
                            m.wait = 32;
                            m.flags158 &= ~2u;
                        }
                    } else {
                        hd.word8 = static_cast<std::uint16_t>(b8 | (static_cast<std::uint16_t>(static_cast<std::uint8_t>(b9 - sc)) << 8));
                        budget = 0;
                    }
                    m.flags54 &= ~kScriptRunning;
                } else {
                    budget = 0;
                    m.flags158 &= ~2u;
                }
                v96k = 2;
                break;
            }
            case 3:
                budget = 0;
                break;
            default:
                budget = 0;   // not retail: another kind leaves the budget and spins (never stock)
                break;
            }
        } else if (!m.errand_present) {
            // Not retail: L408 reads +0x13C with no test (a car reaches here only with a record:
            // 0x611300 waits for one; class 8 would fault).
            budget = 0;
        } else {
            switch (m.errand_tag) {
            case 0:
            case 4: {
                const bool e4 = m.errand_tag == 4;
                bool route = false;   // LABEL_116 (errand 0) / LABEL_195 (errand 4)
                switch (m.state) {
                case 0: {
                    MoverPos6 v92 = mover_narrow(xp);
                    const bool here = mounted && w.arrival_5F5BE0(v92, m.target);
                    if (here) {
                        // a mounted car at its target: +0x12C := the car's
                        // own Pos6 (errand 0) or the probe (errand 4), arrived, riders told.
                        budget = 0;
                        w.set_arrived();
                        m.target = e4 ? v92 : b.pos;
                        w.notify_riders();
                        break;
                    }
                    // PULL_OUT at +0x12C; the cell one step along the
                    // heading, a free type-0 lane, turns it into PULL_OUT_2 (script 9).
                    mover_push_pull_out(m, m.target);
                    MoverPos6 v94 = mover_narrow(xp);
                    heading_cell_step(m, t, v94);
                    std::uint8_t ty = 0;
                    const std::uint32_t* c = cell_at(w, v94, ty);
                    if (c && ty == 0) {
                        const bool free_cell = e4 ? ((*c & 0x80u) == 0 && (*c & 0x40u) == 0 && (*c & 0xFu) == 0)
                                                  : (*c & 0x8Fu) == 0;
                        if (free_cell && lane_code(w.cell_code(static_cast<std::int16_t>(v94.col), static_cast<std::int16_t>(v94.row)))) {
                            m.nodes.front().word8 = data::kScriptPullOut2;
                            v96k = m.nodes.front().kind;
                        }
                    }
                    m.state = 1;
                    own_and(w, b, ~0x80u);
                    route = true;
                    break;
                }
                case 1:
                    route = true;
                    break;
                case 4: {
                    // held (bit 7), or bit 5 unmounted -> back to 1; else
                    // park at the target (errand 0 only if 0x5F5BE0 says it is here) -> state 6.
                    const std::uint32_t oc = own_claims(w, b);
                    if ((oc & 0x80u) != 0 || ((oc & 0x20u) != 0 && !mounted)) {
                        m.state = 1;
                    } else {
                        MoverPos6 v92 = mover_narrow(xp);
                        if (e4 || w.arrival_5F5BE0(v92, m.target)) {
                            park_here(m, w, m.target, v92, e4 ? 0x2F0 : 0x2EF);
                            m.state = 6;
                        } else {
                            m.state = 1;
                        }
                    }
                    break;
                }
                case 6:
                    m.state = 0;
                    break;
                default:
                    break;
                }
                if (route) {
                    MoverPos6 v94;
                    if (!e4) {
                        // LABEL_116.
                        if (mounted) {
                            MoverPos6 v92 = mover_narrow(xp);
                            if (w.arrival_5F5BE0(v92, m.target)) {
                                own_and(w, b, ~0x40u);
                                own_and(w, b, ~0x20u);
                                m.target = v92;
                                budget = 0;
                                w.set_arrived();
                                w.notify_riders();
                                break;   // -> L214
                            }
                            v94 = m.target;
                            if (v94.col == 0xFFFF && v94.row == 0xFFFF) return -1;   // no L214
                        } else {
                            // draw targets until both axes differ from +4 and the
                            // target cell holds no +0x2C bits 5-7. No round cap (retail's).
                            int draws = 0;
                            for (;;) {
                                if (mover_spin_hit(draws, "0x6121F0 L544", m, xp)) return 0;
                                v94 = w.pick_lane_point(b.pos);
                                MoverPos6 v92;
                                bool flag = false;
                                w.resolve_6161E0(v94, v92, flag, 1);
                                v94 = v92;
                                std::uint8_t ty = 0;
                                const std::uint32_t* c = cell_at(w, v92, ty);
                                if (b.pos.col == v94.col) continue;
                                if (b.pos.row == v94.row || !c || (*c & 0xE0u) != 0) continue;
                                break;
                            }
                        }
                    } else {
                        v94 = m.target;   // LABEL_195
                    }
                    // (the v97 heading there is a dead store): route from
                    // the car to v94 (0x618360); a held own cell sends the state to 4.
                    const MoverPos6 v92 = mover_narrow(xp);
                    w.build_route_618360(m, v92, v94);
                    if ((own_claims(w, b) & 0x80u) != 0) m.state = 4;
                }
                break;
            }
            case 2:
                // L626: 0x6177A0 on the record's object. Not retail: when the list stays empty the
                // budget is spent (retail's loop would spin; 0x6177A0 only acts on a kind-0 head).
                w.errand_6177A0(m);
                if (m.nodes.empty()) budget = 0;
                break;
            case 3: {
                // follow the record's vehicle: a route from our lane point to its lane
                // point (0x5F2F60), a U_TURN where the planner ended off its cell, then a copy of
                // its list (0x5F7E30).
                if (m.nodes.empty() || m.nodes.front().kind != 0) {
                    budget = 0;
                    break;
                }
                MoverPos6 v92 = b.pos;
                int dx = 0, dy = 0;   // retail leaves v97 unset on other codes
                switch (w.cell_code(static_cast<std::int16_t>(b.pos.col), static_cast<std::int16_t>(b.pos.row))) {
                case 0: case 8: v92.sx = 72; dy = 1; break;
                case 1: case 9: v92.sx = 24; dy = -1; break;
                case 2: case 10: v92.sy = 72; dx = -1; break;
                case 3: case 11: v92.sy = 24; dx = 1; break;
                default: break;
                }
                MoverPos6 opos;
                int ocode = -1;
                std::vector<MoverNode> onodes;
                if (!w.errand_vehicle(opos, ocode, onodes)) {
                    budget = 0;   // not retail: the record always names a vehicle
                    break;
                }
                MoverPos6 v94 = opos;
                switch (ocode) {
                case 0: case 8: v94.sx = 72; break;
                case 1: case 9: v94.sx = 24; break;
                case 2: case 10: v94.sy = 72; break;
                case 3: case 11: v94.sy = 24; break;
                default: break;
                }
                w.plan_5F2F60(m, v92, v94, 0, dx, dy);
                if (opos.col != v94.col || opos.row != v94.row) {
                    MoverNode u;
                    u.kind = 1;
                    u.word8 = data::kScriptUTurn;
                    u.pos = v94;
                    m.nodes.push_back(u);
                    v96k = 1;
                }
                mover_append_nodes(m, onodes);
                break;
            }
            default:
                budget = 0;   // not retail: errand 1 / >4 with an empty list would spin
                break;
            }
        }
        // (LABEL_214): same cell -> only the subs; else clear the nibble, move (vt+4),
        // rebuild the lookahead (both skipped for a kind-2 or no v96), and an unmounted car not of
        // class 8 draws rand(0x2F1) (& 0x3F == 0 calls 0x618D50, an empty stub).
        if (static_cast<std::int16_t>(b.pos.col) == xp.col && static_cast<std::int16_t>(b.pos.row) == xp.row) {
            b.pos.sx = static_cast<std::int8_t>(xp.sx);
            b.pos.sy = static_cast<std::int8_t>(xp.sy);
        } else {
            const bool lk = v96k >= 0 && v96k != 2;
            if (lk) mover_claim_clear(m, w, static_cast<std::int16_t>(b.pos.col), static_cast<std::int16_t>(b.pos.row));
            b.pos = mover_narrow(xp);
            w.set_pos(b.pos);
            if (lk) b.leader = mover_build_lookahead(m, w, static_cast<std::int16_t>(b.pos.col), static_cast<std::int16_t>(b.pos.row), b.pos.sx, b.pos.sy);
            if ((m.flags54 & 4u) == 0 && b.cls != 8) (void)w.rand(0x2F1);
        }
    }
    return budget;
}

}  // namespace goc::core
