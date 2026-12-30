// (Gap 2, main's ruling): the gang-occupant claim arms of the cell occupier
// setter 0x525710 (cell vt+0xAC).
#pragma once

#include "core/entity/entity.h"
#include "core/map/city_grid.h"

namespace goc::core {

// Retail's install arm for a class-28/31 occupier (the gang +0x84 & 0x1F) or a class-30
// GangCommand (+0xF8) steps the cell's block claim byte +0x6A+g up (0x525710 L637 / L678)
// and sets the gang's +0x54C bit (0x405420 -> 0x411E80); the teardown arm steps it down
// (L155 / L184) and clears the bit when the byte reaches 0 (0x40200E -> 0x411EC0). The
// recode's claimed_blocks counts the blocks whose byte is above 0, which is the bit, so one
// step per change of the cell's gang host (Cell::runner_gang) carries both. A change from
// gang a to gang b is a's teardown and b's install; no change steps nothing (a new manager
// stationed on a gang's own cell, a host that stays).

// The racket setter 0x526570 (cell vt+0xB4, thunk 0x406393, the same slot in all ten
// racket-carrying cell vtables), step for step. Old owner (+0x30 != 0, @0x52657C): vt+0x98
// (0x5256C0, its known bit) and the block claim byte -1 (@0x5265E4; the territory bit at 0 via
// 0x40200E -> 0x411EC0). Then vt+0x9C (@0x5267A5, 0x527910 = `and [ecx+28h], 0FFFFFFF0h`)
// UNCONDITIONALLY, with or without an old owner: every gang's known bit goes. Then +0x30 := a2,
// and for a new owner vt+0xA4(g, 0), vt+0x94(g) (0x5256E0, the owner's known bit) and the claim
// +1 (@0x52682A; 0x405420 -> 0x411E80). g < 0 is the teardown (a2 = 0). It writes no tier and no
// demand (callers: the tier stamp, the demand word) and reveals no other cell. The
// +0x21C list unlink / push (type 3 / 9) is not modelled: the recode derives the lists.
inline void set_racket_owner(CityGrid& grid, Cell& m, int g) {
    if (m.racket_gang >= 0) {
        if (!grid.fix_original_bugs()) conceal_cell_from_gang(m, m.racket_gang);
        grid.step_block_claim(m.fine_col, m.fine_row, m.racket_gang, -1);
    }
    if (!grid.fix_original_bugs()) m.known_mask = 0;   // vt+0x9C = 0x527910 @0x5267A5
    m.racket_gang = static_cast<std::int8_t>(g >= 0 && g < kMaxGangs ? g : -1);
    if (m.racket_gang < 0) return;
    set_gang_nibble(m, g, 0);   // Y3: 0x526570 L167, vt+0xA4(new owner, 0)
    m.known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
    grid.step_block_claim(m.fine_col, m.fine_row, g, +1);
}

// (main's approval): the install arm's racket follow-up. A gang
// occupier's install (0x525710's class-28/31 arm, class-30 arm) ends
// `if (!vt+0x60(g)) vt+0xB4(command, 0)`: vt+0x60 = 0x61FCA0 is true only when the cell's
// racket owner (vt+0xB0) is gang g, and vt+0xB4 = 0x526570 is the racket setter
// (set_racket_owner). So a gang that hosts a cell holds its racket too. The tier stamp is
// the recode's (World's install_racket: the block's protection byte toward g: 0
// stays 0).
inline void host_takes_racket(CityGrid& grid, Cell& m, int g) {
    if (g < 0 || g >= kMaxGangs || m.racket_gang == g) return;
    set_racket_owner(grid, m, g);
    const auto* tiers = grid.block_prot_levels(m.fine_col / 5u, m.fine_row / 5u);
    // (lane ORD7): the raw block byte; a Zero block stays 0 (no "unset" in retail).
    m.racket_level = tiers ? (*tiers)[static_cast<std::size_t>(g)] : std::uint8_t{2};
}

// S41: 0x525710's class-15 install arm (a new keeper: the sale's vt+0xE8 =
// 0x626FA0 builds one, 0x5A1580, and installs it through vt+0xAC) ends vt+0xB4(0, 0)
// UNCONDITIONALLY (no racket test): 0x526570's teardown, which also runs vt+0x9C.
// The install tail vt+0xD8(0) and vt+0xBC(0) (@0x5261F2 / @0x526201: +0x34 := 0).
inline void keeper_install_clears_racket(CityGrid& grid, Cell& m) {
    set_vacant(m, false);   // The keeper's install, 0x525710's tail vt+0xD8(0)
    clear_gang_nibbles(m);  // Y3: a new occupier, 0x525710
    if (!grid.fix_original_bugs()) m.known_mask = 0;       // L575 vt+0x9C = 0x527910
    m.gang_tiers = 0;       // 0x525710 L132 (@0x525791) +0x3C := 0
    set_racket_owner(grid, m, -1);
    m.racket_level = 0;
    m.closed_weeks = 0;     // vt+0xBC(0) = 0x526880
}

// The block-centre reveal of 0x525710's class-28/31 and class-30 install arms
// (@0x52601B / @0x526167): the cell at (col - col%5 + 2, row - row%5 +
// 2), if its vt+0x20 is 1..10 (reveal_cell_to_gang gates 1..11, hence its own gate), gets
// vt+0x94(g), resolved to its master.
inline void reveal_block_centre_to_host(CityGrid& grid, const Cell& m, int g) {
    const std::uint32_t cc = m.fine_col - m.fine_col % 5u + 2u;
    const std::uint32_t cr = m.fine_row - m.fine_row % 5u + 2u;
    const Cell* c = grid.at(cc, cr);
    if (!c) return;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
        c = grid.at(c->master_col, c->master_row);
    if (!c || c->type < 1 || c->type > 10) return;
    reveal_cell_to_gang(grid, c->fine_col, c->fine_row, g);
}

// The claim steps of a change of the gang host without 0x525710's knownness / tail writes (the
// earlier set_gang_host body). World::release_gang_member's non-class-28 arm uses it: what
// retail's cell holds after those releases is NOT ESTABLISHED, so that arm
// keeps its behaviour and is not modelled as a 0x525710 call.
inline void drop_gang_host_claim(CityGrid& grid, Cell& m, int gang) {
    const int old = m.runner_gang;
    // A gang host's install (a new occupier object) or teardown is
    // 0x525710 with a new occupier, which writes vt+0xA4(g, 0) for g = 0..3.
    if (old != gang || gang >= 0) {
        clear_gang_nibbles(m);
        m.gang_tiers = 0;   // 0x525710 L132 (@0x525791)
    }
    if (old != gang) {
        grid.step_block_claim(m.fine_col, m.fine_row, old, -1);
        m.runner_gang = static_cast<std::int8_t>(gang);
        grid.step_block_claim(m.fine_col, m.fine_row, gang, +1);
    }
}

// S41: an install also runs the racket follow-up (host_takes_racket), also
// when the host gang stays (a new manager is a new occupier: 0x525710 returns early only
// for the same occupier object). A teardown (gang -1) leaves the racket to its caller: the
// null arm clears it (vacate_cell), a keeper install clears it (keeper_install_clears_racket).
// 0x525710 with a new occupier also writes vt+0x9C (@0x525ED5, L575: every known
// bit, the null occupier included), then the install arm's own bit (vt+0x94 @0x525FAD /
// @0x5260F8), the block-centre reveal, the racket follow-up, and the tail vt+0xD8(0) and
// vt+0xBC(0) (@0x5261F2 / @0x526201: the closure timer +0x34 := 0).
inline void set_gang_host(CityGrid& grid, Cell& m, int gang) {
    const int old = m.runner_gang;
    // A gang host's install (a new occupier object) or teardown is
    // 0x525710 with a new occupier, which writes vt+0xA4(g, 0) for g = 0..3.
    if (old != gang || gang >= 0) {
        clear_gang_nibbles(m);
        m.gang_tiers = 0;   // 0x525710 L132 (@0x525791)
        if (!grid.fix_original_bugs()) m.known_mask = 0;
    }
    if (old != gang) {
        grid.step_block_claim(m.fine_col, m.fine_row, old, -1);
        m.runner_gang = static_cast<std::int8_t>(gang);
        grid.step_block_claim(m.fine_col, m.fine_row, gang, +1);
    }
    if (gang >= 0) {
        if (gang < kMaxGangs) m.known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(gang));
        reveal_block_centre_to_host(grid, m, gang);
        host_takes_racket(grid, m, gang);
        set_vacant(m, false);   // 0x525710's install tail vt+0xD8(0) (a Lot stays vacant)
        m.closed_weeks = 0;     // vt+0xBC(0)
    }
    // 0x525710's command-list move (the old command's unlink @0x525954..,
    // the new one's append @0x52623F..; a teardown appends nothing).
    grid.note_occupier_install(m, gang);
}

// 0x525710 with a null occupier (cell vt+0xAC(0)) on
// a business master. The old occupier leaves: a class-28/31 / class-30 gang host steps the
// block claim down (the teardown arm, set_gang_host(-1)); a class-15 keeper is taken off the
// map (vt+8 = 0x5A3830). Then vt+0x9C (0x527910: +0x28 &= ~0xF, every gang's known bit) and
// the null arm: vt+0xD8(1) (+0x28 bit 4, the vacant flag), vt+0xBC(4) (+0x34 := 4,
// the closure the money tick 0x626DC0 counts down before the shop trades again) and
// vt+0xB4(0, 0) (0x526570's teardown, set_racket_owner(-1): the racket owner's claim step
// @0x5265E4, the racket cleared, @0x5264A4). The vacant flag is kept (Cell::vacant).
// The per-gang +0x40 nibbles go to 0 (vt+0xA4(g, 0)). The racket
// teardown 0x526570 leaves the demand word +0x4E alone (its only writers are the build, the
// Adjust / Increase / Extort SET, the ctor / copies and the 0x628440 reset), so it stays.
inline void vacate_cell(CityGrid& grid, Cell& m) {
    set_gang_host(grid, m, -1);
    clear_gang_nibbles(m);
    m.gang_tiers = 0;   // 0x525710 L132
    m.runner_entity = 0;
    m.occupied = 0;  m.occ_phase_set = 0;  m.occ_who = {};
    if (!grid.fix_original_bugs()) m.known_mask = 0;
    set_racket_owner(grid, m, -1);
    m.racket_level = 0;
    m.closed_weeks = 4;
    set_vacant(m, true);   // The null arm's vt+0xD8(1) (L589)
}

// B63: what the steps above add up to on every block: one claim for the gang a place is held by and one for
// the gang that has its racket. By block index, [gang].
inline std::vector<PerGang<int>> held_claims(const CityGrid& grid) {
    std::vector<PerGang<int>> n(static_cast<std::size_t>(grid.width()) * grid.height());
    for (const Cell& c : grid.cells()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const auto col = c.fine_col / 5u, row = c.fine_row / 5u;
        if (col >= grid.width() || row >= grid.height()) continue;
        auto& b = n[static_cast<std::size_t>(row) * grid.width() + col];
        const int host = c.runner_gang >= 0 ? c.runner_gang : c.premises ? c.premises->owner_gang : -1;
        if (host >= 0 && host < kMaxGangs) ++b[static_cast<std::size_t>(host)];
        const int racket = c.racket_gang;
        if (racket >= 0 && racket < kMaxGangs) ++b[static_cast<std::size_t>(racket)];
    }
    return n;
}

// The head of the business master's weekly cell tick 0x6272B0 (vt+0x18 of vt 0x780AC0, the
// rollover's 0x557A40 block walk, L433): an occupier (vt+0xA8) whose +0x24 & 0x38000000 is
// 0x10000000 (dead) or 0x18000000 (removed) is torn down, vt+0xAC(0) = 0x626F90 -> 0x525710.
// A class-28 manager killed through his Die (vt+0x30 0x4C7700) has handed the
// cell to his command at the moment of death (OrderSystem::hand_over_team), so this catches
// only the deaths that write the dead state without that Die (the verdict's removal, the card
// KILL, a direct clear): a business whose manager died so falls vacant here. The
// warehouse weekly 0x52D330 (vt 0x77F8B0) and the charity weekly 0x55F270 (vt 0x77FAC8) open
// with the same test (their vt+0xAC 0x52CFA0 / 0x55ECE0 reach 0x525710 for a master). A
// class-15 keeper's own death (0x5A3A70 -> vt+8 0x5A3830) detaches him at once, so the
// recode's keepers (cell bytes, no life state) never reach this test.
inline void weekly_dead_occupier_teardown(CityGrid& grid, const EntityStore& store) {
    const auto& all = store.all();
    for (Cell& c : grid.cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 && c.type != 9 && c.type != 6 && c.type != 7) continue;
        if (c.runner_entity == 0 || c.runner_entity > all.size()) continue;
        if (all[c.runner_entity - 1].alive) continue;
        vacate_cell(grid, c);
    }
}

}  // namespace goc::core
