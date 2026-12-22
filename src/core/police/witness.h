// The MOBILE-layer witness machinery (G18, 9.3): the tag-15 business keeper's witness
// memory, its one-slot interaction mailbox and the 64-tick prune/deliver
// cadence, the per-person "seen by gang" bytes and the gang witness
// counters, plus the vt+0x64 valueScore price pair.
// Retail, per class:
// - MOBILE (the concrete tag-15 marker — the recode keeps it cell-hosted on
//   the business MASTER cell, so its memory lives here keyed by that cell):
//     +0x28 bits 5-6 witness count, +0x2C..+0x38 the slots (four dwords: the
//     count is a 2-bit field, so a fourth record writes +0x38 and the count
//     wraps to 0 — 0x5A3C90's `(+0x28 & 0x60) < 0x80` guard is always true),
//     +0x51 the 2-bit gang code per slot, +0x44 the tick byte (init2 0x5A2CD0
//     rolls rand & 0xFF), +0x48/+0x4C the pending interaction.
//   Update 0x5A40A0: ++tick; every 64th: vt+0x48 prune 0x5A3F10 then vt+0x58
//     deliver 0x5A3C70 (-> vt+0x5C onInteraction 0x5A3C90).
//   Weekly 0x5A40E0: +0x51 = 0, +0x48 = 0, count = 0 (NO vt+0x94 notices).
// - The broadcast: a moving gangster's Update (0x6F22D0 @0x6F258F, the
//   judge 0x425A90 / police 0x516A70 the same) calls vt+0x88 0x5DD630 on a
//   cell change: radius 1, code 9, mask 1 (building cells), now = 0 — so
//   deliverToCell 0x5DD420 SETS the pending slot (vt+0x60 0x5A40C0) of every
//   building occupant and of the cell's vt+0xA8 occupier. One slot, lossy:
//   the last writer before the 64-tick boundary wins.
// - onInteraction 0x5A3C90 code 9 (src tags 28/29/31 only): the stealth byte
//   roll (rand & 0xFF) > src+0xB0; src standing ON the keeper's home cell of
//   a type 3/9 business whose racket owner (vt+0xB0) is not src's gang posts
//   0x481000 "I've just seen X moving round here!" into the owner's inbox;
//   then, when src is not yet in the slots (vt+0x40), the same business test
//   records him: +0x51 |= owner << 2*count, slot[count] = src, ++count,
//   src vt+0x98(owner), 1 in 7 (rand % 7) also names src to the owner
//   (0x4077C0 -> 0x4615A0), and the 0x481000 post.
// - prune 0x5A3F10: a null / dead / >3-cells-away (0x5A4000) slot is
//   dropped: src vt+0x94(its 2-bit code), memcpy the tail down (the old last
//   dword stays), shift the +0x51 field, --count — and the loop index still
//   advances (a shifted-in slot is skipped until the next prune; kept).
// - the gangster pair 0x462720 vt+0x98(g) / 0x462620 vt+0x94(g): the CIV16
//   byte +0x5C+g := 166 (0x5D24F0; the drop side is a nullsub), gang[g]
//   +0x520 ±1, and +0x524 ±1 when his +0x98 territory byte == g.
//   0x462820 (every 64 ticks from Person_Update 0x460AE0) re-derives +0x98
//   and moves the +0x524 count when the byte changes and +0x5C+g is set.
// Reductions (documented, not guessed):
// - (round 11): the stealth gate (rand & 0xFF) and the 1-in-7 naming
//   (rand % 7) are draws on the shared stream when World hands the keepers' pass its rng (a
//   probe without one keeps the FNV chain over (src id, marker cell, the sim tick)); the
//   keeper's tick phase is still (cell index * 37) & 63 instead of init2's rand & 0xFF (the
//   byte is rolled when the keeper is made and read from the scenario's M base: not parsed,
//   not saved);
// - the person-side mailboxes are not modeled: code 9 is a no-op on every
//   person class's onInteraction, so only the keepers' slots matter here;
// - 0x481000's AI-gang inbox copies are not composed (the TelegramFeed is
//   the human reader's inbox): nothing reads an AI gang's inbox (1d:
//   every access to city+0x24D4 is a builder, the +0x90 flag, the ctor store,
//   the 0x24D0 copy or the weekly purge; the record serial is read only by the
//   builders / 0x47FD80 / the dedupe 0x481E20), so dropping them is no-op;
// - the 0x462820 cadence uses the entity index as the 64-tick phase.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/rng/rng.h"
#include "data/xtx/constants.h"

namespace goc::core {

struct GangDef;
class JusticeSystem;

// The MOBILE layer of one tag-15 keeper (byte offsets in comments).
struct MarkerWitness {
    std::array<std::uint32_t, 4> slot{};   // +0x2C..+0x38: entity index + 1
    std::uint8_t count = 0;                // +0x28 bits 5-6 (0..3, wraps)
    std::uint8_t gang_bits = 0;            // +0x51 (2 bits per slot)
    std::uint8_t tick = 0;                 // +0x44
    std::uint32_t pending1 = 0;            // +0x48 (entity index + 1)
    std::uint8_t pending_code = 0;         // +0x4C
    bool idle() const {   // nothing to serialize (tick is derived)
        return count == 0 && gang_bits == 0 && pending1 == 0 &&
               pending_code == 0 && slot == std::array<std::uint32_t, 4>{};
    }
    // vt+0x40 0x5A4060: linear scan of the first `count` slots.
    bool is_witness_of(std::uint32_t idx1) const {
        for (std::uint8_t i = 0; i < count; ++i)
            if (slot[i] == idx1) return true;
        return false;
    }
};

// One 0x481000 post (the owner gang's inbox) produced by a keeper.
struct WitnessPost {
    std::uint32_t src_index1 = 0;   // the seen gangster
    int owner_gang = -1;            // the inbox (racket owner)
    std::size_t cell_index = 0;     // the keeper's business master cell
};

class WitnessSystem {
public:
    static constexpr std::uint8_t kSeenByte = 166;   // 0x5D24F0 (0xA6)
    static constexpr int kPruneCells = 3;            // 0x5A4000

    void clear() {
        keepers_.clear();
        prev_cell_.clear();
        serial_ = 0;
    }
    // Keeper memory for the master cell `cell_index` (lazily sized).
    MarkerWitness& keeper(std::size_t cell_index);
    const std::vector<MarkerWitness>& keepers() const { return keepers_; }
    std::vector<MarkerWitness>& keepers_mutable() { return keepers_; }
    // The per-gangster previous-cell latch of the cell-change broadcast
    // (packed row<<16|col; a man joins the latch at his current cell, S25).
    // Serialized (GOCS v47) so a load does not re-fire every gangster's entry
    // broadcast.
    std::vector<std::uint32_t>& prev_cell() { return prev_cell_; }
    const std::vector<std::uint32_t>& prev_cell() const { return prev_cell_; }

    // One heavy (person-brain) tick: the gangsters' cell-change broadcasts
    // (code 9 into the keepers' mailboxes), the 0x462820 territory pass on
    // its 64-tick phase, then every keeper's 0x5A40A0 Update. The heavy-tick
    // serial (serial()) salts the hash and phases 0x462820. Posts for
    // `human_gang` go to `posts`; AI-owner posts are only counted.
    void tick(EntityStore& entities, const CityGrid& grid,
              std::vector<GangDef>& gangs, int human_gang,
              std::vector<WitnessPost>& posts, IRng* rng = nullptr);
    // S2 / tick() as the three places retail runs it. begin_tick: the
    // serial. keeper_pass: the keepers' vt+0x4C (list +0x27C, ahead of every person's update). gangster_tail:
    // one gangster's own update tail (`moved` = his move step changed his cell). With `rng` the stealth gate
    // (0x5A3C90 rand & 0xFF) and the 1-in-7 naming (rand % 7) are draws on the shared stream.
    void begin_tick(EntityStore& entities);
    void keeper_pass(EntityStore& entities, const CityGrid& grid, std::vector<GangDef>& gangs, int human_gang,
                     std::vector<WitnessPost>& posts, IRng* rng,
                     const std::vector<std::size_t>* occupied = nullptr);
    void gangster_tail(std::size_t i, bool moved, EntityStore& entities, const CityGrid& grid,
                       std::vector<GangDef>& gangs);
    std::uint64_t serial() const { return serial_; }
    void set_serial(std::uint64_t s) { serial_ = s; }
    // 0x5A40E0's witness half on every keeper (the weekly entity sweep's
    // vt+0x50 walk): slots/codes/pending cleared, no notices.
    void weekly_reset();

    // ---- the per-class bodies (exposed for the pins) ---------------------
    // 0x5A40C0 setPending (the keeper is never dead; src != keeper holds).
    static void set_pending(MarkerWitness& m, std::uint32_t src1,
                            std::uint8_t code) {
        m.pending1 = src1;
        m.pending_code = code;
    }
    // 0x5A3F10 against the keeper standing at (col,row).
    static void prune(MarkerWitness& m, int col, int row,
                      EntityStore& entities, std::vector<GangDef>& gangs);
    // 0x5A3C90 code 9 for the keeper of master cell `cell_index`.
    void on_gangster_seen(MarkerWitness& m, std::size_t cell_index,
                          const Cell& home, std::uint32_t src1,
                          EntityStore& entities, std::vector<GangDef>& gangs,
                          std::uint64_t tick, int human_gang,
                          std::vector<WitnessPost>& posts, IRng* rng = nullptr);
    // The gangster pair 0x462720 / 0x462620 (vt+0x98 / vt+0x94).
    static void on_witnessed(Entity& src, int g, std::vector<GangDef>& gangs);
    static void on_witness_cleared(const Entity& src, int g,
                                   std::vector<GangDef>& gangs);
    // 0x462820: re-derive +0x98 and move the +0x524 count.
    static void territory_update(Entity& e, const CityGrid& grid,
                                 std::vector<GangDef>& gangs);

private:
    std::vector<MarkerWitness> keepers_;   // by grid cell index
    std::vector<std::uint32_t> prev_cell_; // by entity index
    std::uint64_t serial_ = 0;             // heavy ticks seen (GOCS v47)
};

// ---- vt+0x64 valueScore --------------------------
// 0x5DD7C0 — the CIV16 price (every person class but police 0x51B290 /
// walker25 0x702F30, which take their own POLICE / REPORTER pair): a witness (+0x64 bit 0x10000 — the recode reads "named
// in a live crime's witness list", the precedent) of a crime the police
// (0x407329) or FBI (0x403C24) docket holds, for a valid gang (0x405FE7):
//   PEOPLE_CASE base + mult * (crime+0x24 + resistance(g)) / 510;
// otherwise PEOPLE base + mult * resistance(g) / 255, resistance = 0x5A4400
// (h - f + 256) >> 1.
int value_score_person(const Entity& person, std::uint32_t person_index1,
                       int gang, const JusticeSystem* justice,
                       const data::GameConstants* k,
                       const std::vector<Entity>* all = nullptr);
// 0x5A45B0 — the MOBILE price (the tag-15 keeper): the +0x24 bit-15 case
// arm reads no recode state (the keeper is cell-hosted; a crime naming it
// as a witness has no record), so it prices OWNER base + mult *
// u8((h - f + 256) >> 1) / 255 from the keeper's cell attitude bytes.
int value_score_keeper(const Cell& keeper_cell, int gang,
                       const data::GameConstants* k);

}  // namespace goc::core
