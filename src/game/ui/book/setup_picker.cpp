#include "game/ui/book/setup_picker.h"

#include <algorithm>
#include <cstring>

#include "core/economy/economy.h"
#include "core/sim/business_rows.h"
#include "core/sim/world.h"
#include "data/scenario/econ_state.h"
#include "data/xtx/xtx_tables.h"

namespace goc::game::ui::book {

namespace {

std::string legal_name(const data::EconomicsTable* names, int k) {
    if (names && k >= 0 && static_cast<std::size_t>(k) < names->size())
        return (*names)[static_cast<std::size_t>(k)].name;
    return "Business " + std::to_string(k);
}

}  // namespace

std::array<std::vector<SetupRow>, kSetupCats> setup_lists(const data::EconState& st,
                                                          const data::EconomicsTable* names,
                                                          int size_cap, bool illegal) {
    std::array<std::vector<SetupRow>, kSetupCats> out;
    const int nrec = static_cast<int>(st.records.size());
    const auto size_of = [&](int k) {
        return k >= 0 && k < nrec ? st.records[static_cast<std::size_t>(k)].size : 0;
    };
    const auto add = [&](int list, int rec, int kind, int mode) {
        if (rec < 0 || rec >= nrec || size_of(rec) > size_cap) return;
        out[static_cast<std::size_t>(list)].push_back(
            {legal_name(names, rec), kind, mode, size_of(rec)});
    };
    // The EconState groups are in their logical order (0 Commercial, 1
    // Industrial, 4 Warehouse, 5 Charity, 7 Interactive residential); the
    // retail manager's storage order swaps 3 / 4,
    // which is why 0x541510 reads the Warehouse start at manager +0x30.
    // List 0 (0x541510): the record index from 0, Commercial's count.
    for (int i = 0; i < st.group_counts[0]; ++i) add(0, i, i, 3);
    // List 1: Industrial less 124 and 139, by absolute index.
    const int s1 = st.group_starts[1];
    for (int i = 0; i < st.group_counts[1]; ++i)
        if (s1 + i != 124 && s1 + i != 139) add(1, s1 + i, s1 + i, 3);
    // the Warehouse group's first record, mode 6, kind 0.
    add(1, st.group_starts[4], 0, 6);
    // List 2: Interactive residential, mode 9, kind = the index in
    // the group.
    for (int i = 0; i < st.group_counts[7]; ++i) add(2, st.group_starts[7] + i, i, 9);
    // List 3: the Charity group's first record, mode 7, kind 0.
    add(3, st.group_starts[5], 0, 7);
    // List 4: with +12620 set, the 15 illegal types, mode 2, size
    // byte 1 (no cap test).
    if (illegal)
        for (int t = 0; t < 15; ++t) out[4].push_back({core::illegal_row_name(t), t, 2, 1});
    return out;
}

bool setup_open(SetupPicker& p, const data::EconState& st, const data::EconomicsTable* names,
                const StripCoverCache& phase) {
    setup_close(p);
    p.lists = setup_lists(st, names, phase.cover.size_cap, phase.cover.illegal);
    p.sites = phase.sites;
    // 0x5419A0: every tab 0, an empty list's 2.
    for (int i = 0; i < kSetupCats; ++i)
        p.cat_state[static_cast<std::size_t>(i)] =
            p.lists[static_cast<std::size_t>(i)].empty() ? 2 : 0;
    // 0x5419F0 from -1: the first tab at 0 becomes the current one, lit.
    for (int i = 0; i < kSetupCats && p.cat < 0; ++i)
        if (p.cat_state[static_cast<std::size_t>(i)] == 0) {
            p.cat = i;
            p.cat_state[static_cast<std::size_t>(i)] = 1;
        }
    if (p.cat < 0) {
        setup_close(p);   // 0x5B1D70: 0x5424B0(0)
        return false;
    }
    p.open = true;   // 0x5424B0(1)
    return true;
}

void setup_claim_focus(SetupPicker& p, bool other_edit_has_it, std::uint32_t now_ms) {
    if (!p.open || other_edit_has_it) return;
    p.box.focus = true;   // 0x5FBB70
    p.box.caret_on = false;   // 0x5FA5A0: hidden, the blink deadline 500 ms out
    p.box.blink_ms = now_ms + 500;
}

bool setup_prefix_search(const std::string& name, const std::vector<SetupRow>& rows, int* idx) {
    const int count = static_cast<int>(rows.size());
    if (count <= 0 || name.empty()) return false;   // retail would read entry -1 on an empty list
    const std::size_t len = name.size();
    const auto cmp = [&](int i) {
        return std::strncmp(name.c_str(), rows[static_cast<std::size_t>(i)].name.c_str(), len);
    };
    int lo = 0, hi = count - 1, mid = 0;
    bool found = false;
    while (true) {   // 0x5418D0
        mid = lo + ((hi - lo) >> 1);
        const int c = cmp(mid);
        if (c < 0) hi = mid - 1;
        else if (c > 0) lo = mid + 1;
        else found = true;
        if (found) break;
        if (hi < lo) return false;
    }
    int v10 = mid, v6 = mid;
    do {   // back while the entry before matches; entry 0 itself is never tested
        v10 = v6;
        --v6;
    } while (v6 > 0 && cmp(v6) == 0);
    *idx = v10;
    return true;
}

bool setup_type_ahead(SetupPicker& p) {
    if (!p.open) return false;
    std::string t = p.box.text;   // 0x541B90: trailing spaces cut, never the first character
    for (std::size_t i = t.size(); i > 1 && t[i - 1] == ' '; --i) t.resize(i - 1);
    const std::vector<SetupRow>& rows = p.rows();
    int idx = 0;
    if (t.empty() || !setup_prefix_search(t, rows, &idx)) {
        p.sel = -1;   // +13452 := 0
        return false;
    }
    const int count = static_cast<int>(rows.size());
    p.scroll = idx;
    if (p.scroll + kSetupRows > count) p.scroll = std::max(0, count - kSetupRows);
    p.sel = idx;
    p.sel_raw = idx;
    return setup_pick_row(p, idx - p.scroll);   // 0x541FA0 then 0x542540
}

bool setup_box_type(SetupPicker& p, const std::string& text, std::size_t cap, std::uint32_t now_ms) {
    if (!setup_has_keyboard(p)) return false;
    bool found = false;
    edit_for_each_cp(text, [&](unsigned cp) {
        p.box.blink_ms = now_ms + 500;   // 0x5FAAF0
        p.box.caret_on = true;
        if (cp > 0xFFu || cp <= 0x1Fu || !edit_char_ok(cp)) return;
        (void)edit_insert(p.box.text, p.box.caret, cap, static_cast<char>(static_cast<unsigned char>(cp)));
        found = setup_type_ahead(p) || found;   // message 9, inserted or refused
    });
    return found;
}

bool setup_box_backspace(SetupPicker& p, std::uint32_t now_ms) {
    if (!setup_has_keyboard(p)) return false;
    p.box.blink_ms = now_ms + 500;
    p.box.caret_on = true;
    edit_backspace(p.box.text, p.box.caret);
    return setup_type_ahead(p);   // 0x5FAAF0: posted even at column 0
}

bool setup_box_key(SetupPicker& p, EditKey k, std::size_t cap, std::uint32_t now_ms) {
    if (!setup_has_keyboard(p)) return false;
    p.box.blink_ms = now_ms + 500;
    p.box.caret_on = true;
    edit_key(p.box.text, p.box.caret, cap, k);
    return k == EditKey::Delete ? setup_type_ahead(p) : false;   // 0x5FB400 posts; the caret keys none
}

void setup_close(SetupPicker& p) { p = SetupPicker{}; }

void setup_tab(SetupPicker& p, int i) {
    if (!p.open || i < 0 || i >= kSetupCats || i == p.cat ||
        p.cat_state[static_cast<std::size_t>(i)] == 2)
        return;
    // 0x5423C0: the old tab's state 0, the new one current; 0x5419F0
    // lights it, takes its list and zeroes the view's top +13436 and the
    // selection +13440; 0x541FA0 rebuilds the rows. The selection
    // flag +13452 stays, so after an earlier pick row 0 of the new list is
    // the highlighted one, and 0x5B82F0's per-frame 0x541F70 re-reads it as
    // the staged type.
    if (p.cat >= 0) p.cat_state[static_cast<std::size_t>(p.cat)] = 0;
    p.cat = i;
    p.cat_state[static_cast<std::size_t>(i)] = 1;
    p.scroll = 0;
    p.box.text.clear();   // 0x5419F0: 0x5FB5F0(box, "") and the chosen flag off
    p.box.caret = 0;
    // GAPUI: with the box up (always, while the picker is) 0x5419F0 also drops the chosen flag
    // (this[156] := 0), so the new list shows no highlight; the staged type is the row
    // 0x541F70 re-reads at +13440 (0), as before.
    if (p.sel >= 0) setup_pick_row(p, 0);
    p.sel = -1;
    p.sel_raw = 0;   // the view's top and the row both 0
}

void setup_page(SetupPicker& p, int dir) {
    if (!p.open) return;
    const int n = static_cast<int>(p.rows().size());
    if (dir < 0)
        p.scroll = std::max(0, p.scroll - kSetupRows);
    else if (p.scroll + kSetupRows < n)
        p.scroll = std::max(0, std::min(p.scroll + kSetupRows, n - kSetupRows));
}

bool setup_keys(SetupPicker& p, bool down, bool pgdn, bool up, bool pgup, bool fix_bugs) {
    if (!p.open || !(down || pgdn || up || pgup)) return false;
    const int count = static_cast<int>(p.rows().size());
    int& top = p.scroll;
    int& sel = p.sel_raw;
    if (down) {
        ++sel;
        if (top + kSetupRows <= sel) {
            ++top;
            if (top + kSetupRows > count) {
                const int t = count - kSetupRows;
                top = std::max(0, t);
                if (count <= sel) sel = t + kSetupRows - 1;
            }
        }
    }
    if (pgdn) {
        top += kSetupRows;
        sel = top;
        if (top + kSetupRows > count) {
            top = count - kSetupRows;
            sel = count - kSetupRows;
            if (top < 0) {
                top = 0;
                sel = count - 1;
            }
        }
    }
    if (up) {
        --sel;
        if (sel == -1) sel = 0;
        if (sel < top) top = std::max(0, top - 1);
    }
    if (pgup) {
        top -= kSetupRows;
        sel = top;
        if (top < 0) top = sel = 0;
    }
    if (fix_bugs) {
        top = std::clamp(top, 0, std::max(0, count - kSetupRows));
        sel = count ? std::clamp(sel, 0, count - 1) : -1;
    }
    p.sel = sel;   // +13452 := 1
    if (sel >= 0 && sel < count) {
        const SetupRow& r = p.rows()[static_cast<std::size_t>(sel)];   // 0x541F70
        p.kind = r.kind;
        p.mode = r.mode;
        p.size = r.size;
        p.name = r.name;
    }
    return true;
}

bool setup_pick_row(SetupPicker& p, int i) {
    if (!p.open || i < 0 || i >= kSetupRows) return false;
    const int idx = p.scroll + i;
    const std::vector<SetupRow>& rows = p.rows();
    if (idx >= static_cast<int>(rows.size())) return false;
    p.sel = idx;
    p.sel_raw = idx;
    const SetupRow& r = rows[static_cast<std::size_t>(idx)];
    p.kind = r.kind;   // 0x541F70: +12624 = entry +4
    p.mode = r.mode;   //           +12628 = entry +8
    p.size = r.size;
    p.name = r.name;   // 0x5B82F0: 0x541D20(kind, mode)'s name
    return true;
}

bool setup_restore(SetupPicker& p, int mode, int kind) {
    if (!p.open) return false;
    for (int c = 0; c < kSetupCats; ++c) {
        const auto& rows = p.lists[static_cast<std::size_t>(c)];
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].mode == mode && rows[i].kind == kind) {
                if (p.cat >= 0) p.cat_state[static_cast<std::size_t>(p.cat)] = 0;
                p.cat = c;
                p.cat_state[static_cast<std::size_t>(c)] = 1;
                p.scroll = static_cast<int>(i) / kSetupRows * kSetupRows;
                return setup_pick_row(p, static_cast<int>(i) - p.scroll);
            }
    }
    return false;
}

bool setup_site_ok(const core::World& w, const SetupPicker& p, int fc, int fr, int human) {
    if (p.kind < 0 || p.mode == 0 || human < 0 || !w.grid()) return false;
    const SiteMask* m = setup_row_mask(p.sites, p.mode, p.size);
    return m && m->test(fc, fr);
}

bool setup_stage_ok(const core::World& w, const SetupPicker& p, int fc, int fr, int human) {
    // GAPUI: the staged cell may be the footprint's mean (0x5B8DC0 case 2; an Edit re-open stages the
    // booked order's cell), so a ring's is its block centre, which the ring mask (size 8) leaves out:
    // the centre stands for the ring's corner.
    if (p.mode != 2 && (p.size == 8 || p.size == 9) && fc % 5 == 2 && fr % 5 == 2)
        return setup_site_ok(w, p, fc - 1, fr - 1, human);
    return setup_site_ok(w, p, fc, fr, human);
}

std::int32_t setup_quote(const core::World& w, const SetupPicker& p, int fc, int fr) {
    if (p.kind < 0 || !w.grid() || !w.economy()) return 0;
    // GAPUI: 0x5B82F0 quotes at the selection's mean cell (0x408454), the block centre of a ring.
    if (const auto m = setup_mean_cell(setup_footprint(p.size, fc, fr)); m.first >= 0) {
        fc = m.first;
        fr = m.second;
    }
    const core::Cell* c = w.grid()->at(static_cast<std::uint32_t>(fc),
                                       static_cast<std::uint32_t>(fr));
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = w.grid()->at(c->master_col, c->master_row);
    if (!c) return 0;
    // 0x5271C0 modes 2 (kinds other than 2 / 8), 3 and 9 take max(formula,
    // vt+0xE0(15)); on the Lot that is 0x408E1D -> 0x527530 = 6 * ELC[LV >> 4] / 5.
    const int q = w.economy()->quote_setup(
        p.mode, p.kind, c->land_value, w.economy()->quote_empty_land(c->land_value));
    return q > 0 ? q : 0;
}

SetupHover setup_hover(const core::World& w, const SetupPicker& p, int human, int map_x,
                       int map_y) {
    SetupHover h;
    // 0x756790: integer division as idiv (truncating), the row's +3.
    const int col = map_x / 20, row = (map_y + 3) / 20;
    const int cx = 20 * col, cy = 20 * row;
    const int bc = col % 5, br = row % 5;   // v17 / v6
    // 0x401CC1 (0x411D30) tests the Rooftop child's +0x1F8
    // bitmap, which 0x5B78F0 (0x542540 -> thunk 0x404232; message flags 3, [2] =
    // panel +0x2E08) points at the panel's +0x2E08. 0x542540 has just copied the
    // staged row's mask there: 0x5AAE30 (ecx = +0x2DAC, `add ecx, 5Ch`) per size, then
    // +0x10C for a mode-2 row. So the hover is the row's mask alone: no land-value
    // test and no human gate.
    (void)w;
    (void)human;
    const SiteMask* mask = p.kind >= 0 ? setup_row_mask(p.sites, p.mode, p.size) : nullptr;
    const auto ok = [&] { return mask && mask->test(col, row); };
    switch (p.size) {   // +444
        case 1:
            if (!ok()) return h;
            h = {true, cx, cy, cx + 20, cy + 20, false};
            break;
        case 3:
            if (bc == 2 && (br == 1 || br == 3) && ok()) {
                h = {true, cx - 20, cy, cx + 40, cy + 20, false};
            } else if (((bc == 1 && br == 2) || (bc == 3 && br == 2)) && ok()) {
                h = {true, cx, cy - 20, cx + 20, cy + 40, false};
            }
            break;
        case 8:
        case 9: {
            if (!ok()) return h;
            const int x0 = 100 * (col / 5) + 20, y0 = 100 * (row / 5) + 20;
            h = {true, x0, y0, x0 + 60, y0 + 60, p.size == 8};
            break;
        }
        default:
            break;
    }
    return h;
}


SetupCells setup_footprint(int size, int col, int row) {
    SetupCells out;
    const int bc = col % 5, br = row % 5, ox = col - bc, oy = row - br;
    switch (size) {
        case 3:
            if (bc == 2 && (br == 1 || br == 3)) out = {{col - 1, row}, {col, row}, {col + 1, row}};
            else if ((bc == 1 || bc == 3) && br == 2) out = {{col, row - 1}, {col, row}, {col, row + 1}};
            break;
        case 8:
        case 9:
            for (int y = 1; y <= 3; ++y)
                for (int x = 1; x <= 3; ++x)
                    if (size == 9 || x != 2 || y != 2) out.push_back({ox + x, oy + y});
            break;
        default:
            out = {{col, row}};   // size 1 (0x4EE080 case 1) and the recode's other sizes
            break;
    }
    return out;
}

int setup_size(const data::EconState& st, int mode, int kind) {
    int rec = -1;
    switch (mode) {
        case 2: return 1;
        case 3: rec = kind; break;
        case 6: rec = st.group_starts[4] + kind; break;
        case 7: rec = st.group_starts[5] + kind; break;
        case 9: rec = st.group_starts[7] + kind; break;
        default: return 0;
    }
    return rec >= 0 && rec < static_cast<int>(st.records.size()) ? st.records[static_cast<std::size_t>(rec)].size : 0;
}

std::pair<int, int> setup_mean_cell(const SetupCells& cells) {
    if (cells.empty()) return {-1, -1};
    long sx = 0, sy = 0;
    for (const auto& [x, y] : cells) {
        sx += x;
        sy += y;
    }
    return {static_cast<int>(sx / static_cast<long>(cells.size())),
            static_cast<int>(sy / static_cast<long>(cells.size()))};
}

SetupCells setup_rooftop_pick(const SetupPicker& p, int col, int row) {
    const SiteMask* mask = p.kind >= 0 ? setup_row_mask(p.sites, p.mode, p.size) : nullptr;
    if (!mask || !mask->test(col, row)) return {};   // 0x756790's hover: the mask at the cell
    return setup_footprint(p.size, col, row);   // size 3: empty off the side-middle cells
}

bool setup_plan_pick(const SetupPicker& p, int col, int row, int* ac, int* ar) {
    const int ox = col - col % 5, oy = row - row % 5;
    const SiteMask* mask = p.kind >= 0 ? setup_row_mask(p.sites, p.mode, p.size) : nullptr;
    int n = 0;
    for (int x = ox; x < ox + 5; ++x)
        for (int y = oy; y < oy + 5; ++y)
            if (mask && mask->test(x, y)) ++n;
    if (n == p.size || p.size == 8 || p.size == 9) {
        int c = ox, r = oy;   // 0x4EDEE0: a2 / a3 stay the block origin when nothing is found
        const auto hit = [&](int x, int y) { return mask && mask->test(x, y); };
        if (p.size == 1) {
            bool found = false;
            for (int x = ox; x < ox + 5 && !found; ++x)
                for (int y = oy; y < oy + 5; ++y)
                    if (hit(x, y)) {
                        c = x;
                        r = y;
                        found = true;
                        break;
                    }
        } else if (p.size == 3) {
            if (hit(ox + 2, oy + 1)) { c = ox + 2; r = oy + 1; }
            else if (hit(ox + 3, oy + 2)) { c = ox + 3; r = oy + 2; }
            else if (hit(ox + 2, oy + 3)) { c = ox + 2; r = oy + 3; }
            else if (hit(ox + 1, oy + 2)) { c = ox + 1; r = oy + 2; }
        } else {
            c = ox + 1;
            r = oy + 1;
        }
        *ac = c;
        *ar = r;
        return true;
    }
    *ac = ox + 2;
    *ar = oy + 2;
    return false;
}

}  // namespace goc::game::ui::book
