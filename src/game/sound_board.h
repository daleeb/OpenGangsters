// Retail's SoundMgr event-node list and the per-def instance
// manager, as a pure model (no World, no audio device): the service feeds it requests and the
// director plays what it starts.
//
//   * One node per (kind, key, slot) - the 0x38-byte event record of 0x6A7B50: an owner's slot
//     (+40 owner, +9 slot), a cell (+48), an ambient emitter or a one-shot command.
//   * request() = 0x6AB330 (owner rows) / 0x6AB3E0 (cell rows): the period gate on the shared
//     100 ms roll, the priority byte (0xFF when culled), refuse while the slot plays (ev+10
//     bit 0), else bit 2 (start pending), bit 3 for a looping def, ev+52 = def.
//   * resolve() = 0x6A8580 continuity + 0x6A78C0 sort (priority byte ascending, ties louder
//     first) + 0x6A86A0 promote: at most `voice_cap` (Sound.dat header +36 = 5) nodes play;
//     a pending node past the cap waits; a playing loop past the cap or culled is stopped, a
//     playing one-shot is released (its instance bit freed, the buffer plays out).
//   * alloc / release = 0x6AA940 / 0x6AAA50 / 0x6A84B0: each def has `+13 + 1` instances,
//     the lowest free bit is taken, none free -> the node stays pending.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "assets/sound_dat.h"

namespace goc::game {

// 0x6A83D0: the number of event slots an owner gets, by its +0x0A class byte.
inline int sound_slot_count(int raw_tag) {
    switch (raw_tag) {
        case 8:
        case 9: return 2;                   // tram, train head
        case 10:
        case 12: return 1;                  // carriage, van
        case 13: return 3;                  // car
        default: break;
    }
    if (raw_tag >= 16 && raw_tag <= 34) return 1;   // the person classes
    return 0;                                       // classes 1-3, 4-7, 11, 14, 15, 35 and up
}

// The shipped Sound.dat's def rows (priority +12, instances +13 + 1, loop +14, period +32, byte
// length +4), for a service running without the file (a bare service in a test, a missing
// install): the board then reads the same rules the file carries.
struct ShippedDef {
    int prio, instances, loop, period, length;
};
inline constexpr ShippedDef kShippedDefs[75] = {
    {5, 3, 1, 0, 114406}, {6, 2, 0, 120, 43020}, {5, 3, 1, 0, 19928}, {5, 3, 1, 0, 42784},
    {5, 1, 0, 70, 27340}, {5, 1, 0, 0, 120952}, {5, 1, 1, 0, 94248}, {7, 2, 0, 50, 103492},
    {7, 2, 0, 50, 67836}, {7, 2, 0, 50, 46964}, {7, 2, 0, 50, 52182}, {7, 2, 0, 50, 15382},
    {8, 2, 0, 50, 44796}, {8, 2, 0, 50, 40744}, {5, 1, 0, 0, 88546}, {6, 1, 0, 80, 50970},
    {6, 1, 0, 60, 60770}, {5, 1, 0, 0, 51330}, {5, 1, 0, 0, 97472}, {4, 2, 0, 0, 78238},
    {4, 2, 0, 0, 35348}, {4, 2, 0, 0, 42120}, {8, 2, 1, 0, 36188}, {8, 2, 1, 0, 110646},
    {8, 2, 1, 0, 81060}, {8, 2, 1, 0, 29160}, {8, 2, 0, 5, 13438}, {8, 2, 1, 0, 28404},
    {8, 2, 1, 0, 236802}, {8, 2, 1, 0, 7014}, {8, 2, 1, 0, 21622}, {8, 2, 1, 0, 7210},
    {8, 2, 1, 0, 43036}, {8, 2, 1, 0, 43020}, {8, 2, 1, 4, 12542}, {8, 2, 1, 0, 308570},
    {8, 2, 1, 0, 39246}, {8, 2, 1, 0, 292004}, {0, 1, 1, 0, 726}, {1, 3, 0, 0, 72344},
    {1, 3, 0, 0, 72344}, {2, 3, 0, 0, 15992}, {2, 3, 1, 0, 3368}, {2, 3, 0, 0, 24746},
    {2, 3, 0, 0, 15586}, {2, 3, 0, 0, 17816}, {3, 3, 1, 0, 96220}, {2, 3, 0, 0, 63462},
    {2, 3, 0, 0, 8626}, {2, 3, 0, 0, 25220}, {2, 3, 0, 0, 24182}, {3, 3, 0, 0, 16680},
    {3, 3, 0, 0, 37330}, {3, 3, 0, 0, 19602}, {3, 3, 0, 0, 21986}, {3, 3, 0, 0, 57318},
    {3, 3, 0, 0, 17438}, {3, 3, 0, 0, 19722}, {3, 3, 0, 0, 28544}, {2, 3, 0, 0, 180632},
    {2, 3, 1, 0, 3610}, {2, 3, 0, 0, 25776}, {2, 3, 0, 0, 11876}, {2, 3, 0, 0, 726},
    {2, 3, 0, 0, 11940}, {2, 3, 0, 0, 16586}, {2, 3, 0, 0, 17438}, {2, 3, 0, 0, 24560},
    {2, 3, 0, 0, 18560}, {4, 3, 1, 0, 89964}, {8, 2, 1, 0, 25074}, {8, 2, 1, 0, 86392},
    {8, 2, 0, 70, 88034}, {8, 2, 1, 0, 88674}, {1, 3, 0, 0, 77100},
};

struct SoundNode {
    enum class Kind : std::uint8_t { Owner, Cell, Ambient, Command };
    enum : std::uint8_t {
        kPlaying = 1,   // ev+10 bit 0
        kPending = 4,   // start requested
        kLoop = 8,      // the def loops
        kLatch = 0x10,  // one-shot latch (the dying cry)
        kBurst = 0x20,  // the tommy burst latch
    };
    Kind kind = Kind::Owner;
    std::uint32_t key = 0;       // entity index, cell index, emitter, command serial
    std::uint8_t slot = 0;       // ev+9
    std::uint8_t prio = 0xFF;    // ev+8: the def's priority byte, 0xFF = culled / refused
    std::uint8_t flags = 0;      // ev+10
    int vol = 0;                 // ev+12: attenuated volume (louder wins a priority tie)
    int def = -1;                // ev+52
    int inst = -1;               // the instance the voice plays on (ev+14)
    float left = 1.0f, right = 1.0f, freq = 1.0f;   // resolved gains / doppler ratio
    int x = 0, y = 0;            // world px
    int dist = 0;
    double end_s = 0.0;          // a one-shot's voice ends at this clock time
    bool combat = false;         // label for the jukebox request
    int base_vol = -1;           // a command's base volume (after the combat offset)
    int prev_dist = -1;          // doppler memory (0x6AABD0)
    double deadline_s = 0.0;     // a command's own end (0x6AB6B0 +36 = now + a6), 0 = none
    bool started_once = false;   // a command whose voice has started (+33): it dies when it ends
    const char* what = "";       // debug label
    bool sticky = false;         // commands live on their own (not rebuilt from the world)
    bool seen = false;
    bool started_now = false;    // started by this resolve (the service plays it)
    std::uint32_t id() const {   // the stoppable voice key (non-zero)
        return ((key + 1u) << 4) | (static_cast<std::uint32_t>(kind) << 2) | (slot & 3u);
    }
    bool playing() const { return (flags & kPlaying) != 0; }
    bool loops() const { return (flags & kLoop) != 0; }
};

class SoundBoard {
public:
    void set_dat(const assets::SoundDat* d) {
        dat_ = d;
        if (d != nullptr) {
            cap_ = static_cast<int>(d->header().voice_cap);
            window_cols_ = static_cast<int>(d->header().window_cols);
            window_rows_ = static_cast<int>(d->header().window_rows);
            res_.assign(d->size(), Res{});
        }
    }
    int voice_cap() const { return cap_; }
    int window_cols() const { return window_cols_; }
    int window_rows() const { return window_rows_; }
    void set_voice_cap(int c) { cap_ = c; }
    const assets::SoundDat* dat() const { return dat_; }

    // Everything gone (0x6ABA70: the rebuild re-creates every node with clear flags).
    void clear() {
        nodes_.clear();
        for (Res& r : res_) r = Res{};
    }

    // ---- def data --------------------------------------------------------------------------
    // Without a Sound.dat the shipped file's own rows stand (kShippedDefs); a def past them reads
    // priority 8, three instances, a one-shot.
    bool valid_def(int def) const {
        if (dat_ == nullptr) return def >= 0;
        return def >= 0 && dat_->valid_clip(static_cast<std::size_t>(def));
    }
    static const ShippedDef* shipped(int def) {
        return def >= 0 && def < 75 ? &kShippedDefs[def] : nullptr;
    }
    int def_priority(int def) const {
        if (dat_ != nullptr) return valid_def(def) ? clip(def).priority() : 8;
        const ShippedDef* d = shipped(def);
        return d != nullptr ? d->prio : 8;
    }
    int def_instances(int def) const {
        if (dat_ != nullptr) return valid_def(def) ? clip(def).instances() : 3;
        const ShippedDef* d = shipped(def);
        return d != nullptr ? d->instances : 3;
    }
    bool def_loops(int def) const {
        if (dat_ != nullptr) return valid_def(def) ? clip(def).loops() : false;
        // "Without the file the old loops stand" (clip_loops): the slot-0 one-shot defs of
        // the vehicle / siren / train rows (5, 14, 17, 18) loop in a bare service.
        if (def == 5 || def == 14 || def == 17 || def == 18) return true;
        const ShippedDef* d = shipped(def);
        return d != nullptr && d->loop != 0;
    }
    int def_period(int def) const {
        if (dat_ != nullptr) return valid_def(def) ? clip(def).period : 0;
        const ShippedDef* d = shipped(def);
        return d != nullptr ? d->period : 0;
    }
    double def_len_s(int def) const {
        if (dat_ != nullptr) {
            if (!valid_def(def)) return 0.0;
            return static_cast<double>(clip(def).pcm.size()) / std::max(1, dat_->sample_rate());
        }
        return 0.0;   // no file, no length: a one-shot frees its slot at once (the old clip_len_s)
    }
    int in_use(int def) const {
        return def >= 0 && static_cast<std::size_t>(def) < res_.size() ? res_[def].in_use : 0;
    }

    // ---- the per-update cycle ----------------------------------------------------------------
    // 0x6A84B0 (release): a playing one-shot whose buffer ended clears bit 0 and frees its
    // instance. Then every non-sticky node is marked unseen; touch() re-marks the listed ones.
    void begin(double now_s) {
        now_ = now_s;
        for (SoundNode& n : nodes_) {
            if (n.playing() && !n.loops() && now_ >= n.end_s) {
                free_inst(n);
                n.flags = static_cast<std::uint8_t>(n.flags & ~SoundNode::kPlaying);
            }
            if (!n.sticky) n.seen = false;
            n.started_now = false;
        }
    }
    // Capacity for `n` more nodes, grown geometrically. touch() can append, so a caller that
    // holds several nodes at once makes room first: no touch() then moves the ones it holds.
    void make_room(std::size_t n) {
        if (nodes_.capacity() - nodes_.size() < n)
            nodes_.reserve(std::max(nodes_.capacity() * 2, nodes_.size() + n));
    }
    // The node of (kind, key, slot), created on first sight (0x6A7B50), marked listed.
    SoundNode& touch(SoundNode::Kind kind, std::uint32_t key, std::uint8_t slot, int x, int y) {
        SoundNode* n = find(kind, key, slot);
        if (n == nullptr) {
            nodes_.emplace_back();
            n = &nodes_.back();
            n->kind = kind;
            n->key = key;
            n->slot = slot;
        }
        n->x = x;
        n->y = y;
        n->seen = true;
        return *n;
    }
    SoundNode* find(SoundNode::Kind kind, std::uint32_t key, std::uint8_t slot) {
        for (SoundNode& n : nodes_)
            if (n.kind == kind && n.key == key && n.slot == slot) return &n;
        return nullptr;
    }
    const SoundNode* find(SoundNode::Kind kind, std::uint32_t key, std::uint8_t slot) const {
        for (const SoundNode& n : nodes_)
            if (n.kind == kind && n.key == key && n.slot == slot) return &n;
        return nullptr;
    }

    // 0x6AB330 (owner rows) and 0x6AB3E0 (cell rows). `audible` is 0x6A99B0's result: the
    // distance is within the def's max (the node's vol / pan are already written by the
    // caller). Returns true when the request set the node pending.
    //   cell == true: 0x6AB3E0 changes nothing on a playing node (and has no early return).
    bool request(SoundNode& n, int def, bool audible, std::uint32_t roll) {
        if (!valid_def(def)) return false;
        const int period = def_period(def);
        if (period != 0 && roll % static_cast<std::uint32_t>(period) != 0) {
            n.prio = 0xFF;
            return false;
        }
        n.prio = audible ? static_cast<std::uint8_t>(def_priority(def)) : std::uint8_t{0xFF};
        if (n.prio == 0xFF) return false;
        if (n.playing()) return false;   // a slot that plays refuses every def
        n.flags = static_cast<std::uint8_t>(n.flags | SoundNode::kPending);
        if (def_loops(def)) n.flags = static_cast<std::uint8_t>(n.flags | SoundNode::kLoop);
        else n.flags = static_cast<std::uint8_t>(n.flags & ~SoundNode::kLoop);
        n.def = def;
        return true;
    }

    // 0x4017AD / 0x6AAA50: stop the node's voice (Stop + rewind), free its instance.
    void stop(SoundNode& n) {
        if (n.playing()) free_inst(n);
        n.flags = static_cast<std::uint8_t>(n.flags & ~(SoundNode::kPlaying | SoundNode::kPending));
    }

    // 0x6A8580 + 0x6A78C0 + 0x6A86A0. Unlisted nodes are dropped (a loop is stopped, a one-shot
    // releases its instance and plays out), then the sorted list is walked against the cap.
    void resolve() {
        for (SoundNode& n : nodes_) {
            if (n.seen) continue;
            if (n.playing()) {
                if (n.loops()) stop(n);
                else free_inst(n);
            }
        }
        nodes_.erase(std::remove_if(nodes_.begin(), nodes_.end(),
                                    [](const SoundNode& n) { return !n.seen; }),
                     nodes_.end());
        std::vector<SoundNode*> order;
        order.reserve(nodes_.size());
        for (SoundNode& n : nodes_) order.push_back(&n);
        std::stable_sort(order.begin(), order.end(), [](const SoundNode* a, const SoundNode* b) {
            if (a->prio != b->prio) return a->prio < b->prio;   // 0xFF last
            return a->vol > b->vol;                              // louder first
        });
        int counted = 0;
        std::size_t k = 0;
        for (; k < order.size() && counted < cap_; ++k) {
            SoundNode& n = *order[k];
            if (n.prio == 0xFF) {
                if (n.playing()) {
                    if (n.loops()) stop(n);
                    else release(n);
                }
            } else if ((n.flags & SoundNode::kPending) != 0) {
                if (start(n)) ++counted;
            } else if (n.playing()) {
                ++counted;   // refresh (the service re-reads gains / doppler)
            }
        }
        for (; k < order.size(); ++k) {   // past the cap
            SoundNode& n = *order[k];
            if (!n.playing()) continue;
            if (n.loops()) stop(n);
            else release(n);
        }
    }

    // 0x6AB6B0: a one-shot command object (class 0x26): pending at once, its priority fixed by
    // the caller (7 for the combat one-shots), alive until its voice ends.
    SoundNode& add_command(std::uint32_t serial, int def, std::uint8_t prio, int x, int y) {
        nodes_.emplace_back();
        SoundNode& n = nodes_.back();
        n.kind = SoundNode::Kind::Command;
        n.key = serial;
        n.def = def;
        n.prio = prio;
        n.x = x;
        n.y = y;
        n.sticky = true;
        n.seen = true;
        n.flags = SoundNode::kPending;
        if (def_loops(def)) n.flags = static_cast<std::uint8_t>(n.flags | SoundNode::kLoop);
        return n;
    }

    // A command (or any sticky node) that is over.
    void drop_dead_commands() {
        nodes_.erase(std::remove_if(nodes_.begin(), nodes_.end(),
                                    [](const SoundNode& n) {
                                        return n.sticky && n.started_once && !n.playing();
                                    }),
                     nodes_.end());
    }

    std::vector<SoundNode>& nodes() { return nodes_; }
    const std::vector<SoundNode>& nodes() const { return nodes_; }
    std::size_t playing_count() const {
        std::size_t c = 0;
        for (const SoundNode& n : nodes_)
            if (n.playing()) ++c;
        return c;
    }

private:
    struct Res {
        int in_use = 0;
        std::uint32_t mask = 0;
    };
    const assets::SoundClip& clip(int def) const { return dat_->clip(static_cast<std::size_t>(def)); }

    // 0x6AA940 AllocVoice: the lowest clear bit while in-use < +13 + 1.
    int alloc_inst(int def) {
        if (def < 0) return -1;
        if (static_cast<std::size_t>(def) >= res_.size()) {
            if (dat_ != nullptr) return -1;
            res_.resize(static_cast<std::size_t>(def) + 1);
        }
        Res& r = res_[static_cast<std::size_t>(def)];
        const int n = def_instances(def);
        if (r.in_use >= n) return -1;
        for (int b = 0; b < n && b < 32; ++b) {
            if ((r.mask & (1u << b)) == 0) {
                r.mask |= 1u << b;
                ++r.in_use;
                return b;
            }
        }
        return -1;
    }
    void free_inst(SoundNode& n) {
        if (n.def < 0 || n.inst < 0 || static_cast<std::size_t>(n.def) >= res_.size()) return;
        Res& r = res_[static_cast<std::size_t>(n.def)];
        if ((r.mask & (1u << n.inst)) != 0) {
            --r.in_use;
            r.mask &= ~(1u << n.inst);
        }
    }
    // A one-shot culled / past the cap: the bit is freed, the buffer is not stopped.
    void release(SoundNode& n) {
        free_inst(n);
        n.flags = static_cast<std::uint8_t>(n.flags & ~SoundNode::kPlaying);
    }
    // 0x6AABD0 on a pending node: AllocVoice; on failure the pending bit stays.
    bool start(SoundNode& n) {
        const int inst = alloc_inst(n.def);
        if (inst < 0) return false;
        n.inst = inst;
        n.flags = static_cast<std::uint8_t>((n.flags & ~SoundNode::kPending) | SoundNode::kPlaying);
        n.end_s = now_ + def_len_s(n.def);
        n.started_now = true;
        n.started_once = true;
        return true;
    }

    const assets::SoundDat* dat_ = nullptr;
    int cap_ = 5;
    int window_cols_ = 20, window_rows_ = 20;
    double now_ = 0.0;
    std::vector<SoundNode> nodes_;
    std::vector<Res> res_;
};

}  // namespace goc::game
