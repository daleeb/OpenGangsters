#include "game/ui/book/election_report.h"

#include <algorithm>
#include <utility>

#include "core/sim/election.h"
#include "core/sim/person_identity.h"
#include "core/sim/world.h"
#include "game/app_context.h"
#include "game/playing_tables.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/book/book_paint.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"
#include "present/views/gang_text.h"

namespace goc::game::ui::book {

namespace {

std::string surname(const data::NamesDat* names, const core::Entity& e) {   // vt+0x74
    core::PersonName n;
    if (core::person_name_parts(names, e, n)) return n.sur;
    std::string fore, sur;
    core::person_display_parts(names, e.id, fore, sur);
    return sur;
}

// The original has places for four gangs, the number it knows. CHOICE: where more of them stand, the player's own
// gang keeps a place and the others go to those with the largest shares, all in the order in which they entered.
std::vector<int> shown_gang_slots(const core::World& w) {
    const auto& pol = w.politics();
    std::vector<int> slots;
    for (int s = 3; s <= core::election::kSlots; ++s)
        if (w.election_slot_gang(s) >= 0) slots.push_back(s);
    constexpr std::size_t kRoom = kElectionPlaces - 2;
    if (slots.size() <= kRoom) return slots;
    const int own = static_cast<int>(human_gang_slot(w));
    std::stable_sort(slots.begin(), slots.end(), [&](int a, int b) {
        const bool oa = w.election_slot_gang(a) == own, ob = w.election_slot_gang(b) == own;
        if (oa != ob) return oa;
        return pol.tallies[static_cast<std::size_t>(a - 1)] > pol.tallies[static_cast<std::size_t>(b - 1)];
    });
    slots.resize(kRoom);
    std::sort(slots.begin(), slots.end());
    return slots;
}

}  // namespace

// 0x6C91A0 with the names of 0x6C9560: class 21 "Judge %s" and class 32 "Mayor %s" over the surname, in the record's
// own ink (101); a gang's boss "'%s' %s", nickname and surname, in his gang's (byte_7AF9FC).
std::vector<ElectionRow> election_rows(const BookContext& bx) {
    const core::World& w = bx.app.world;
    const auto& pol = w.politics();
    std::vector<ElectionRow> out;
    if (pol.race_phase == 0) return out;
    const auto& all = w.entities().all();
    const data::NamesDat* names = playing_names(w, bx.app.assets);
    const auto add = [&](int slot, std::size_t ent, std::string name, assets::Rgba ink) {
        ElectionRow r;
        r.place = slot < 3 ? slot : 0;
        r.slot = slot;
        r.ent = ent;
        r.name = std::move(name);
        r.ink = ink;
        r.share = pol.tallies[static_cast<std::size_t>(slot - 1)];
        out.push_back(std::move(r));
    };
    const auto person = [&](std::uint32_t index1) { return index1 > 0 && index1 <= all.size(); };
    const assets::Rgba plain = (*bx.app.assets.pal)[101];
    if (pol.principal_a_is_mayor) {
        if (person(pol.principal_a_index1))
            add(1, pol.principal_a_index1 - 1, "Mayor " + surname(names, all[pol.principal_a_index1 - 1]), plain);
        else
            add(1, SIZE_MAX, "Mayor " + surname(names, first_mayor_person(w)), plain);
    } else if (person(pol.principal_a_index1)) {
        add(1, pol.principal_a_index1 - 1, "Judge " + surname(names, all[pol.principal_a_index1 - 1]), plain);
    }
    if (person(pol.principal_b_index1))
        add(2, pol.principal_b_index1 - 1, "Judge " + surname(names, all[pol.principal_b_index1 - 1]), plain);
    int place = 3;
    for (const int slot : shown_gang_slots(w)) {
        const int g = w.election_slot_gang(slot);
        const auto gi = static_cast<std::size_t>(g);
        const std::uint32_t boss = w.designated_boss_index1(gi);
        std::string fore, nick, sur;
        // A gang whose boss is gone leaves the race at the next refresh; until then it goes by its own name.
        const std::string name =
            w.command_name_triple(gi, boss, fore, nick, sur) ? "'" + nick + "' " + sur : fore;
        add(slot, person(boss) ? boss - 1 : SIZE_MAX, name,
            present::gang_text_colour_row(gang_colour_row(w, g)));
        out.back().place = place++;
    }
    return out;
}

void draw_election_report(const BookContext& bx, const BookPaint& p, bool left) {
    const core::World& w = bx.app.world;
    const auto& bank = bx.app.assets.mg_lwl1;
    for (const ElectionRow& r : election_rows(bx)) {
        if ((r.place < 3) != left) continue;
        const ElectionPlace& at = kElectionPlace[r.place - 1];
        // The order of 0x475B12-0x475BBF: the portrait, the three pieces, the digits, the name.
        const assets::Sprite* face = nullptr;
        if (r.ent != SIZE_MAX)
            face = person_portrait(bx.st, bx.app.assets, w.entities().all()[r.ent], face_seed_bias(w), &w);
        else if (r.slot == 1)
            face = person_portrait(bx.st, bx.app.assets, first_mayor_person(w), face_seed_bias(w), &w);
        if (face)
            draw_sprite_scaled(p.out, *face, p.ps.BX(at.portrait), p.ps.BY(at.portrait), p.ps.W(64), p.ps.W(64));
        p.put_hotB(bank, 1, at.head);
        p.put_hotB(bank, 2, at.side);
        p.put_hotB(bank, 5, at.foot);
        if (const auto& digits = p.bk(bank)) {   // 0x62B6A0
            const float s = p.ps.s;
            draw_digits(p.out, *digits, 6, p.ps.BX(at.share), p.ps.BY(at.share), static_cast<int>(64.0f * s),
                        static_cast<int>((p.ps.hi ? 21.0f : 11.0f) * s), r.share, false, s);
        }
        p.text_box(at.name, 168, 212, r.name, r.ink);
    }
}

}  // namespace goc::game::ui::book
