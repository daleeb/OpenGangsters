#include "core/sim/meetings.h"

#include <algorithm>

#include "core/economy/gang_finance.h"   // bank_posted_till
#include "core/entity/crew_list.h"   // gaps1to1 r15: the +0x114 list order
#include "core/entity/person_class.h"

namespace goc::core {
namespace {

// (inference, no summons anchor): 0x5226D0 sends the command
// object (class 30, the recode's raw_tag-31 boss) to its exits in both arms
// (@0x522D23-@0x522D34, @0x522839-@0x52284A), so he is never checked in and is
// not summoned.
bool is_field_unit(const Entity& e, std::uint32_t idx1, const GangCommands* commands) {
    if (e.kind != EntityKind::Person || !e.on_map()) return false;
    if (e.raw_tag == 26 || e.raw_tag == 27) return false;   // The +0x488 / +0x48C slots
    if (is_gang_command(e, idx1, commands)) return false;
    return e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31 ||
           e.source_section == 0xFF;
}

// The recode's reading of retail's removal test (+0x24 & 0x38000000 != 0),
// as the list-A purge in tick() has it: dead, burning, falling, or taken into custody.
bool gone(const Entity& e) { return !e.alive || e.custody || e.burning || e.falling; }

// 0x5226D0's no-host arms (@0x522D1E): an arriving lieutenant or boss hosts;
// a hood is promoted first (the lone-hood arm: a booked week order on a
// leaderless crew turns the first hood into a lieutenant).
// 0x5226D0 builds a 0x160 object (0x4C3760) copied by
// 0x4D9C20: class byte := 28 (type_index), +0xBC := 0, wage and demand copied, no
// re-quote; so the seat's figure keeps base 50.
// 0x4D9C20's base copy 0x6F8A70 takes +0xC0 (and +0xBC) from the
// hood before the +0xBC store, so the new head keeps his team (crew_leader_index1).
void seat_host(Meeting& m, std::uint32_t idx1, Entity& p, int& promotions) {
    if (p.raw_tag != 28 && p.raw_tag != 31) {
        p.raw_tag = 28;
        p.type_index = 28;
        p.head_index1 = 0;
        ++promotions;
    }
    m.host_index1 = idx1;
}

// 0x5226D0's +0x114 walks with 0x407DCE on +0x28 (@0x522A8D, @0x522CBB, @0x522D98): every man
// whose +0xBC is `host1` (the recode's +0x114) leaves list A and joins the host's group (the
// recode's arrived list).
void leave_list_a_with(Meeting& m, std::uint32_t host1, const std::vector<Entity>& all) {
    std::vector<std::uint32_t> still;
    still.reserve(m.en_route.size());
    for (const std::uint32_t a1 : m.en_route) {
        if (a1 == 0 || a1 > all.size() || a1 == host1 || all[a1 - 1].head_index1 != host1) {
            still.push_back(a1);
            continue;
        }
        if (std::find(m.arrived.begin(), m.arrived.end(), a1) == m.arrived.end())
            m.arrived.push_back(a1);
    }
    m.en_route = std::move(still);
}

}  // namespace

std::uint32_t MeetingSystem::open(int gang, std::uint32_t leader1,
                                  std::vector<CapturedOrder> captured, EntityStore& entities,
                                  MovementSystem& movement, IRng& rng) {
    auto& all = entities.all_mutable();
    if (leader1 == 0 || leader1 > all.size()) return 0;
    Meeting m;
    // 0x5214F0 (0x4029CD, 0x6DA6D0 L752): +4 := the leader's +4 (0x40437C), moved to the nearest
    // street spot (0x40681B = 0x608B00, its draws), +0x20 := dword_79D000++ - the counter the
    // 0x68 records draw from (MovementSystem::record_new). The recode's id is that serial + 1
    // (0 stays "no meeting"); update_due reads the serial. P6 (round 9): the ring stays the
    // meeting's (+4; the ctor 0x60BE10 zeroed +8..+0x14), dealt from by 0x4C3DD0 case 1.
    MovementSystem::SpotRing& r = m.ring;
    r.col = all[leader1 - 1].fine_col;
    r.row = all[leader1 - 1].fine_row;
    r.sx = static_cast<std::int8_t>(all[leader1 - 1].sub_x);
    r.sy = static_cast<std::int8_t>(all[leader1 - 1].sub_y);
    movement.spot_ring_snap(r, rng);
    m.anchor_col = static_cast<std::uint16_t>(r.col);
    m.anchor_row = static_cast<std::uint16_t>(r.row);
    m.id = movement.take_marker_serial() + 1;
    m.gang = gang;
    m.captured = std::move(captured);
    for (const CapturedOrder& c : m.captured)
        if (c.order.crew > m.max_crew) m.max_crew = c.order.crew;
    meetings_.push_back(std::move(m));   // city +0x2A8 (0x40419C, L754)
    return meetings_.back().id;
}

void MeetingSystem::add_member(std::uint32_t id, std::uint32_t index1) {
    Meeting* m = find(id);
    if (!m || index1 == 0) return;
    // vt+8 0x522510: List_add_unique onto list A (+0x28).
    if (std::find(m->en_route.begin(), m->en_route.end(), index1) == m->en_route.end())
        m->en_route.push_back(index1);
}

Meeting* MeetingSystem::find(std::uint32_t id) {
    if (id == 0) return nullptr;
    for (Meeting& m : meetings_)
        if (m.id == id) return &m;
    return nullptr;
}

std::uint32_t MeetingSystem::meeting_of(std::uint32_t index1) const {
    if (index1 == 0) return 0;
    for (const Meeting& m : meetings_) {
        if (m.done) continue;
        if (m.host_index1 == index1 ||
            std::find(m.en_route.begin(), m.en_route.end(), index1) != m.en_route.end() ||
            std::find(m.arrived.begin(), m.arrived.end(), index1) != m.arrived.end())
            return m.id;
    }
    return 0;
}

void MeetingSystem::summon_one(Meeting& m, std::uint32_t idx1, bool leader,
                               EntityStore& entities, OrderSystem& orders,
                               MovementSystem& movement, IRng& rng) {
    auto& all = entities.all_mutable();
    if (idx1 == 0 || idx1 > all.size()) return;
    Entity& e = all[idx1 - 1];
    if (e.kind != EntityKind::Person) return;
    // 0x4C3DD0 case 1 (@0x4C4DAB-@0x4C4F58): the leader's mode := 2 (@0x4C4DBA-@0x4C4DC0) and a
    // new 0x70 order; each +0x114 man his own order re-made in place (a new one if none,
    // @0x4C4E6E-@0x4C4EA8), his mode untouched. No life or map test on the +0x114 walk.
    if (leader) e.week_order_mode = kModeGoingToMeeting;
    // P6: every walker's place is the meeting ring's next spot
    // (0x404656 -> 0x60BAB0 on meeting+4: the leader's @0x4C4E1D, each man's @0x4C4ECB, in that
    // order). P2: the leader's GoTo carries 0x20 | 0x80 | 0x10 (@0x4C4E02-@0x4C4E1A):
    // its arrival stands 32 and then ends (0x4CB870 LABEL_49), and the check-in follows
    // on his next update with no order. (0x10 is the walk's speed byte to 0x568870
    // case 0; the recode's walk does not read it.) Was (REDUCTION P6, retired): the
    // leader to the anchor, each man's queue cleared and a GoTo to a +-1 jitter of it.
    int col = 0, row = 0, sx = 48, sy = 48;
    movement.spot_ring_next(m.ring, rng, col, row, sx, sy);
    orders.meeting_walk_4C3DD0(idx1 - 1, leader, col, row, sx, sy, movement);
}

void MeetingSystem::walk_to_meeting(Meeting& m, std::uint32_t leader1,
                                    EntityStore& entities, OrderSystem& orders,
                                    MovementSystem& movement, IRng& rng) {
    summon_one(m, leader1, true, entities, orders, movement, rng);
    // His +0x114 (the recode's +0xBC links, head_index1), in his list's order (gaps1to1 r15: crew_by_link).
    // Teamsched round 16: each man's walk push is followed by his vt+0x80 inside the loop
    // (@0x4C4EFC: he holds a +0x54 and a goal list, so 0x6F65C0 -> 0x5D7110 draws rand(0x296),
    // L86); the leader's vt+0x80 (@0x4C4F58) runs after the loop, so his draw comes last.
    const auto& all = entities.all();
    for (const std::uint32_t k1 : crew_by_link(all, leader1)) {
        summon_one(m, k1, false, entities, orders, movement, rng);
        (void)rng.next_u32();   // vt+0x80 0x5D7110 L86: rand(0x296)
    }
    (void)rng.next_u32();   // the leader's vt+0x80 (@0x4C4F58)
}

void MeetingSystem::stand_4C3DD0(std::uint32_t idx1, EntityStore& entities, OrderSystem& orders,
                                 MovementSystem& movement, IRng& rng) {
    const auto& all = entities.all();
    if (idx1 == 0 || idx1 > all.size()) return;
    // 0x4D7B90 walks his +0x114 and skips a man whose +0x24 & 0x38000000 is set (@0x4D7BC7-
    // @0x4D7BD0); the recode's +0x114 is the +0xBC links (head_index1) in his list's order (crew_by_link).
    std::vector<std::uint32_t> men;
    for (const std::uint32_t k1 : crew_by_link(all, idx1)) {
        if (gone(all[k1 - 1])) continue;
        men.push_back(k1);
    }
    orders.meeting_stand_4C3DD0(idx1 - 1, men, movement, rng);
}

// 0x4DC340 (thunk 0x405A9C; its only caller is 0x4C3DD0 case 1 @0x4C4DAD): every man leaves the
// man's +0x114 (0x40600A @0x4DC43B) into a bucket by his +0x68 meeting (@0x4DC3FB-@0x4DC5BC), the
// man's own bucket first. One bucket: everyone is put back (@0x4DC9EC-@0x4DCAC7). Several: every
// bucket, his own included (@0x4DC5E5-@0x4DC9BA), takes a head - the first class 28 / 29, a class
// 31 taking it over any head (the last one wins; @0x4DC636-@0x4DC6C6) - who leaves it, takes
// mode 1 and loses his current order (@0x4DC85F-@0x4DC888, his pending +0x88 kept); a class-29
// head is made a class-28 gangster (0x407383 / 0x409016, @0x4DC749-@0x4DC791: +0xBC := 0, his
// current and pending deleted @0x4DC797-@0x4DC7DA) and, when his +0x68 (copied by 0x5DC740
// @0x5DC7A2) is empty, given a bare 0x94 meeting (0x407577 = 0x521F90, @0x4DC802-@0x4DC836: no
// 0x5214F0, so its ring is the ctor's (-1, -1) and its serial 0, and no +0x2A8 listing),
// then that +0x68's vt+8 on him (list A, @0x4DC83D-@0x4DC842); a class 31 is his own +0xC0
// (@0x4DC847-@0x4DC859). The bucket's other men go to the head's +0x114 (+0xBC := the head), a
// class 28 / 31 among them rebuilt as a hood (0x404FB6 / 0x409016, @0x4DC8C2-@0x4DC91F).
// REDUCTIONS (named): the man's own bucket is left as it is when a later class 31 in it would
// take it (retail rebuilds the man - `this` of the running case 1 - as a freed hood); a class
// other than 28 / 29 / 31 in a bucket ends retail's walk early (@0x4DC64D: the rest stay off the
// +0x114) and is skipped here; a promoted head whose +0x68 is a 0x68 record
// (Record68, not a meeting) is not added to it (its vt+8 0x521BE0); a class 28 / 31 head with no
// +0x68 (retail's case 1 then reads meeting+4 at a null +0x68, a fault) returns to Normal at his
// case 1, as before.
void MeetingSystem::regroup_4DC340(std::uint32_t leader1, EntityStore& entities,
                                   OrderSystem& orders, MovementSystem& movement, IRng& rng) {
    auto& all = entities.all_mutable();
    if (leader1 == 0 || leader1 > all.size()) return;
    std::vector<std::uint32_t> keys{meeting_of(leader1)};
    std::vector<std::vector<std::uint32_t>> buckets{{leader1}};
    for (std::size_t k = 0; k < all.size(); ++k) {
        const auto k1 = static_cast<std::uint32_t>(k) + 1;
        if (k1 == leader1 || all[k].kind != EntityKind::Person || all[k].head_index1 != leader1)
            continue;
        const std::uint32_t key = meeting_of(k1);
        const auto it = std::find(keys.begin(), keys.end(), key);
        if (it == keys.end()) {
            keys.push_back(key);
            buckets.push_back({k1});
        } else {
            buckets[static_cast<std::size_t>(it - keys.begin())].push_back(k1);
        }
    }
    if (buckets.size() <= 1) return;   // @0x4DC5C5: one bucket, all back on his +0x114
    for (std::size_t b = 0; b < buckets.size(); ++b) {
        std::uint32_t head = 0;
        for (const std::uint32_t p1 : buckets[b]) {
            const int c = person_class(all[p1 - 1], p1, &commands_);
            if (c == 28 || c == 29) {
                if (head == 0) head = p1;
            } else if (c == 31) {
                head = p1;
            }
        }
        if (b == 0 && head != leader1) continue;   // REDUCTION (named, above): left as it is
        if (head == 0) continue;
        Entity& h = all[head - 1];
        const int hc = person_class(h, head, &commands_);
        if (b != 0) {
            // Off the man's +0x114 (the recode's +0xBC link and the orders' squad lists).
            h.head_index1 = 0;
            orders.leave_squads(head - 1, entities);
        }
        if (hc == 29) {
            h.raw_tag = 28;
            h.type_index = 28;
            append_team_head(all, h);   // 0x4DC340 @0x4DC7EE-@0x4DC7FA
            ++promotions;
            orders.clear(head - 1);   // @0x4DC797-@0x4DC7DA: +0x54 and +0x88 go
            if (keys[b] != 0) {
                add_member(keys[b], head);   // his +0x68's vt+8 (0x522510)
            } else if (h.marker1 == 0 && fix_original_bugs_) {
                add_member(open(h.gang, head, {}, entities, movement, rng), head);
            } else if (h.marker1 == 0) {
                // @0x4DC809-@0x4DC836: the bare 0x521F90 meeting, unlisted. The recode's
                // id for it is its own (no 0x5214F0 serial is drawn).
                Meeting u;
                std::uint32_t top = kUnlistedIdBase;
                for (const Meeting& x : meetings_)
                    if (!x.listed && x.id > top) top = x.id;
                u.id = top + 1;
                u.gang = h.gang;
                u.listed = false;
                u.en_route.push_back(head);   // vt+8 0x522510 (@0x4DC842)
                meetings_.push_back(std::move(u));
            }
        } else {
            if (hc == 31) h.crew_leader_index1 = 0;   // his own +0xC0 (a team record's reads 0)
            orders.delete_current(head - 1);           // @0x4DC875-@0x4DC888
        }
        h.week_order_mode = kModeStreetOrder;   // @0x4DC86D-@0x4DC873
        for (const std::uint32_t p1 : buckets[b]) {
            if (p1 == head) continue;
            Entity& p = all[p1 - 1];
            const int c = person_class(p, p1, &commands_);
            if (c == 28 || c == 31) {
                p.raw_tag = 29;
                p.type_index = 29;
                p.team_head_seq = 0;   // 0x4DC689 / 0x4DC6BE remove the passed-over head
                ++demotions;
            }
            if (b != 0) orders.leave_squads(p1 - 1, entities);
            link_head(all, p1 - 1, head);   // 0x40385F: the tail of the head's +0x114
        }
    }
}

// A staging composite for the mechanics' pins (the sim's maker is World::street_group_order):
// 0x6DA6D0's meeting on the leader (open; list A = the given men, then him, @0x6DB0F6-@0x6DB11B
// and @0x6DB1CE-@0x6DB1DC; his +0x68 slot taken), his mode 1 (@0x6DB1DF-@0x6DB1F3), then his
// first update's 0x4C3DD0 case 1 at once (the walk; every given man is summoned, as his +0x114).
std::uint32_t MeetingSystem::create(int gang, std::uint32_t host_index1,
                                    const std::vector<std::uint32_t>& members,
                                    std::vector<CapturedOrder> captured,
                                    EntityStore& entities, OrderSystem& orders,
                                    MovementSystem& movement, IRng& rng) {
    auto& all = entities.all_mutable();
    if (host_index1 == 0 || host_index1 > all.size() ||
        !is_field_unit(all[host_index1 - 1], host_index1, &commands_))
        return 0;
    const std::uint32_t id = open(gang, host_index1, std::move(captured), entities, movement, rng);
    std::vector<std::uint32_t> walkers;
    for (const std::uint32_t idx1 : members) {
        if (idx1 == host_index1 || idx1 == 0 || idx1 > all.size()) continue;
        if (!is_field_unit(all[idx1 - 1], idx1, &commands_)) continue;
        add_member(id, idx1);
        all[idx1 - 1].marker1 = 0;   // The person slot +0x68 now holds the meeting
        walkers.push_back(idx1);
    }
    add_member(id, host_index1);
    all[host_index1 - 1].marker1 = 0;
    Meeting& m = *find(id);
    summon_one(m, host_index1, true, entities, orders, movement, rng);   // his spot first
    for (const std::uint32_t idx1 : walkers)
        summon_one(m, idx1, false, entities, orders, movement, rng);
    return id;
}

// Meeting_CheckIn 0x5226D0 — the roster-transfer machine.
void MeetingSystem::check_in(Meeting& m, std::uint32_t idx1,
                             EntityStore& entities, OrderSystem& orders,
                             MovementSystem& movement) {
    auto& all = entities.all_mutable();
    if (idx1 == 0 || idx1 > all.size()) return;
    Entity& p = all[idx1 - 1];
    // Retail's class byte. The command (class 30) leaves list A
    // and takes neither arm's case: no host @0x522D23-@0x522D34 (1Ch hosts, 1Dh is
    // promoted, 1Fh hosts, else 0x522850), a host @0x522839-@0x52284A (1Ch, 1Dh, 1Fh,
    // else out). A lieutenant the recode keeps as raw_tag 28 is class 31 on his
    // type_index (person_class), and takes the 1Fh arm.
    const int cls = person_class(p, idx1, &commands_);
    if (cls == kClassCommand) return;
    // 0x5226D0: the arrival leaves list A.
    const auto self = std::find(m.en_route.begin(), m.en_route.end(), idx1);
    if (self != m.en_route.end()) m.en_route.erase(self);
    p.week_order_mode = kModeAtMeeting;
    // (teamsched round 10): 0x4C3DD0 case 2 runs on a man with no
    // +0x54 and the check-in touches no order; his kind-4 order comes after it (stand_4C3DD0).
    // Was: his whole queue cleared and his squad links dissolved here.
    // P2: the arrival stands where his walk ended (the recode's step off the
    // carriageway is retired: 0x5226D0 moves nobody).
    (void)movement;

    // A host index past the entity list (a save can hand one in;
    // the load-side check is save_state's) reads as no host. The host was
    // indexed below with no bounds test.
    if (m.host_index1 > all.size()) m.host_index1 = 0;
    // C8 (0x5226D0 @0x5227F9..0x52281B): every check-in first reads the
    // host's life state (+0x24 & 0x38000000) and zeroes +0x68 when he is no
    // longer alive; the arrival then takes the no-host arms. The host was
    // kept whatever became of him: arrivals joined a corpse, a second
    // lieutenant was demoted under one.
    if (m.host_index1 != 0 && gone(all[m.host_index1 - 1])) m.host_index1 = 0;

    if (m.host_index1 == 0) {
        seat_host(m, idx1, p, promotions);   // first leader hosts / promotion
        m.arrived.push_back(idx1);
        // P2: a class-28 / 31 arrival with no host takes the meeting (@0x522D3D) and
        // every man of his +0x114 leaves list A (`lea ecx,[edi+28h]; call 0x407DCE` = 0x523E30,
        // @0x522D72-@0x522D98): his men never check in themselves (a 0xCC hood's
        // vt+0x4C is the goal runner 0x6F22D0, which never reads +0x68). Recode mapping of his
        // +0x114: the seats of his own captured orders (0x48FF60 @0x491334-@0x491362 puts each
        // crew-n order's pool men on the row head's +0x114, +0xBC := the head; the recode's
        // seats) and the men whose +0xBC names him (head_index1).
        // They join the recode's arrived list, which stands for the host's group at the release
        // (0x522EA0 counts host+0x120 + 1; the squads are his +0x114, 0x495C00).
        // (The car slot copy +0x90 := arrival+0x154, @0x522D40-@0x522D4A, and its return at the
        // finish are not modelled: the slot is dealt at the commit.)
        if (cls == 28 || cls == 31) {   // the class-29 arm returns at L220
            std::vector<std::uint32_t> group;
            std::uint32_t owner = 0;
            for (const CapturedOrder& c : m.captured) {
                if (!is_squad_seat(c)) {
                    owner = c.unit_index1;
                    continue;
                }
                if (owner == idx1 && c.unit_index1 != 0) group.push_back(c.unit_index1);
            }
            std::vector<std::uint32_t> still;
            still.reserve(m.en_route.size());
            for (const std::uint32_t a1 : m.en_route) {
                const bool his =
                    std::find(group.begin(), group.end(), a1) != group.end() ||
                    (a1 != 0 && a1 <= all.size() && all[a1 - 1].head_index1 == idx1);
                if (!his) {
                    still.push_back(a1);
                    continue;
                }
                if (std::find(m.arrived.begin(), m.arrived.end(), a1) == m.arrived.end())
                    m.arrived.push_back(a1);
            }
            m.en_route = std::move(still);
        }
        return;
    }
    if (idx1 == m.host_index1) { m.arrived.push_back(idx1); return; }

    Entity& host = all[m.host_index1 - 1];
    // Every link 0x5226D0 writes is +0xBC, the crew head
    // (head_index1: @0x522A11 / @0x522A7A / @0x522B07 / @0x522B84 / @0x522C46); it only
    // reads +0xC0 (@0x5228B9, @0x522C4C), and 0x6F8B60's copy into a hood keeps +0xC0, so
    // no man's team (crew_leader_index1) changes at a check-in.
    if (cls == 31) {
        // Lieutenant takeover (0x522B12): the host's team takes the arrival as
        // leader (+0xBC), and the host himself, whatever his class, is rebuilt as a
        // 0xCC hood (0x6F8B60 copy, +0xBC = the arrival) and his old object freed.
        // This arm belonged to the recode's raw_tag-31 boss; retail's
        // class 31 is the lieutenant record (the recode's raw 28 / type 31).
        for (std::uint32_t a1 : m.arrived) {
            if (a1 == 0 || a1 > all.size()) continue;
            link_head(all, a1 - 1, idx1);
            ++handovers;
        }
        host.raw_tag = 29;
        host.type_index = 29;   // A hood's class byte
        host.team_head_seq = 0;
        host.team_box = 0;      // The old 0x284 is freed with its +0x180
        link_head(all, m.host_index1 - 1, idx1);
        // Teamsched round 10: the new hood is a 0x6F8B60 copy (0x40172B @0x522B8F side): its
        // base copy 0x4613E0 takes the pending +0x88 (0x569660) but not +0x54, so the old host's
        // kind-4 meeting order (his case 2) goes with the retired object (vt+8).
        orders.delete_current(m.host_index1 - 1);
        ++demotions;
        m.host_index1 = idx1;
        m.arrived.push_back(idx1);
        // (round 7): then every man of the new host's +0x114 leaves list A
        // (0x407DCE on +0x28 @0x522CBB, the walk after `this[26] := a2`).
        leave_list_a_with(m, idx1, all);
        return;
    }
    if (cls == 28) {
        // DEMOTION: a second lieutenant at the meeting becomes a hood; his
        // crew transfers to the host. His +0x114 men (the persons whose
        // +0xBC names him, head_index1) take +0xBC = the host (0x5226D0 case 28's walk).
        p.raw_tag = 29;
        p.type_index = 29;   // A hood's class byte
        p.team_head_seq = 0;
        link_head(all, idx1 - 1, m.host_index1);
        // Teamsched round 10: the arrival is re-made a 0xCC hood (0x404FB6 + 0x40172B =
        // 0x6F8B60, whose 0x4613E0 copies the pending +0x88, not +0x54) and the old object is
        // retired (vt+8); case 2's kind-4 order then lands on the retired object. He arrives
        // with no +0x54 (case 2 runs on none), so only his recode squad links go (his +0x114
        // men move to the host just below). Was: his whole queue cleared.
        orders.leave_squads(idx1 - 1, entities);
        ++demotions;
        // (round 7): each of them also leaves list A (0x407DCE on +0x28
        // @0x522A8D) and joins the host's group.
        // (the arrival's +0x114 in his list's order: each goes on the tail of the host's)
        for (const std::uint32_t k1 : crew_by_link(all, idx1)) {
            link_head(all, k1 - 1, m.host_index1);
            ++handovers;
        }
        m.arrived.push_back(idx1);
        leave_list_a_with(m, m.host_index1, all);
        return;
    }
    // Hood joins the host's crew (0x5226D0 case 29: +0xBC := the host).
    link_head(all, idx1 - 1, m.host_index1);
    m.arrived.push_back(idx1);
}

// Person_WeekOrderComplete 0x4C3AA0 banking: the rule is gang_finance.cpp's bank_posted_till
// (the weekly remit runs it at the rollover; this wrapper is the test hook's).
void MeetingSystem::bank_till(Entity& e, std::uint32_t index1,
                              std::vector<GangDef>& gangs) {
    // The rule lives in gang_finance.cpp (bank_posted_till), run by the weekly remit.
    if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= gangs.size()) return;
    banked += bank_posted_till(e, index1, gangs[static_cast<std::size_t>(e.gang)], grid_scratch_);
}

void MeetingSystem::finish(Meeting& m, EntityStore& entities,
                           OrderSystem& orders) {
    auto& all = entities.all_mutable();
    // Crew-size prune (Meeting_Update step 2). Capacity per 0x522EA0 =
    // list A + (host ? his +0x114 count + 1 : 0); the finish runs on an empty
    // list A (P2), and the recode's arrived list is the host and his
    // +0x114 men (check_in's no-host arm), so it is arrived + the live list A. Orders whose
    // crew requirement exceeds that capacity are cancelled and the gang's
    // failure mask learns the kind (recruiting consumes it) — the muster
    // pre-drafts crews (world.cpp), so this fires only for deaths/edges.
    int capacity = static_cast<int>(m.arrived.size());
    for (std::uint32_t idx1 : m.en_route) {
        if (idx1 == 0 || idx1 > all.size()) continue;
        const Entity& e = all[idx1 - 1];
        if (e.alive && !e.custody) ++capacity;
    }
    // U7 (the ORD follow-up): 0x522EA0 walks the queue only when the
    // group holds fewer men than its cached most demanding kind (this[35]) and
    // drops an order whose kind's AUTHORED manpower (Crime.xtx +4, game dword
    // 1471 + 8 * kind) passes the men; a kept order's crew byte is not read
    // there. The team's schedule rebuild 0x494D50 then cuts a kept
    // order whose crew +17 passes the men to the men (one whose authored
    // manpower passes them is skipped). The recode tested the order's own crew,
    // so a human card booked over the men there (its spinner caps at the team
    // + 1) was dropped though its kind needs fewer. CHOICE: the cut
    // sits here, at the release (the recode has no per-team schedule rebuild);
    // without Crime.xtx (fixtures) the crew stands in for the column.
    const auto authored = [&](const CapturedOrder& c) {
        const auto row = static_cast<std::size_t>(c.order.kind);
        if (crimes_ && row < crimes_->size() && (*crimes_)[row].manpower > 0)
            return (*crimes_)[row].manpower;
        return static_cast<int>(c.order.crew);
    };
    std::vector<CapturedOrder> kept;
    kept.reserve(m.captured.size());
    bool pruned_seats = true;   // a seat with no order ahead of it is dropped
    for (CapturedOrder& c : m.captured) {
        // (lane DSP1): a squad seat rides with its order (kept or dropped).
        if (is_squad_seat(c)) {
            if (!pruned_seats) kept.push_back(std::move(c));
            continue;
        }
        if (authored(c) > capacity) {
            if (gangs_scratch_ && m.gang >= 0 &&
                static_cast<std::size_t>(m.gang) < gangs_scratch_->size() &&
                static_cast<int>(c.order.kind) < 32)
                (*gangs_scratch_)[static_cast<std::size_t>(m.gang)]
                    .failed_kinds |= 1u << static_cast<int>(c.order.kind);
            if (telemetry_) ++telemetry_->wk_crew_drops;
            sim_log("muster prune: gang %d '%s' manpower %d > capacity %d "
                    "(order cancelled, failure mask set)",
                    m.gang, order_name(c.order.kind), authored(c), capacity);
            pruned_seats = true;   // its seats go with it
            continue;
        }
        pruned_seats = false;
        if (static_cast<int>(c.order.crew) > capacity)   // 0x494D50 L444
            c.order.crew = static_cast<std::uint8_t>(capacity);
        kept.push_back(std::move(c));
    }
    // Teamsched round 10: 0x522EA0 (list A empty, a host): the host's +0x54 (his case-2
    // kind-4 order) is freed and +0x54 := 0 (@0x522FCB-@0x522FEB), then his +0x88 is ASSIGNED the
    // meeting's list (@0x522FE1-@0x522FEE, 0x569660 frees the old nodes first): orders booked to
    // him since the meeting took his queue (0x6DA6D0) are lost unreported.
    // His +0x114 men keep their copies until his next order's vt+0xC8. The recode's release
    // (release_kept) then hands the list out.
    std::vector<Order> later;
    if (m.host_index1 != 0 && m.host_index1 <= all.size()) {
        const std::size_t host = m.host_index1 - 1;
        bool busy = false;
        if (fix_original_bugs_)   // What he was told since the meeting began stays his
            if (const OrderQueue* q = orders.queue(host)) {
                constexpr std::uint32_t kMeeting = kOrderMeetStop | kOrderMeetWalk;
                for (const Order& o : q->pending())
                    if ((o.flags & kMeeting) == 0) later.push_back(o);
                // A new order takes the wait's place at once (SimCommands::route_order), so he may be on it.
                busy = q->has_current() && (q->current()->flags & (kMeeting | kOrderAutoIssued)) == 0;
            }
        if (busy)
            orders.drop_pending(host);   // he goes on with it; the meeting's list follows
        else
            orders.meeting_finish_522EA0(host, nullptr);
    }
    release_kept(m, kept, entities, orders);
    for (const Order& o : later) orders.assign(m.host_index1 - 1, o);
    m.done = true;
}

bool MeetingSystem::leave_522570(std::uint32_t index1, EntityStore& entities, bool stop_521E00) {
    auto& all = entities.all_mutable();
    if (index1 == 0 || index1 > all.size()) return false;
    for (Meeting& m : meetings_) {
        if (m.done) continue;
        const auto it = std::find(m.en_route.begin(), m.en_route.end(), index1);
        if (it != m.en_route.end()) {   // list A
            m.en_route.erase(it);
            if (stop_521E00 && !fix_original_bugs_) m.done = true;
            return true;
        }
        const auto at = std::find(m.arrived.begin(), m.arrived.end(), index1);
        if (at == m.arrived.end()) continue;
        // @0x52268F-@0x5226B5: no list-A node, a host (+0x68), the class byte 29: 0x40600A on
        // the host +0x114.
        Entity& p = all[index1 - 1];
        if (m.host_index1 != 0 && index1 != m.host_index1 && p.raw_tag == 29) {
            m.arrived.erase(at);
            if (p.head_index1 == m.host_index1) p.head_index1 = 0;
        }
        if (stop_521E00 && !fix_original_bugs_) m.done = true;
        return true;
    }
    return false;
}

void MeetingSystem::release_direct(int gang, const std::vector<CapturedOrder>& captured,
                                   EntityStore& entities, OrderSystem& orders) {
    Meeting m;
    m.gang = gang;
    for (const CapturedOrder& c : captured)
        if (c.unit_index1 != 0 &&
            std::find(m.arrived.begin(), m.arrived.end(), c.unit_index1) == m.arrived.end())
            m.arrived.push_back(c.unit_index1);
    std::vector<CapturedOrder> kept = captured;
    release_kept(m, kept, entities, orders);
    m.captured = captured;
    m.done = true;
    direct_.push_back(std::move(m));
}

void MeetingSystem::release_kept(Meeting& m, std::vector<CapturedOrder>& kept,
                                 EntityStore& entities, OrderSystem& orders) {
    auto& all = entities.all_mutable();
    // Release: each captured order goes to its planned unit when it
    // attended, else to the host (jobs hand over with the crew); with no
    // host (a direct release) to the planned unit. An order whose
    // taker is off the map by now goes with him, as in retail (0x522EA0
    // splices the captured queues into the host's book whatever his state).
    std::vector<std::pair<std::uint32_t, int>> crews;   // unit1, max crew
    // (lane DSP1): each seat's man goes to the squad of the unit its order
    // was handed to (0x495C00: the row group's men, +0xBC = the head).
    std::vector<std::pair<std::uint32_t, std::vector<std::uint32_t>>> seated;
    std::vector<std::uint32_t> seat_men;
    std::uint32_t last_unit1 = 0;
    for (CapturedOrder& c : kept) {
        if (is_squad_seat(c)) {
            if (last_unit1 == 0 || c.unit_index1 == 0 || c.unit_index1 == last_unit1) continue;
            auto it = std::find_if(seated.begin(), seated.end(),
                                   [&](const auto& p) { return p.first == last_unit1; });
            if (it == seated.end()) {
                seated.push_back({last_unit1, {}});
                it = seated.end() - 1;
            }
            if (std::find(it->second.begin(), it->second.end(), c.unit_index1) ==
                it->second.end())
                it->second.push_back(c.unit_index1);
            if (std::find(seat_men.begin(), seat_men.end(), c.unit_index1) == seat_men.end())
                seat_men.push_back(c.unit_index1);
            continue;
        }
        last_unit1 = 0;
        std::uint32_t unit1 = c.unit_index1;
        const bool attended =
            std::find(m.arrived.begin(), m.arrived.end(), unit1) !=
            m.arrived.end();
        if (!attended && m.host_index1 != 0) unit1 = m.host_index1;
        if (unit1 == 0 || unit1 > all.size()) continue;
        if (!all[unit1 - 1].on_map()) continue;
        // r17: the Return-to-Base 0x48FF60 hands behind a preferred / whole-
        // week record (@0x491137, @0x4912FD) is 0x403AD0(0, 1)'s own order: no schedule bit, so
        // it is handed as it is (a booked order is stamped 0x20 and would hand back at its end).
        const bool plain_rtb = c.order.kind == OrderKind::ReturnToBase &&
                               (c.order.flags & kOrderAutoIssued) != 0 &&
                               (c.order.flags & kOrderReport) == 0;
        orders.assign(unit1 - 1, plain_rtb ? c.order : booked_order(c.order));
        ++releases;
        last_unit1 = unit1;
        // S34b / C17.2 (step 3): an AI week's schedule commit 0x48FF60 -> 0x496310 ->
        // 0x495C00 picks each row's head (class 31 over 28 over 29); a class-29 hood is copied
        // into a new 0x160 class-28 record (0x4D9C20 @0x495D47, wage and demand copied, no
        // re-quote) whose +0xC0 is the team, and the row's orders are handed to him (0x4C8BB0
        // @0x496A44). C17 counter 5: 22 of 23 kept Collects went to such a head, 1 to the
        // team's own class-31 record; counters 0-5 ran 87 class 28, 14 class 31, 0 hoods. The
        // recode's team is the host; his own orders stay his. Reductions: the record stays (no
        // new id), and the promotion sits at the release, after the check-ins (whose
        // second-leader arm would demote a rank-28 arrival).
        // 0x4D9C20 copies +0xC0 (his team, crew_leader_index1, the
        // muster's draft) through 0x6F8A70 and stores +0xBC := 0.
        // A: the human's row men too (0x6D6860 -> 0x48FF60 @0x4912AE, 0x4D9C20 into a
        // new 0x160): every unit an order is handed to but the team record is a class-28 head.
        if (unit1 != m.host_index1) {
            Entity& r = all[unit1 - 1];
            if (r.raw_tag == 29) {
                r.raw_tag = 28;
                r.type_index = 28;
                r.head_index1 = 0;
                // 0x48FF60 @0x490FF6 / @0x4912CB, 0x495C00 @0x495F28.
                append_team_head(all, r);
            }
        }
        auto it = std::find_if(crews.begin(), crews.end(),
                               [&](const auto& p) { return p.first == unit1; });
        if (it == crews.end())
            crews.emplace_back(unit1, static_cast<int>(c.order.crew));
        else if (static_cast<int>(c.order.crew) > it->second)
            it->second = static_cast<int>(c.order.crew);
    }
    // Squad assembly (0x48FF60): a unit given a
    // crew-n order takes n-1 squad members from the assembled crew — the
    // attendees left without a released order of their own (the retail
    // pool +0x1A0 minus the picked missions), each unlinked from the pool
    // once picked. The 0x49B540 score pick ((m+0x80 + Σ masked skills +
    // noise)/(1+n) >= 32) reads the per-tier skill-mask rows gang+0xF4[tier],
    // whose writer is not located: the recode takes the pool in arrival
    // order (documented reduction). A short pool leaves the squad short
    // (a failed pick jumps out @0x4909F7, nothing aborts). The boss (tag 31)
    // never joins a squad.
    for (const auto& [unit1, crew] : crews) {
        if (crew <= 1) continue;
        std::vector<std::uint32_t> picks;
        // (lane DSP1): a dispatched team's crew order takes its own rows' men
        // (the seats), those that came; a seat short leaves the squad short, as a failed
        // 0x49B540 pick does (@0x4909F7).
        const auto st = std::find_if(seated.begin(), seated.end(),
                                     [&](const auto& p) { return p.first == unit1; });
        if (st != seated.end()) {
            for (const std::uint32_t a1 : st->second) {
                if (static_cast<int>(picks.size()) >= crew - 1) break;
                if (a1 == 0 || a1 > all.size() || a1 == unit1) continue;
                if (std::find(m.arrived.begin(), m.arrived.end(), a1) == m.arrived.end())
                    continue;
                const Entity& p = all[a1 - 1];
                // A seat man's own row orders were released above; the squad copy goes
                // over them (clone_to_squad) and they resume when the squad lets him go.
                if (!p.on_map() || p.raw_tag == 31 || p.squad_leader1 != 0 ||
                    !p.squad.empty())
                    continue;
                picks.push_back(a1);
            }
            // A: 0x495C00 a class-28 man who is a seat in another man's
            // group is re-made a 0xCC hood (his +0x114 freed: the squad is empty, checked above).
            for (const std::uint32_t a1 : picks) {
                Entity& sm = all[a1 - 1];
                if (sm.raw_tag == 28 && sm.type_index == 28) {
                    sm.raw_tag = 29;
                    sm.type_index = 29;
                    sm.team_head_seq = 0;
                    sm.head_index1 = 0;
                }
            }
            if (!picks.empty()) orders.form_squad(unit1 - 1, picks, entities);
            continue;
        }
        for (std::uint32_t a1 : m.arrived) {
            if (std::find(seat_men.begin(), seat_men.end(), a1) != seat_men.end())
                continue;   // Another order's seat
            if (static_cast<int>(picks.size()) >= crew - 1) break;
            if (a1 == 0 || a1 > all.size() || a1 == unit1) continue;
            if (std::find_if(crews.begin(), crews.end(), [&](const auto& p) {
                    return p.first == a1;
                }) != crews.end())
                continue;
            const Entity& p = all[a1 - 1];
            if (!p.on_map() || p.raw_tag == 31 || p.squad_leader1 != 0 ||
                !p.squad.empty())
                continue;
            const OrderQueue* q = orders.queue(a1 - 1);
            // P6: a man standing on the meeting's Stop (0x4C3DD0 case
            // 1's record) is free: the squad copy goes over that record (0x4D7B90 @0x4D7BD2).
            if (q && q->has_current() && (q->current()->flags & kOrderMeetStop) == 0) continue;
            picks.push_back(a1);
        }
        if (!picks.empty()) orders.form_squad(unit1 - 1, picks, entities);
    }
    // (round 7): a hand-out writes no +0x150 (0x4C8BB0); a meeting's finish
    // clears the host's mode (0x522EA0 @0x523098: +0x150 &= ~0xC, with his +0x68 and his +0x114
    // men's +0x68 := 0, @0x52300E / @0x523059). The recode clears the whole host group's (its
    // check-ins wrote mode 3 on hoods that retail rebuilt as fresh 0xCC objects). Was: every
    // attendee entered the recode's "in week order" mode, swept back to Normal when his queue
    // emptied.
    if (m.id == 0) return;
    for (const std::uint32_t a1 : m.arrived)
        if (a1 != 0 && a1 <= all.size()) all[a1 - 1].week_order_mode = kModeNormal;
    if (m.host_index1 != 0 && m.host_index1 <= all.size())
        all[m.host_index1 - 1].week_order_mode = kModeNormal;
}

void MeetingSystem::tick(EntityStore& entities, OrderSystem& orders,
                         MovementSystem& movement,
                         std::vector<GangDef>& gangs, const CityGrid* grid, IRng* rng) {
    gangs_scratch_ = &gangs;
    grid_scratch_ = grid;
    auto& all = entities.all_mutable();
    DefaultRng local_rng(0);   // a pin passing no stream (the World passes its own)

    // (round 7): 0x4C3DD0 mode 1 (the class-28 / 31 vt+0x4C: no
    // current order, not held): a meeting whose done flag is set, or none, is dropped (+0x68 := 0,
    // +0x150 &= ~0xC, @0x4C4BDB-@0x4C4BF0); else case 1 (@0x4C4DAB): the regroup 0x4DC340
    // (thunk 0x405A9C), mode := 2, the meeting GoTo and his +0x114 men's GoTos. Mode 1 is set only
    // by the street group order 0x6DA6D0 and by 0x4DC340 itself. (Was: the recode's "in week
    // order" mode 1 of every weekly attendee, swept back to Normal when his queue emptied.)
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.week_order_mode != kModeStreetOrder) continue;
        const auto idx1 = static_cast<std::uint32_t>(i) + 1;
        if (e.arrested || gone(e)) continue;
        const int cls = person_class(e, idx1, &commands_);
        if (cls != 28 && cls != 31) continue;
        const OrderQueue* q = orders.queue(i);
        if (q && q->has_current()) continue;
        const std::uint32_t mid = meeting_of(idx1);
        if (find(mid) == nullptr) {
            e.week_order_mode = kModeNormal;
            continue;
        }
        DefaultRng local(0);
        regroup_4DC340(idx1, entities, orders, movement, rng ? *rng : local);   // a pin passing no stream (the World passes its own)
        walk_to_meeting(*find(mid), idx1, entities, orders, movement, rng ? *rng : local);
    }

    // P2: the mode machine 0x4C3DD0 on the person update (the class-28 / 31 vt+0x4C; a
    // 0xCC hood's is the goal runner 0x6F22D0, which never reads +0x68): a man with no current
    // order, not held (+0x84 & 0x80), in mode 2 - his meeting GoTo has
    // gone (it stands 32 at its end, 0x4CB870 LABEL_49, then ends) - takes mode 3 and checks in
    // (`meeting->vt+0xC(this)`). His +0x68 is the meeting whose list A holds him.
    for (Meeting& m : meetings_) {
        if (m.done) continue;
        const std::vector<std::uint32_t> list_a = m.en_route;
        for (const std::uint32_t idx1 : list_a) {
            if (idx1 == 0 || idx1 > all.size()) continue;
            if (std::find(m.en_route.begin(), m.en_route.end(), idx1) == m.en_route.end())
                continue;   // left list A with his host's check-in
            const Entity& e = all[idx1 - 1];
            if (e.week_order_mode != kModeGoingToMeeting || e.arrested || gone(e)) continue;
            const int cls = person_class(e, idx1, &commands_);
            if (cls != 28 && cls != 31) continue;
            const OrderQueue* q = orders.queue(static_cast<std::size_t>(idx1 - 1));
            if (q && q->has_current()) continue;
            check_in(m, idx1, entities, orders, movement);
            // 0x4C3DD0 always installs kind 4 on the original arrival (ESI at
            // 0x4C4FC0), calls its vt+C8 and then vt+80. 0x5226D0,373-402 moves
            // the crew to the host and retires the old class 28 via vt+8. This marks it
            // state 3 (0x4E05D0 through 0x5A3830 L164) without deleting it.
            // Its empty crew gets no copies. The discarded Stop still costs the arrival's
            // own rand(0x296) (0x568870, 0x6F65C0, 0x5D7110).
            // The new hood at this index gets neither that Stop nor its animation state.
            const int after = person_class(all[idx1 - 1], idx1, &commands_);
            IRng& draws = rng ? *rng : local_rng;
            if (after == 28 || after == 31)
                stand_4C3DD0(idx1, entities, orders, movement, draws);
            else if (cls == 28 && after == 29)
                (void)draws.next_u32();
        }
    }
    // Teamsched round 10: 0x4C3DD0 case 3 (@0x4C4FF2-@0x4C5043): a class 28 / 31 man in mode 3
    // with no +0x54, not held (+0x84 & 0x80), whose +0x68 is not done
    // (a done one is dropped, +0x150 &= ~0xC) takes the kind-4 order again and its
    // copy goes over his +0x114. Was: not made (he stood with no order).
    // With a +0x54 (@0x4C3EF6-@0x4C3FA2, no held test): his meeting done (+0x1C; the
    // recode's done meetings are gone by now) -> his +0x88 to +0x140 (|= 0x40), the current
    // record re-made as kind 16 to the gang's base spot (0x6E1350), +0x150 &= ~0xC, +0x68 := 0.
    // Was: he stood on his order in mode 3 for good.
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.week_order_mode != kModeAtMeeting) continue;
        const auto idx1 = static_cast<std::uint32_t>(i) + 1;
        if (gone(e)) continue;
        const int cls = person_class(e, idx1, &commands_);
        if (cls != 28 && cls != 31) continue;
        const OrderQueue* q = orders.queue(i);
        if (q && q->has_current()) {
            if (find(meeting_of(idx1)) != nullptr) continue;
            orders.meeting_exit_4C3DD0(i, e, movement);
            e.week_order_mode = kModeNormal;
            continue;
        }
        if (e.arrested) continue;
        if (find(meeting_of(idx1)) == nullptr) {
            e.week_order_mode = kModeNormal;
            continue;
        }
        stand_4C3DD0(idx1, entities, orders, movement, rng ? *rng : local_rng);
    }

    const std::uint8_t phase = phase_;
    ++phase_;   // city+0x504 steps after the heavy branch (0x663EF0)

    for (Meeting& m : meetings_) {
        if (m.done) continue;
        if (!m.listed) continue;   // 0x663EF0 walks city +0x2A8 only
        // P3: 0x663EF0 L547, ((+0x20 byte) + (city+0x504 >> 1)) & 0xF == 0: once per 16
        // heavy ticks (32 ticks) at every speed, phased by the id.
        if (!update_due(m.id - 1, phase)) continue;   // +0x20 = the serial (id - 1)

        // 0x522EA0: list A members whose +0x24 & 0x38000000 is set leave it (0x523E30).
        // Nobody checks in here (the check-in is the man's own update, above). A leader lost on
        // the way never hosted (the host is written only by a check-in), so his men stay in list
        // A and the meeting stands to the rollover's purge (0x663A00, purge_week), as retail.
        std::vector<std::uint32_t> still;
        still.reserve(m.en_route.size());
        for (std::uint32_t idx1 : m.en_route) {
            if (idx1 == 0 || idx1 > all.size()) continue;
            if (gone(all[idx1 - 1])) continue;
            still.push_back(idx1);
        }
        m.en_route = std::move(still);

        // P2 / P3: finish only when list A is empty (0x522EA0); there is no
        // age and no timeout (the recode's quarter-week watchdog is retired).
        if (m.en_route.empty()) {
            if (m.host_index1 == 0 && m.arrived.empty())
                m.done = true;   // nobody made it
            else
                finish(m, entities, orders);
        }
    }
    meetings_.erase(std::remove_if(meetings_.begin(), meetings_.end(),
                                   [](const Meeting& m) { return m.done; }),
                    meetings_.end());
}

}  // namespace goc::core
