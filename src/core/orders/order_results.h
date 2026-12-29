// The order-result log and the boss-report text.
//
// Producer: every order end that reports runs 0x6D9CA0 L15 (OTGT+8 & 0x20,
// kOrderReport) -> 0x437DC0, which appends ONE type-0 node to the event
// log dword_7C0038 (type 7 when the reporter's gang is not the local gang
// city+1285): node +0 = the reporter's id (+0x40), payload {+0 the order
// copy, +4 the result code, +8 n, +0xC n x {id, name bytes}} (a5, the
// person list), the cell from the reporter +4/+6. A second report for the
// same order merges into the node (the code rule below; the person lists
// union). The log is emptied once a week by 0x437D70, at the Begin teardown
// 0x5FDDB0 after the planning screen (it stays readable
// there as Last Week's Orders).
//
// Consumer: 0x439B30 composes the current node's line from the 13
// Data\LastWeekReport strings at +0x3F4 (0x437A50) for the reports book's
// order page (0x4ADB50 / 0x4AEF30, gang page tab t1 = 0x4ACFF0 + 0x4ADB50).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "core/orders/orders.h"

namespace goc::core {

// The result codes as the producers pass them (0x4C7DE0 / 0x49B700 /
// 0x4BEF30 / 0x75C870 / the sweep reporters) — the index of the
// LastWeekReport line 0x439B30 prints (code 4 prints line 12).
enum OrderResultCode : std::uint8_t {
    kResultFailed = 0,        // "We failed boss."
    kResultCompleted = 1,     // "Job completed boss."
    kResultOutOfTime = 2,     // "We ran out of time." (0x4C7DE0's default v2)
    kResultOutnumbered = 3,
    kResultReporterDead = 4,  // 0x4C7DE0 v2 = 4 (person +0x24 & 0x38000000)
    kResultRefused = 5,       // "%s refused to pay." (the person list)
    kResultHurt = 6,          // "%s got hurt." (the reporter)
    kResultArrested = 7,      // "%s was arrested." (the reporter, +0x84 & 0x80)
    kResultCancelled = 8,
    kResultNoTakers = 9,
    kResultDidntMakeIt = 10,
    kResultLaughed = 11,      // "%s laughed at you boss." (the person list)
};

// What the job card put on the order, besides its place, target and area: the node's order copy has
// it (0x437DC0), and Retry Order issues the order with it again (0x4AF560).
struct OrderTerms {
    std::uint32_t flags = 0;   // the card's options (kTermFlags)
    std::int32_t money = 0;
    std::uint8_t crew = 0;     // 0 = not known (a node of a save before v308)
    std::uint8_t setup_mode = 3, bkind = 0, recruit_class = 16;
    std::uint8_t target_place = Order::kTargetEntity, target_org = 0;
    std::uint16_t front_col = 0xFFFF, front_row = 0xFFFF;
};
inline constexpr std::uint32_t kTermFlags =
    kOrderAggressive | kOrderAreaSmall | kOrderWeeklyRepeat | kOrderNoDistract | kOrderFleeHost;
inline OrderTerms order_terms(const Order& o) {
    OrderTerms t;
    t.flags = o.flags & kTermFlags;
    t.money = o.money;
    t.crew = o.crew < 1 ? std::uint8_t{1} : o.crew;
    t.setup_mode = o.setup_mode;
    t.bkind = o.bkind;
    t.recruit_class = o.recruit_class;
    t.target_place = o.target_place;
    t.target_org = o.target_place == Order::kTargetEntity ? std::uint8_t{0} : o.target_org;   // as a save keeps it
    t.front_col = o.front_col;
    t.front_row = o.front_row;
    return t;
}

struct OrderResult {
    std::uint32_t reporter_index1 = 0;   // node +0 (the reporter, index + 1)
    std::int8_t gang = -1;               // the reporter's gang (type 0 / 7)
    OrderKind kind = OrderKind::Stand;   // the order copy's kind
    std::uint8_t code = kResultFailed;   // payload +4
    std::uint16_t dest_col = 0xFFFF, dest_row = 0xFFFF;   // the order's cell
    std::vector<std::uint32_t> names_index1;   // payload +0xC (a5) persons
    // The order copy's +24 target person (0x4AF560), GOCS v59.
    std::uint32_t target_index1 = 0;
    // Retail's node holds a COPY OF THE WHOLE ORDER (0x437DC0 runs
    // 0x4011B3 into the node's block), so 0x6C8710 -> 0x6C8EA0 can put the order's area
    // (order+0x24) into the map's selection plane. Empty for a cell / person order and for a
    // node filed before GOCS v192. GOCS v192.
    OrderArea area;
    // The node's person list as 0x4AF490 / 0x4AF560 read it (+0x4654 = the
    // list's count; case 7 re-marks the order's blocks from each listed person's cell /5).
    // Retail stores {id, +62, +63} per person; the recode's listed keepers are not entities,
    // so the cell (col, row) of each listed shop / man is kept. GOCS v192; empty for a node
    // filed before it (Retry stays grey, as before).
    std::vector<std::pair<std::uint16_t, std::uint16_t>> list_cells;
    // (lane choices): the order copy's word +0 (Order::serial). 0x437DC0
    // looks a report up by it alone (node type 0 / 7 and the copy's word +0 equal): a team's
    // copies of one order meet one node, two distinct orders never do. 0 = an unstamped
    // order's node (never merged). GOCS v213 tail.
    std::uint16_t serial = 0;
    // 0x4D2060 (the Intimidate report): per list_cells entry, the listed
    // keeper's +0x28 bit 7 as 0x4D2060 left it (1 = never intimidated: 0x439B30 prints line 2
    // for him, @0x439C3E; 0 = he resisted: the code's own line with his name). Retail reads the
    // bit live off the keeper at display. log_order_result refreshes earlier
    // nodes for the same shop whenever a sweep changes it (0x439B30 L86).
    // Empty / short = 0. GOCS v225 tail.
    std::vector<std::uint8_t> list_late;
    OrderTerms terms;   // GOCS v308 tail
};

// Two nodes' order copies carry the same area (the merge key's area part).
inline bool same_order_area(const OrderArea& a, const OrderArea& b) {
    return a.w == b.w && a.h == b.h && a.bits == b.bits;
}

// The fine cell Last Week's Orders shows for a node: an area order's area
// (the centre of its set bits' bounding box: a block bitmap = the block's middle cell, a cell
// bitmap = that cell; `fw` is the grid's fine width, a bitmap that wide is the cell kind), else
// the node's one destination. (-1, -1) = none.
inline std::pair<int, int> order_result_focus(const OrderResult& r, int fw) {
    if (!r.area.empty()) {
        int x0 = r.area.w, y0 = r.area.h, x1 = -1, y1 = -1;
        for (int y = 0; y < r.area.h; ++y)
            for (int x = 0; x < r.area.w; ++x)
                if (r.area.test(x, y)) {
                    x0 = x < x0 ? x : x0;
                    y0 = y < y0 ? y : y0;
                    x1 = x > x1 ? x : x1;
                    y1 = y > y1 ? y : y1;
                }
        if (x1 >= 0) {
            const bool cells = fw > 0 && r.area.w == fw;
            const int cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
            return cells ? std::pair<int, int>{cx, cy}
                         : std::pair<int, int>{5 * cx + 2, 5 * cy + 2};
        }
    }
    if (r.dest_col != 0xFFFF) return {r.dest_col, r.dest_row};
    return {-1, -1};
}

// 0x437DC0's merge of a second report into an existing node's code
// (the v10 = payload+4 arm before its LABEL_24): equal -> kept; a completed node takes any later
// code (a failure included); a failed node keeps "failed" against a later
// "completed" but takes a specific reason; a specific reason (2..12) sticks.
inline std::uint8_t merge_order_result_code(std::uint8_t old_code,
                                            std::uint8_t new_code) {
    if (new_code == old_code) return old_code;
    if (old_code == kResultCompleted) return new_code;
    if (old_code != kResultFailed) return old_code;
    return new_code == kResultCompleted ? std::uint8_t{kResultFailed}
                                        : new_code;
}

// The %s fill of a LastWeekReport line (retail sprintf with one string).
inline std::string order_result_fill(const std::string& fmt,
                                     const std::string& arg) {
    const std::size_t p = fmt.find("%s");
    if (p == std::string::npos) return fmt;
    return fmt.substr(0, p) + arg + fmt.substr(p + 2);
}

// 0x439B30 OrdersBook_FormatCurrentText: the line for one node. `lines` =
// the 13 LastWeekReport strings (missing slots print empty); `name` maps a
// person index1 to its "%s %s" two-part name (vt+0x70(15) vt+0x74(15)),
// empty when the person is gone; `cursor` = the person-list cursor +0x328
// (clamped to the list like @0x439BC6). Codes 12+ leave the buffer as it
// was (the default arm): empty here.
// The 5 / 11 arm: the listed person under the cursor (v4[3][cursor]); a person that is gone
// prints the code's line with "A DEAD MAN"; else his +0x28 bit 7 set prints line 2 (+1020,
// @0x439C3E), clear the code's line with his name. A node whose list is shops (list_cells: the
// recode's keepers are cells, 0x4D2060) names the keeper through `cell_name`
// (empty = no keeper there any more) and reads the bit from list_late.
inline std::string format_order_result(
    const OrderResult& r, const std::vector<std::string>& lines,
    const std::function<std::string(std::uint32_t)>& name,
    std::size_t cursor = 0,
    const std::function<std::string(std::uint16_t, std::uint16_t)>& cell_name = {}) {
    const auto line = [&](std::size_t i) -> std::string {
        return i < lines.size() ? lines[i] : std::string();
    };
    switch (r.code) {
        case 0: case 1: case 2: case 3: case 8: case 9: case 10:
            return line(r.code);
        case 4:
            return line(12);   // sprintf(+0x424) = the 13th line, no args
        case 5:
        case 11: {
            // 0x4D0F90: an Extort list can mix keepers (id
            // zero, named by their shop) and indexed people in walk order.
            if (r.kind == OrderKind::ExtortBusiness && !r.list_cells.empty() &&
                cursor >= r.list_cells.size()) cursor = r.list_cells.size() - 1;
            if (!r.list_cells.empty() && (r.names_index1.empty() ||
                (r.kind == OrderKind::ExtortBusiness && cursor < r.names_index1.size() &&
                 !r.names_index1[cursor]))) {
                const std::size_t nl = r.list_cells.size();
                if (cursor >= nl) cursor = nl - 1;
                const auto [lc, lr] = r.list_cells[cursor];
                const std::string nm = cell_name ? cell_name(lc, lr) : std::string();
                if (nm.empty()) return order_result_fill(line(r.code), "A DEAD MAN");
                if (cursor < r.list_late.size() && r.list_late[cursor] != 0)
                    return order_result_fill(line(2), nm);
                return order_result_fill(line(r.code), nm);
            }
            const std::size_t n = r.names_index1.size();
            if (cursor >= n && n) cursor = n - 1;
            const std::uint32_t who = n ? r.names_index1[cursor] : 0;
            const std::string nm = who ? name(who) : std::string();
            return order_result_fill(line(r.code),
                                     nm.empty() ? std::string("A DEAD MAN")
                                                : nm);
        }
        case 6:
        case 7:
            return order_result_fill(line(r.code), name(r.reporter_index1));
        default:
            return std::string();
    }
}

}  // namespace goc::core
