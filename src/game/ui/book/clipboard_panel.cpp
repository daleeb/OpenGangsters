#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/gang_tabs.h"
#include "game/ui/book/payroll_card.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/edit_line.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <set>
#include <string_view>

#include "core/sim/command_tabs.h"
#include "core/sim/keeper_attitudes.h"
#include "core/sim/world.h"
#include "game/app_context.h"
#include "game/cell_info.h"
#include "game/pixel_font.h"
#include "game/spr_font.h"
#include "game/setup_cover.h"
#include "game/target_gate.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/hud_style.h"
#include "game/ui/verb_picker.h"
#include "game/world_queries.h"
#include "present/views/gang_text.h"

namespace goc::game::ui::book {

namespace {

// Strip records (0x473150; both rungs share banks, frames and counts).
struct ClipStrip {
    bool bank_c;   // ClipC instead of ClipB
    std::uint8_t base, lit, dis, n;
};
inline constexpr ClipStrip kCatStrip[4] = {
    {false, 0, 1, 9, 8},        // +28  People
    {false, 85, 86, 93, 7},     // +172 Buildings
    {false, 224, 225, 228, 2},  // +428 Audit
    {false, 209, 210, 217, 7},  // +300 Bribed
};
inline constexpr ClipStrip kPeopleSub[8] = {
    {false, 17, 18, 25, 7}, {false, 32, 33, 36, 3}, {false, 39, 40, 41, 1},
    {false, 42, 43, 50, 7}, {false, 57, 58, 62, 4}, {false, 66, 67, 68, 1},
    {false, 69, 70, 74, 4}, {false, 78, 79, 82, 3},
};
inline constexpr ClipStrip kBuildSub[7] = {
    {false, 100, 101, 109, 8}, {false, 117, 118, 126, 8}, {false, 134, 135, 143, 8},
    {false, 151, 152, 158, 6}, {false, 164, 165, 172, 7}, {false, 179, 180, 187, 7},
    {false, 194, 195, 202, 7},
};
inline constexpr ClipStrip kBribedSub[7] = {
    {true, 0, 1, 7, 6},       {false, 32, 33, 36, 3}, {false, 42, 43, 50, 7},
    {false, 57, 58, 62, 4},   {false, 66, 67, 68, 1}, {false, 69, 70, 74, 4},
    {false, 78, 79, 82, 3},
};
// Mode 3's lists (32..59): first index per category, 0x50AB60.
inline constexpr int kBribedFirst[7] = {32, 38, 41, 48, 52, 53, 57};

inline constexpr B kCatPos{47, 258, 51, 323};
inline constexpr B kSubPos{67, 259, 80, 332};
inline constexpr B kTrayPos{285, 326, 355, 495};
inline constexpr B kCloseB{301, 256, 362, 321};
inline constexpr B kUpB{308, 416, 367, 381};
inline constexpr B kDownB{308, 446, 367, 430};
// The search box is retail's edit window. The record +502
// is {x, y, count, width}: {102, 274, 18, 168} / {123, 335, 24, 224}. The
// factory 0x62A1D0 opens the window at (x, y - 3) on the 640 rung ((x, y) +
// the book's origin on the 800 rung), and the edit init 0x5FADD0 then sizes
// it from the page font (+344 = mgmt+17908): the width is the measure
// 0x6A31E0 of `count` 'W's (+88 = +304), the height the font's line height
// (+92 = +308, 0x6A3260). Font.spr 'W' advances 9 + the CText spacing 1 on
// both rungs, the line heights are
// 15 / 21: 180 x 15 at (102, 271), 240 x 21 at
// (123, 335). The text draws from the window's top-left (0x5FADD0 L146:
// 0x40384B at 0, 0). The recode took the count for the height.
inline constexpr B kSearchB{102, 271, 123, 335};
inline constexpr int kSearchW6 = 18 * 10, kSearchH6 = 15;   // the 640 rung
inline constexpr int kSearchW8 = 24 * 10, kSearchH8 = 21;   // the 800 rung
WidgetRect search_rect(const PageSpace& ps) {
    return {ps.BX(kSearchB), ps.BY(kSearchB),
            static_cast<int>(static_cast<float>(ps.hi ? kSearchW8 : kSearchW6) * ps.s),
            static_cast<int>(static_cast<float>(ps.hi ? kSearchH8 : kSearchH6) * ps.s)};
}

// The t5 / t6 / t8 item offsets (2.3).
B cat_item(int i) {
    return {static_cast<short>(kCatPos.x6 + 3), static_cast<short>(kCatPos.y6 + 4 + 26 * i),
            static_cast<short>(kCatPos.x8 + 1), static_cast<short>(kCatPos.y8 + 3 + 32 * i)};
}
B sub_item(int i) {
    return {static_cast<short>(kSubPos.x6 + 5), static_cast<short>(kSubPos.y6 + 7 + 26 * i),
            static_cast<short>(kSubPos.x8 + 2), static_cast<short>(kSubPos.y8 + 4 + 32 * i)};
}
B tray_item(int i) {
    static constexpr short kY6[2] = {81, 117}, kY8[2] = {9, 54};
    return {static_cast<short>(kTrayPos.x6 + 8), static_cast<short>(kTrayPos.y6 + kY6[i]),
            static_cast<short>(kTrayPos.x8 + 2), static_cast<short>(kTrayPos.y8 + kY8[i])};
}
B row_b(int i) {
    return {102, static_cast<short>(291 + 17 * i), 124, static_cast<short>(364 + 21 * i)};
}
B row_flag_b(int i) {
    return {262, static_cast<short>(288 + 17 * i), 322, static_cast<short>(362 + 21 * i)};
}

const assets::SpriteBank* cb_bank(const BookContext& bx, const PageSpace& ps, bool c) {
    const auto& b = book_bank(bx.app.assets, ps.hi, c ? bx.app.assets.mg_cc : bx.app.assets.mg_cb);
    return b ? &*b : nullptr;
}

// A piece's hit rect: its frame at the record plus the frame's hot spot, as
// every retail piece is painted (0x629820 -> 0x6A0820).
WidgetRect frame_rect(const BookContext& bx, const PageSpace& ps, const B& b, std::size_t fr,
                      bool c = false) {
    int w = ps.W(24), h = ps.W(24), hx = 0, hy = 0;
    const assets::SpriteBank* bk = cb_bank(bx, ps, c);
    if (bk && fr < bk->size() && (*bk)[fr].w > 0) {
        const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
        w = static_cast<int>(static_cast<float>((*bk)[fr].w) * sc);
        h = static_cast<int>(static_cast<float>((*bk)[fr].h) * sc);
        hx = static_cast<int>(static_cast<float>((*bk)[fr].hotspot_x) * sc);
        hy = static_cast<int>(static_cast<float>((*bk)[fr].hotspot_y) * sc);
    }
    return {ps.BX(b) + hx, ps.BY(b) + hy, w, h};
}

// The +11588 edit box's fill (the window of search_rect, colours 87 on 245).
void fill_search_band(const BookContext& bx, const BookPaint& p) {
    const AppAssets& a = bx.app.assets;
    if (!a.pal) return;
    const WidgetRect r = search_rect(p.ps);
    fill_rect_alpha(p.out, r.x, r.y, r.w, r.h, (*a.pal)[245], 255);
}

int human_of(const BookContext& bx) { return human_gang_idx(bx.app.world); }

// Gang by the colour that strips 2-5 and the territory slots name
// (W bytes[532 + leader+248], 0x6DDEE0); -1 = none.
int gang_of_colour(const core::World& w, int colour) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].colour_index == colour && w.gangs()[g].active)
            return static_cast<int>(g);
    return -1;
}

// -1 while the tabs show the four gangs that he is none of (gang_tabs.h).
int own_colour(const BookContext& bx) {
    const int h = human_of(bx);
    const int row = h >= 0 ? bx.app.world.gangs()[static_cast<std::size_t>(h)].colour_index : 0;
    return row / kGangs == gang_tab_row(bx, 0) / kGangs ? row : -1;
}

// 0x503880: always "%s, %s" (surname, forename), even with an empty surname
// (6).
std::string row_text(const std::string& first, const std::string& sur) {
    return sur + ", " + first;
}

// 0x503880: a known gangster's row wears his gang's colour (byte_7AF9FC).
int row_ink(const BookContext& bx, const core::Entity& e) {
    const int h = human_of(bx);
    if (e.raw_tag >= 26 && e.raw_tag <= 31 && e.gang >= 0 && e.identity_known_to(h)) {
        const int c = bx.app.world.gangs()[static_cast<std::size_t>(e.gang)].colour_index;
        if (is_gang(c)) return kGangInk[static_cast<std::size_t>(c)];
    }
    return 0;
}

bool known_rival(const core::Entity& e, int h) {
    return e.alive && e.identity_known_to(h);
}

// Retail B(p) (vt+60): the recode keeps it only for the police payroll.
bool bribed_by(const core::Entity& e, int h) {
    return h >= 0 && h < 4 && e.raw_tag >= 17 && e.raw_tag <= 20 &&
           (e.payroll_flags & (1u << static_cast<unsigned>(h))) != 0;
}

void add_person(const BookContext& bx, std::vector<ClipRow>& out, std::size_t i, int h) {
    const core::Entity& e = bx.app.world.entities().all()[i];
    ClipRow r;
    r.ent = i;
    if (!bx.wq.person_ident(e, r.first, r.sur)) return;
    r.text = row_text(r.first, r.sur);
    r.ink = row_ink(bx, e);
    r.tick = bribed_by(e, h);
    out.push_back(std::move(r));
}

// Tiles of every master with a business proprietor (tile.vt+168). Filled once
// per list call; a city has a few hundred.
template <typename F>
void each_master(const core::World& w, F&& fn) {
    if (!w.grid()) return;
    for (const core::Cell& c : w.grid()->cells()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        fn(c);
    }
}

// Building class: 0x506A90 files every fine cell whose GetType (vt+0x20) is 1..10
// by vt+0x40 = 0x61F870 (game::cell_category) into the list groups: class 0 -> strip
// category 0, 1 -> 1, 3 and 7 -> 2, 6 -> 3, 5 -> 4, 9 -> 5, 2 -> 6; 8 (and 4) are on no list
// (0x506A90 L527 `continue`). -1 = not listed. (was the Economics Type plus the
// cell dispatch.)
int building_cat(const BookContext& bx, const core::Cell& c) {
    if (c.kind_code < 1 || c.kind_code > 10) return -1;
    switch (game::cell_category(c, human_of(bx))) {
        case 0: return 0;
        case 1: return 1;
        case 3: case 7: return 2;
        case 6: return 3;
        case 5: return 4;
        case 9: return 5;
        case 2: return 6;
        default: return -1;
    }
}

// The four-gang territory slots: does `gang` hold this block (0x505C60's
// vt+88 owned | vt+96 protected)?
bool held_by(const core::Cell& c, int gang) {
    if (gang < 0) return false;
    return (c.premises && c.premises->owner_gang == gang) || c.runner_gang == gang ||
           c.racket_gang == gang;
}

bool building_in_slot(const BookContext& bx, const core::Cell& c, int cat, int sub) {
    const core::World& w = bx.app.world;
    const int h = human_of(bx);
    if (building_cat(bx, c) != cat) return false;
    const bool known = c.known_to(h);
    switch (sub) {
        case 0:   // All; an illegal site only once known
            return cat != 5 || known;
        case 1: case 2: case 3: case 4:
            return known && held_by(c, gang_of_colour(w, gang_tab_row(bx, sub - 1)));
        case 5: {
            if (!known) return false;
            for (int k = 0; k < w.gang_slots(); ++k)
                if (held_by(c, gang_of_colour(w, k))) return false;
            return true;
        }
        case 6:   // Owned
            return (c.premises && c.premises->owner_gang == h) || c.runner_gang == h;
        case 7:   // Protected (only the first three categories have it)
            return c.racket_gang == h && !(c.premises && c.premises->owner_gang == h) &&
                   c.runner_gang != h;
        default:
            return false;
    }
}

// The first of a sub strip's four gang tabs, -1 when it has none: the gangsters' and every kind of building's.
int gang_subs(int mode, int cat) {
    return (mode == 0 && cat == 3) || (mode == 3 && cat == 2) ? 2 : mode == 1 && cat >= 0 ? 1 : -1;
}
// The place the switch to the other gangs takes: the eighth of the strip that has only seven.
B gang_switch_at(int mode) { return mode == 1 ? cat_item(7) : sub_item(7); }

const ClipStrip* sub_strip(int mode, int cat) {
    if (cat < 0) return nullptr;
    if (mode == 0 && cat < 8) return &kPeopleSub[cat];
    if (mode == 1 && cat < 7) return &kBuildSub[cat];
    if (mode == 3 && cat < 7) return &kBribedSub[cat];
    return nullptr;
}

// Mode 2 and 3 caps aside, the list index of (mode, cat, sub); -1 = none.
int list_index(int mode, int cat, int sub) {
    if (mode == 0)
        return cat >= 0 && cat < 8 && sub >= 0 && sub < kClipCatSubs[static_cast<std::size_t>(cat)]
                   ? kClipCatFirst[static_cast<std::size_t>(cat)] + sub
                   : -1;
    if (mode == 2) return cat == 0 ? 30 : cat == 1 ? 31 : -1;
    if (mode == 3 && cat >= 0 && cat < 7 && sub >= 0) return kBribedFirst[cat] + sub;
    return -1;
}

ClipMask active_mask(const BookContext& bx) {
    const BookState& st = bx.st;
    if (st.cb.has_report_mask) return st.cb.report_mask;
    // The Audit card's mask {4, 0, 0, 0} (0x5B1D70 case 0x18 ->
    // 0x50B600; 0x5BC170 UI id 24): mode 2 alone, lists 30 / 31.
    if (st.acct_card && st.left_mode == BookLeft::Accountant)
        return clipboard_verb_mask(24, own_colour(bx));
    if (st.left_mode == BookLeft::Lawyer && st.law_orders && st.law_order == 0)
        return clipboard_verb_mask(25, own_colour(bx));   // Bribe Officials
    // U9.3: Recruit's mask is its class's (0x5BB160).
    if (st.order_pending == static_cast<int>(core::OrderKind::Recruit))
        return clipboard_recruit_mask(st.recruit_class, own_colour(bx));
    return clipboard_verb_mask(clipboard_ui_id(st.order_pending), own_colour(bx));
}

// The armed job-card page's data, the page list (0x5AB500's per-arm person list,
// copied to +13076.. and stored by 0x50B600 to clip+1876) and the page plane (the page
// bitmap +11784 the map reads). Retail filters the Clipboard by them while the card composes
// (+11828): the person rows by 0x50B9A0 (a binary search of the page list), the building rows
// by 0x50BBE0 (the cell set in the plane), and the categories by 0x50BD30. PARTIAL: the recode
// builds the page list for Bribe / Intimidate / Kidnap / Assault / Kill and Deliver Money
// (simrest round 5) only (SetupSites *_men); the other pages' occupier lists are not built, so
// those pages keep the old stage gate on person rows and no narrowing of the person categories.
struct ClipPage {
    const std::vector<std::size_t>* list = nullptr;
    const game::SiteMask* plane = nullptr;
};

ClipPage clip_page(const BookContext& bx) {
    ClipPage d;
    const BookState& st = bx.st;
    if (st.order_pending < 0) return d;
    bx.st.strip_cover.refresh(bx.app.world);
    const game::SetupSites& sites = bx.st.strip_cover.sites;
    const int k = st.order_pending;
    d.list = game::target_page_list(sites, k);
    d.plane = game::target_page_plane(sites, k);
    if (!d.plane) d.plane = game::ground_page_plane(sites, k);
    if (!d.plane && k == static_cast<int>(core::OrderKind::BuyPremises)) d.plane = &sites.buy;
    return d;
}

// 0x50B9A0 (modes 0, 2, 3): while the card composes, a person row stays only if the page list
// holds it. A page without a built list keeps the recode's stage gate on its person verbs.
void apply_verb_filter(const BookContext& bx, std::vector<ClipRow>& rows) {
    const BookState& st = bx.st;
    // (a) (lane simrest round 4): the lawyer's Bribe Officials card is job
    // card page 0x19; 0x5B1D70 hands its 0x5AB500 list (sub+0x5D8, the class 0x15 / 0x16 / 0x20 /
    // 0x21 persons on the occupant chain of a type-8 building of civic kind 0 / 1 / 7) to the
    // Clipboard (0x5BB0F0 -> 0x50B600), and 0x50B9A0 keeps only the rows it holds. The mayor
    // (class 0x20: the mayor org ctor 0x4C2E20 writes +0x52 = 32) and the chief (class 0x21:
    // 0x56D040 writes +0x0A = 33) are embedded persons that their builders SetPos (vt+4 ->
    // 0x5D1E50 -> 0x7125C0: off the old cell's chain, onto the new one's) on City Hall (city+9212,
    // 0x4C2FD0) and the police HQ (city+9200, 0x56D040); the recode holds them as rows with no
    // entity standing on World::official_post, so such a row stays when its post cell is lit in
    // the page's plane. The F.B.I. head's post is the F.B.I. HQ (civic kind 3, not lit): off the
    // list, as are the constables and investigators (classes 0x11 / 0x12).
    if (st.left_mode == BookLeft::Lawyer && st.law_orders && st.law_order == 0) {
        bx.st.strip_cover.refresh(bx.app.world);
        const game::SetupSites& sites = bx.st.strip_cover.sites;
        const std::vector<std::size_t>* list = game::page_person_list(sites, 0x19);
        const game::SiteMask* plane = game::page_person_plane(sites, 0x19);
        const core::World& w = bx.app.world;
        rows.erase(std::remove_if(rows.begin(), rows.end(),
                                  [&](const ClipRow& r) {
                                      if (r.ent != SIZE_MAX)
                                          return !list || std::find(list->begin(), list->end(),
                                                                    r.ent) == list->end();
                                      if (r.official != kClipOfficialMayor &&
                                          r.official != kClipOfficialChief)
                                          return true;
                                      const core::World::OfficialPost at = w.official_post(
                                          r.official == kClipOfficialMayor
                                              ? core::World::kOfficialMayor
                                              : core::World::kOfficialPoliceChief);
                                      return !plane || at.col < 0 || at.row < 0 ||
                                             !plane->test(at.col, at.row);
                                  }),
                   rows.end());
        return;
    }
    if (st.order_pending < 0) return;
    const ClipPage pg = clip_page(bx);
    const auto k = static_cast<core::OrderKind>(st.order_pending);
    if (pg.list) {
        rows.erase(std::remove_if(rows.begin(), rows.end(),
                                  [&](const ClipRow& r) {
                                      return r.ent == SIZE_MAX ||
                                             std::find(pg.list->begin(), pg.list->end(), r.ent) ==
                                                 pg.list->end();
                                  }),
                   rows.end());
        return;
    }
    if (stage_target_class(k) != StageTargetClass::Person) return;
    const int h = human_of(bx);
    const auto& all = bx.app.world.entities().all();
    rows.erase(std::remove_if(rows.begin(), rows.end(),
                              [&](const ClipRow& r) {
                                  return r.ent == SIZE_MAX ||
                                         !stage_person_ok(all[r.ent], h);
                              }),
               rows.end());
}

// The states of the current mode's columns from the mask + the live lists.
void rebuild_states(const BookContext& bx) {
    ClipboardState& cb = bx.st.cb;
    const ClipMask m = active_mask(bx);
    cb.cat_state.fill(2);
    cb.sub_state.fill(2);
    const auto person_sub_on = [&](int cat, int sub) {
        const int mask = cb.mode == 0 ? m[static_cast<std::size_t>(cat + 1)] : 0xFF;
        if (!(mask & (1 << sub))) return false;
        const int li = list_index(cb.mode, cat, sub);
        if (li < 0) return false;
        auto rows = clipboard_people(bx, li);
        apply_verb_filter(bx, rows);
        return !rows.empty();
    };
    if (cb.mode == 0 || cb.mode == 3) {
        const int cats = cb.mode == 0 ? 8 : 7;
        for (int c = 0; c < cats; ++c) {
            const ClipStrip* ss = sub_strip(cb.mode, c);
            for (int s = 0; ss && s < ss->n; ++s)
                if (person_sub_on(c, s)) {
                    cb.cat_state[static_cast<std::size_t>(c)] = 0;
                    break;
                }
        }
    } else if (cb.mode == 1) {
        for (int c = 0; c < 7; ++c) {
            const int mask = m[static_cast<std::size_t>(c + 9)];
            if (!mask) continue;
            for (int s = 0; s < clipboard_building_subs(c); ++s)
                if ((mask & (1 << clipboard_building_bit(s))) &&
                    !clipboard_buildings(bx, c, s).empty()) {
                    cb.cat_state[static_cast<std::size_t>(c)] = 0;
                    break;
                }
        }
    } else {
        for (int c = 0; c < 2; ++c)
            if (!clipboard_people(bx, list_index(2, c, 0)).empty())
                cb.cat_state[static_cast<std::size_t>(c)] = 0;
    }
    // +11448 == -1: the first enabled category (0x5083A0).
    if (cb.cat < 0 || cb.cat_state[static_cast<std::size_t>(cb.cat)] == 2) {
        cb.cat = -1;
        cb.sub = -1;
        for (int c = 0; c < 8; ++c)
            if (cb.cat_state[static_cast<std::size_t>(c)] != 2) {
                cb.cat = c;
                break;
            }
    }
    if (cb.cat < 0) return;
    cb.cat_state[static_cast<std::size_t>(cb.cat)] = 1;
    const ClipStrip* ss = sub_strip(cb.mode, cb.cat);
    if (!ss) return;
    for (int s = 0; s < ss->n; ++s) {
        bool on = false;
        if (cb.mode == 1) {
            const int mask = m[static_cast<std::size_t>(cb.cat + 9)];
            on = (mask & (1 << clipboard_building_bit(s))) &&
                 !clipboard_buildings(bx, cb.cat, s).empty();
        } else {
            on = person_sub_on(cb.cat, s);
        }
        cb.sub_state[static_cast<std::size_t>(s)] = on ? 0 : 2;
    }
    if (cb.sub < 0 || cb.sub_state[static_cast<std::size_t>(cb.sub)] == 2) {
        cb.sub = -1;
        for (int s = 0; s < ss->n; ++s)
            if (cb.sub_state[static_cast<std::size_t>(s)] != 2) {
                cb.sub = s;
                break;
            }
    }
    if (cb.sub >= 0) cb.sub_state[static_cast<std::size_t>(cb.sub)] = 1;
}

void rebuild_rows(const BookContext& bx) {
    ClipboardState& cb = bx.st.cb;
    cb.rows.clear();
    if (cb.mode == 1) {
        if (cb.cat >= 0 && cb.sub >= 0) cb.rows = clipboard_buildings(bx, cb.cat, cb.sub);
    } else if (cb.cat >= 0) {
        const int li = list_index(cb.mode, cb.cat, cb.mode == 2 ? 0 : cb.sub);
        if (li >= 0) cb.rows = clipboard_people(bx, li);
        apply_verb_filter(bx, cb.rows);
    }
    cb.scroll = std::clamp(cb.scroll, 0, std::max(0, static_cast<int>(cb.rows.size()) - kClipRows));
    if (cb.sel >= static_cast<int>(cb.rows.size())) cb.sel = -1;
}

void rebuild(const BookContext& bx) {
    // Every list rebuild empties the search box (0x5083A0, 0x508FD0,
    // 0x50AA60 L22, 0x50AB60 L77: 0x5FB5F0(box, "") and +1788 := 0).
    bx.st.cb.search.clear();
    bx.st.cb.caret = 0;   // 0x5FB5F0 (the set text): the caret goes to the end of ""
    bx.st.cb.scroll = 0;
    rebuild_states(bx);
    rebuild_rows(bx);
}

// 0x50BD30: for a page with a built list, byte 0 is rebuilt from the surviving
// bytes (bit 0 iff any person category survives, bit 1 iff any building category does; bits
// 2 / 3 are dropped); an empty page list turns every person category off.
ClipMask page_mask(const BookContext& bx) {
    ClipMask m = active_mask(bx);
    const ClipPage pg = clip_page(bx);
    if (!pg.list) return m;
    bool people = false, bld = false;
    for (int c = 0; c < 8 && !people; ++c)
        for (int sb = 0; sb < kClipCatSubs[static_cast<std::size_t>(c)] && !people; ++sb)
            if ((m[static_cast<std::size_t>(c + 1)] & (1 << sb)) &&
                !clipboard_people(bx, list_index(0, c, sb)).empty())
                people = true;
    for (int c = 0; c < 7 && !bld; ++c)
        for (int sb = 0; sb < clipboard_building_subs(c) && !bld; ++sb)
            if ((m[static_cast<std::size_t>(c + 9)] & (1 << clipboard_building_bit(sb))) &&
                !clipboard_buildings(bx, c, sb).empty())
                bld = true;
    m[0] = static_cast<std::uint8_t>((people ? 1 : 0) | (bld ? 2 : 0));
    return m;
}

// Tray bytes from the mask: bit0 People, bit1 Buildings (0x50B600).
void rebuild_tray(const BookContext& bx) {
    ClipboardState& cb = bx.st.cb;
    const ClipMask m = page_mask(bx);
    cb.tray[0] = (m[0] & 1) ? 0 : 2;
    cb.tray[1] = (m[0] & 2) ? 0 : 2;
    if (cb.mode == 0 && cb.tray[0] != 2) cb.tray[0] = 1;
    if (cb.mode == 1 && cb.tray[1] != 2) cb.tray[1] = 1;
}

void set_mode(const BookContext& bx, int mode) {
    ClipboardState& cb = bx.st.cb;
    cb.mode = mode;
    cb.cat = -1;
    cb.sub = -1;
    cb.scroll = 0;
    cb.sel = -1;
    rebuild(bx);
    rebuild_tray(bx);
}

// 0x50F050 / 0x50F3C0: the map's highlight plane (+11644) and its centring,
// which runs only when exactly one building lit.
// Whether a map child is up (+17780 City Plan / +17784 Rooftop, created only while
// the map page shows: 0x414BA0). 0x50F3C0 0x50F050
// recentre through it only.
bool clip_map_up(const BookState& st) {
    return st.right_mode == BookRight::Map || st.left_mode == BookLeft::Map;
}

// The recentre both row pickers end in: the Rooftop child (0x754180(96*x, 96*y, 3)) on the
// cell's TOP-LEFT corner, the City Plan child (0x4EBB10(480*(x/5), 480*(y/5), 4)) on the
// block's top-left corner (no flash rect: a4 3 / 4).
void clip_recentre(BookState& st, int col, int row) {
    if (!clip_map_up(st)) return;
    if (st.map_zoom >= kBookMapRoofLevel) {
        st.map_cx = 96.0f * static_cast<float>(col);
        st.map_cy = 96.0f * static_cast<float>(row);
    } else {
        st.map_cx = 480.0f * static_cast<float>(col / 5);
        st.map_cy = 480.0f * static_cast<float>(row / 5);
    }
}

void highlight_cells(const BookContext& bx, const std::vector<std::pair<int, int>>& masters,
                     bool building_row = true) {
    BookState& st = bx.st;
    const core::World& w = bx.app.world;
    if (!w.grid()) return;
    const int fw = static_cast<int>(w.grid()->fine_width());
    const int fh = static_cast<int>(w.grid()->fine_height());
    std::set<std::pair<int, int>> ms(masters.begin(), masters.end());
    st.cb.highlight.assign(static_cast<std::size_t>(fw) * fh, 0);
    for (const core::Cell& c : w.grid()->cells()) {
        const int mc = c.master_col != 0xFFFF ? c.master_col : c.fine_col;
        const int mr = c.master_row != 0xFFFF ? c.master_row : c.fine_row;
        if (!ms.count({mc, mr}) || c.fine_col >= fw || c.fine_row >= fh) continue;
        st.cb.highlight[static_cast<std::size_t>(c.fine_row) * fw + c.fine_col] = 1;
    }
    // 0x50F050 centre only when the first lit cell's size class
    // (0x528500) equals the lit cell count (> 0), on the lit cells' centroid: the Rooftop
    // rung at the cell (96 * sx/n), the City Plan rung rounded to the block (480 * (sx/n/5)).
    long sx = 0, sy = 0;
    int n = 0, first_c = -1, first_r = -1;
    for (int r = 0; r < fh; ++r)
        for (int c = 0; c < fw; ++c)
            if (st.cb.highlight[static_cast<std::size_t>(r) * fw + c]) {
                if (n == 0) {
                    first_c = c;
                    first_r = r;
                }
                sx += c;
                sy += r;
                ++n;
            }
    if (building_row && n > 0 && w.economy() &&
        game::size_class(*w.grid(), w.economy()->state(), first_c, first_r) == n) {
        clip_recentre(st, static_cast<int>(sx / n), static_cast<int>(sy / n));
    }
    st.map_dirty = true;
}

// 0x50F3C0(row), a person row. The plane is cleared; then, only when the person's
// cell is a building (type 1..10) and - for a gang member (0x712D30: raw tags 26..31) -
// known to the viewing gang, his footprint paints and the map child (if up) recentres on
// the cell's corner. An off-map person has no cell here: the plane is cleared only.
void clip_person_row(const BookContext& bx, int col, int row, bool gang_member) {
    BookState& st = bx.st;
    const core::World& w = bx.app.world;
    st.cb.highlight.clear();
    st.map_dirty = true;
    if (!w.grid() || col < 0 || row < 0) return;
    const core::Cell* c = w.grid()->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    if (!c || c->kind_code < 1 || c->kind_code > 10) return;
    if (gang_member && !c->known_to(human_of(bx))) return;
    const int mc = c->master_col != 0xFFFF ? c->master_col : col;
    const int mr = c->master_row != 0xFFFF ? c->master_row : row;
    highlight_cells(bx, {{mc, mr}}, false);
    clip_recentre(st, col, row);
}

// 0x50F3C0(-1) / 0x50F050(-1): a category or sub press. People modes clear the plane; the
// Buildings mode paints every building of the shown list (the same centroid gate).
void clip_press_repaint(const BookContext& bx) {
    ClipboardState& cb = bx.st.cb;
    if (cb.mode != 1) {
        cb.highlight.clear();
        bx.st.map_dirty = true;
        return;
    }
    cb.highlight.clear();
    if (cb.cat < 0 || cb.sub < 0 || !bx.app.world.grid()) {
        bx.st.map_dirty = true;
        return;
    }
    std::vector<std::pair<int, int>> ms;
    each_master(bx.app.world, [&](const core::Cell& c) {
        if (building_in_slot(bx, c, cb.cat, cb.sub)) ms.emplace_back(c.fine_col, c.fine_row);
    });
    if (!ms.empty()) highlight_cells(bx, ms);
    else bx.st.map_dirty = true;
}

void pick_row(const BookContext& bx, int idx) {
    BookState& st = bx.st;
    ClipboardState& cb = st.cb;
    if (idx < 0 || idx >= static_cast<int>(cb.rows.size())) return;
    cb.sel = idx;
    const ClipRow& r = cb.rows[static_cast<std::size_t>(idx)];
    const core::World& w = bx.app.world;
    if (cb.mode == 1) {
        std::vector<std::pair<int, int>> ms;
        each_master(w, [&](const core::Cell& c) {
            if (building_in_slot(bx, c, cb.cat, cb.sub) &&
                bx.wq.cell_get_name(c) == r.text)   // 0x50F050
                ms.emplace_back(c.fine_col, c.fine_row);
        });
        highlight_cells(bx, ms);
        return;
    }
    // Lawyer Bribe card: the pick is the official (0x6C97D0, kind 25).
    if (st.left_mode == BookLeft::Lawyer && st.law_orders && st.law_order == 0) {
        st.law_pick = r.official;
        st.law_pick_ent = r.ent;
        if (r.ent != SIZE_MAX && r.official < 0) {
            // The picked person's class byte (0x75F940's switch): a police row is a constable
            // (0x11) or an investigator (0x12), not the chief (he is his own
            // row, kClipOfficialChief).
            const std::uint8_t tag = w.entities().all()[r.ent].raw_tag;
            if (tag == 17) st.law_pick = kLawPickConstable;
            if (tag == 18) st.law_pick = kLawPickInvestigator;
            if (tag == 21) st.law_pick = 2;
            if (tag == 22) st.law_pick = 3;
        }
    }
    if (r.ent == SIZE_MAX) {
        if (r.keeper_col >= 0) {
            clip_person_row(bx, r.keeper_col, r.keeper_row, false);
            return;
        }
        // An embedded person stands on his post (0x4030C1 reads the row person's cell).
        if (r.official == kClipOfficialMayor || r.official == kClipOfficialFbiHead ||
            r.official == kClipOfficialChief) {
            const core::World::OfficialPost at = w.official_post(
                r.official == kClipOfficialMayor   ? core::World::kOfficialMayor
                : r.official == kClipOfficialChief ? core::World::kOfficialPoliceChief
                                                   : core::World::kOfficialFbiHead);
            clip_person_row(bx, at.col, at.row, false);   // His post cell stands in
        }
        return;
    }
    // 0x5B85F0: on the accountant's Police on Payroll (page 7,
    // +5324 == 2) or the lawyer's Employed Police (page 8, +5324 == 5) the pick only shows the
    // officer card (0x51F1A0); the row's highlight is the caller's (0x50E940 -> 0x4030C1).
    const bool to_card = payroll_card_route(st);
    if (to_card) payroll_card_show(bx, r.ent);
    const core::Entity& e = w.entities().all()[r.ent];
    // 0x50F3C0 (an off-map person: the plane clears, nothing paints or moves).
    clip_person_row(bx, e.on_map() ? e.fine_col : -1, e.on_map() ? e.fine_row : -1,
                    e.raw_tag >= 26 && e.raw_tag <= 31);
    if (to_card) return;
    // On the Audit card (page 0x18) a mode-2 row is the pick (0x5B85F0 stores
    // +12644; 0x5B8DC0 case 0x18 packs it into the order's +24). No class test here: the rows are
    // lists 30 / 31; the exec 0x4C0780 ph0 tests the class.
    if (st.acct_card && st.left_mode == BookLeft::Accountant && cb.mode == 2) {
        st.acct_card_target = r.ent;
        return;
    }
    // 0x5B85F0: a person row stages an armed person verb's target.
    if (st.order_pending >= 0 &&
        stage_target_class(static_cast<core::OrderKind>(st.order_pending)) ==
            StageTargetClass::Person &&
        // 0x5B85F0 has no target test: the rows shown are already the page list
        // (1f); a page without a built list keeps the recode's stage gate.
        (clip_page(bx).list != nullptr || stage_person_ok(e, human_of(bx)))) {
        st.target_fc = e.fine_col;
        st.target_fr = e.fine_row;
        st.target_victim = r.ent;
        st.target_place = 0;   // econ2: an entity row or none
        st.target_staged = true;
        st.area_sel.clear();     // he replaces a marked area, as on the map (0x5B85F0: one target)
        st.sel_cleared = false;
        clamp_staged_crew(st);   // 0x5B5340
        st.map_dirty = true;
        st.order_status.clear();   // Retail prints no status here
    }
    // U9.3: on the Recruit card a row of the card's class stages him (0x5B85F0
    // stores the pick +12644 and, for order page 11, prints the class name;
    // 0x5B8DC0 case 0xB packs him into +24), so the targeted offer of
    // 0x4CF0A0 (OrderSystem::execute_recruit's person arm) goes to him. The
    // class masks (clipboard_recruit_mask) offer people to the hood card only.
    if (st.order_pending == static_cast<int>(core::OrderKind::Recruit) && e.alive &&
        e.on_map() && e.raw_tag == st.recruit_class && e.gang != human_of(bx)) {
        st.target_fc = e.fine_col;
        st.target_fr = e.fine_row;
        st.target_victim = r.ent;
        st.target_place = 0;   // econ2: an entity row or none
        st.target_staged = true;
        st.area_sel.clear();
        st.sel_cleared = false;
        clamp_staged_crew(st);
        st.map_dirty = true;
        st.order_status.clear();
    }
}

}  // namespace

ClipMask clipboard_verb_mask(int ui_id, int own) {
    ClipMask m{};
    const auto fill = [&](std::initializer_list<int> idx, std::uint8_t v) {
        for (int i : idx) m[static_cast<std::size_t>(i)] = v;
    };
    const std::uint8_t v3 =
        static_cast<std::uint8_t>(0x3Cu & ~(own < 0 ? 0u : 1u << static_cast<unsigned>(2 + (own & 3))));
    const std::uint8_t g3 = static_cast<std::uint8_t>(v3 | 3u);
    switch (ui_id) {
        case 1: fill({5}, 8); fill({7, 9, 10, 11, 13, 14, 15}, 0xFF); break;
        case 3: fill({7}, 0xFF); fill({9, 10, 11, 13, 14}, 2); break;
        case 4: case 5: fill({7}, 0xFF); fill({9, 10, 11}, 4); break;
        case 6: fill({4, 7, 10}, 0xFF); break;
        case 7: fill({5}, 6); fill({13}, 0xFF); break;
        case 8: case 9:
            fill({7}, 0xFF); fill({9, 10, 11}, 6); fill({13, 14, 15}, 2); break;
        case 10: fill({5, 6, 7, 9, 10, 11, 13, 14, 15}, 0xFF); break;
        case 11: m[4] = static_cast<std::uint8_t>(v3 | 0x40); fill({9, 10, 12}, 0xFF); break;
        case 12: case 23:
            fill({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, 0xFF); break;
        case 13:
            m[5] = 2; m[6] = 1; m[7] = 0x0D; m[8] = 6; fill({9, 10, 11, 13}, 0xFF); break;
        case 14: case 19:
            fill({1, 2, 3, 6, 7}, 0xFF); m[4] = g3; m[5] = 0x0A; m[8] = 6;
            fill({9, 10, 11, 12, 13, 14}, 0xFF); break;
        case 15: fill({7}, 0xFF); fill({9, 10, 11}, 0xF9); break;
        case 16:
            fill({1, 2, 3, 5, 6, 7, 8}, 0xFF); m[4] = g3;
            fill({9, 10, 11, 12, 13, 14}, 0xFF); break;
        case 17: m[4] = g3; fill({5, 7, 9, 10, 11, 13, 14}, 0xFF); break;
        case 18: case 20: case 21:
            fill({1, 2, 3, 6}, 0xFF); m[4] = g3; m[5] = 0x0A; m[7] = 0x0E; m[8] = 6;
            fill({9, 10, 11, 12, 13, 14, 15}, 0xFF); break;
        case 22:
            fill({1, 2, 3, 6, 7}, 0xFF); m[4] = g3; m[5] = 0x0A; m[8] = 6;
            fill({9, 10, 11, 12, 13, 14, 15}, 0xFF); break;
        case 24: m[0] = 4; return m;
        case 25: fill({1, 2, 12}, 0xFF); break;
        case 26: fill({2, 9, 10, 11, 12, 13, 15}, 0xFF); break;
        default:  // 0x50B660: nothing armed, every list shows.
            m.fill(0xFF);
            m[0] = 0x1F;
            return m;
    }
    std::uint8_t b0 = 0;
    for (int i = 1; i <= 8; ++i)
        if (m[static_cast<std::size_t>(i)]) b0 |= 1;
    for (int i = 9; i <= 15; ++i)
        if (m[static_cast<std::size_t>(i)]) b0 |= 2;
    m[0] = b0;
    return m;
}

ClipMask clipboard_recruit_mask(int cls, int own) {
    // 0x5BC170: the accountant (+12933) and lawyer (+12949) tables
    // hold building categories 9 and 12 only; the hood table (+12917) is the
    // UI id 11 one (people category 4 = the colours | 0x40, buildings 9 / 10 /
    // 12).
    if (cls != 26 && cls != 27) return clipboard_verb_mask(11, own);
    ClipMask m{};
    m[9] = 0xFF;
    m[12] = 0xFF;
    m[0] = 2;
    return m;
}

int clipboard_ui_id(int order_kind) {
    if (order_kind < 0) return 0;
    for (const VerbCat& c : kVerbCats)
        for (int i = 0; i < c.count; ++i)
            if (c.verbs[i].kind == order_kind) return c.verbs[i].ui_id;
    return 0;
}

int clipboard_building_subs(int cat) {
    return cat >= 0 && cat < 7 ? kBuildSub[cat].n : 0;
}

int clipboard_building_bit(int sub) {
    static constexpr int kBit[8] = {0, 3, 4, 5, 6, 7, 1, 2};
    return sub >= 0 && sub < 8 ? kBit[sub] : 0;
}

std::vector<ClipRow> clipboard_people(const BookContext& bx, int list) {
    std::vector<ClipRow> out;
    const core::World& w = bx.app.world;
    const int h = human_of(bx);
    if (h < 0) return out;
    const auto& all = w.entities().all();
    int colour = -1;   // lists 13 to 16: the colour row
    if (list >= kClipColourList0) {
        colour = list - kClipColourList0;
        list = 13;
    } else if (list >= 13 && list <= 16) {
        colour = gang_tab_row(bx, list - 13);
    }
    // The bribed lists 32..59 are B() subsets of the mode-0 lists, 0x50AB60.
    if (list >= 32) {
        static constexpr int kSource[28] = {0, 1, 3, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14, 15,
                                            16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29};
        const int src = list - 32 < 28 ? kSource[list - 32] : -1;
        if (src < 0) return out;
        for (ClipRow& r : clipboard_people(bx, src))
            if (r.tick) {
                // 0x50E000, mode 3 (no tick, is the other modes'): the
                // mark byte is 1 when the class byte is 16 and 0x5DDC60 (the witness
                // mark), or 23 and 0x5A47E0 (the juror mark). No retail object
                // carries class 23 (no ctor writes it), so that arm is dead on both
                // sides; it is kept literal. Any other class shows no mark.
                r.tick = false;
                r.mark = false;
                if (r.ent != SIZE_MAX) {
                    const core::Entity& pe = all[r.ent];
                    if (pe.raw_tag == 16) r.mark = pe.case_witness_mark == h + 1;
                    else if (pe.raw_tag == 23) r.mark = false;   // class 23: no ctor writes it
                }
                out.push_back(std::move(r));
            }
        return out;
    }
    // The persons embedded in the mayor org and the F.B.I. department: 0x503880's
    // "%s, %s" and +11561's bribed tick, like any other row.
    const auto official = [&](int world_which, int row_official) {
        std::string first, sur;
        if (!w.official_name(world_which, first, sur)) return;
        ClipRow r;
        r.official = row_official;
        r.first = first;
        r.sur = sur;
        r.text = row_text(first, sur);
        r.tick = (w.official_person(world_which).bribed & (1u << static_cast<unsigned>(h))) != 0;
        out.push_back(std::move(r));
    };
    const auto each_person = [&](auto&& pred) {
        for (std::size_t i = 0; i < all.size(); ++i) {
            const core::Entity& e = all[i];
            if (e.kind == core::EntityKind::Person && e.alive && pred(e))
                add_person(bx, out, i, h);
        }
    };
    const auto on_case = [&](const core::Entity& e, bool judge) {
        const auto idx1 = static_cast<std::uint32_t>(&e - all.data()) + 1;
        for (const core::CrimeEvent& c : w.justice().crimes())
            if (c.gang == h &&
                (c.state == core::CrimeState::InCourt || c.state == core::CrimeState::Solved) &&
                (judge ? c.judge_index1 : c.attorney_index1) == idx1)
                return true;
        return false;
    };
    switch (list) {
        // 0x4FE990 and: the persons embedded in the mayor and FBI
        // records (game[169] + 72, game[168] + 72). An elected mayor's is his own person.
        case 0: {
            if (!w.politics().mayor_org) break;   // game[169] == 0 (0x4C3280)
            const std::uint32_t m1 = w.politics().mayor_person_index1;
            if (m1 > 0 && m1 <= all.size() && all[m1 - 1].alive) {
                add_person(bx, out, m1 - 1, h);
                if (!out.empty()) {
                    out.back().official = kClipOfficialMayor;
                    if (w.official_person(core::World::kOfficialMayor).bribed &
                        (1u << static_cast<unsigned>(h)))
                        out.back().tick = true;
                }
            } else {
                official(core::World::kOfficialMayor, kClipOfficialMayor);
            }
            break;
        }
        // 0x502830 (0x4FE990 L732): the force's embedded person city+0x29C +
        // 0x48 (game[167]) is list 1 (this+4) alone, his vt+0x3C 0x5A3C10 tick (+0x24 bit 16+g,
        // PoliceChief::bribed, the bit the kind-41 bribe's vt+0x34 sets). The force object is
        // always built (0x56D040), so the row is there whenever his names resolve (was: every
        // live tag-18 man).
        case 1: official(core::World::kOfficialPoliceChief, kClipOfficialChief); break;
        case 2: official(core::World::kOfficialFbiHead, kClipOfficialFbiHead); break;
        // GAPBOOK: lists 3 / 4 are 0x503470's fill (from 0x4FE990): every judge of the city list
        // +0xE4 goes on this[3] (count +0x484), the ones whose 0x4872F0(viewer) holds - the
        // judge's +0x70 + 4 g case word - on this[4] (+0x488); each list's ticked rows (vt+0x3C)
        // go on this[34] / this[35].
        case 3: each_person([](const core::Entity& e) { return e.raw_tag == 21 && !e.retired_judge; }); break;
        case 4: each_person([&](const core::Entity& e) { return e.raw_tag == 21 && !e.retired_judge && on_case(e, true); }); break;
        case 5: each_person([](const core::Entity& e) { return e.raw_tag == 22; }); break;
        case 6: each_person([&](const core::Entity& e) { return e.raw_tag == 22 && on_case(e, false); }); break;
        // 0x502830: list 7 (this+0x1C) takes the chief first, then the force
        // walk 0x573BA0 / 0x573CA0 / 0x573EC0 (the squads' heads and members and the free
        // constables: the recode's live tag 17 / 18 men), each with his vt+0x3C tick; the
        // pre-count 0x5012D0 adds 0x573720 (1 + the force), so the sort @0x4FFF45 below covers
        // the chief too and files him by surname. Was: the force alone.
        case 7:
            official(core::World::kOfficialPoliceChief, kClipOfficialChief);
            each_person([](const core::Entity& e) { return e.raw_tag == 17 || e.raw_tag == 18; });
            break;
        // 0x502830: list 8 (this+0x20) is the local command's (game+0x210) lawyer's
        // (+0x48C) list +0xCC (count +0xD8; each node's record +4 the officer): his payroll, in
        // list order, no class or life test, each with his vt+0x3C tick. Was: every live tag
        // 17 / 18 man with the viewer's payroll bit.
        case 8: {
            if (h >= static_cast<int>(w.gangs().size())) break;
            const std::uint32_t l1 = w.gangs()[static_cast<std::size_t>(h)].attorney_index1;
            if (l1 == 0 || l1 > all.size()) break;
            for (const core::Entity::PayrollNode& n : all[l1 - 1].payroll)
                if (n.officer_index1 > 0 && n.officer_index1 <= all.size() &&
                    all[n.officer_index1 - 1].kind == core::EntityKind::Person)
                    add_person(bx, out, n.officer_index1 - 1, h);
            break;
        }
        // 0x502830: list 9 (this+0x24) is the force walk's men for whom 0x51B550(g) holds
        // (+0x90 bit 4+g, "investigating gang g", set by 0x51B4B0 when 0x576B30 promotes him to
        // an investigation head: Entity::payroll_flags' high nibble), each with his vt+0x3C tick.
        // The chief is not tested. Was: empty.
        case 9:
            each_person([&](const core::Entity& e) {
                return (e.raw_tag == 17 || e.raw_tag == 18) &&
                       (e.payroll_flags & (0x10u << static_cast<unsigned>(h))) != 0;
            });
            break;
        case 10:
            // the head leads this list too.
            official(core::World::kOfficialFbiHead, kClipOfficialFbiHead);
            // 0x4FE990: then the department's walk 0x4F7A80 / 0x4F7B80 / 0x4F7AE0: each
            // detail of +0xB8 (its lead, then his +0x94 men), then every agent of the pool +0xD8,
            // with no test and no tick. The agents are records (core/police/fbi_pool.h); one of a
            // raid that is out has a body, and the row is that person.
            {
                const auto agent = [&](const core::FbiAgent& a, std::uint32_t body1) {
                    if (body1 > 0 && body1 <= all.size()) {
                        const core::Entity& b = all[body1 - 1];
                        if (!b.alive) return;
                        if (!b.detached) {
                            add_person(bx, out, body1 - 1, h);
                            return;
                        }
                    }
                    core::Entity e;   // the name's keys only
                    e.kind = core::EntityKind::Person;
                    e.raw_tag = 19;
                    e.id = a.id;
                    e.first_name = a.first_name;
                    e.second_name = a.second_name;
                    e.ethnic = a.ethnic;
                    e.gender = static_cast<std::uint8_t>(a.gender_bit & 1u);
                    ClipRow r;
                    if (!bx.wq.person_ident(e, r.first, r.sur)) return;
                    r.text = row_text(r.first, r.sur);
                    r.keeper_col = a.fine_col;   // where he stands: the map's mark
                    r.keeper_row = a.fine_row;
                    out.push_back(std::move(r));
                };
                const core::FbiState& fbi = w.justice().fbi();
                for (const core::FbiDetailRec& d : fbi.details) {
                    agent(d.agent, d.bodies.empty() ? 0u : d.bodies.front());
                    for (std::size_t k = 0; k < d.men.size(); ++k)
                        agent(d.men[k], k + 1 < d.bodies.size() ? d.bodies[k + 1] : 0u);
                }
                for (const core::FbiAgent& a : fbi.pool) agent(a, 0u);
            }
            break;
        case 11:
            // 0x4FE990 fills its lists per gang slot through
            // 0x501C80 (thunk 0x403A30) on 0x666B10(k)'s command, k = 0..3
            // (@0x4FFD16-@0x4FFD5D). A command that is not the local one
            // (dword_7C0024[132]) goes on list 11 (this[11], count this[297]) when his
            // +0x84 bits 8-11 hold the viewer's bit (this[399]) and his life state
            // +0x24 & 0x38000000 is not 0x10000000, dead (@0x501D8A-@0x501DAE). So the
            // list is the rival bosses alone, read off the gangs' commands (was: every
            // live tag-31 man). A burning boss (state 4: alive is false in the recode)
            // is still listed; the rows are sorted afterwards (0x406E92).
            for (std::size_t g = 0; g < w.gangs().size(); ++g) {
                if (static_cast<int>(g) == h) continue;
                const std::uint32_t b1 = w.designated_boss_index1(g);
                if (b1 == 0 || b1 > all.size()) continue;
                const core::Entity& e = all[b1 - 1];
                // 0x501C80 L115,160 excludes state 2 alone. A fall is state 1 (0x5DB940 L352).
                if (e.kind != core::EntityKind::Person || !(e.alive || e.burning || e.falling)) continue;
                if (!e.identity_known_to(h)) continue;
                add_person(bx, out, b1 - 1, h);
            }
            break;
        case 12:
            each_person([&](const core::Entity& e) {
                return (e.raw_tag == 26 || e.raw_tag == 27) && e.gang >= 0 && e.gang != h &&
                       known_rival(e, h);
            });
            break;
        case 13: case 14: case 15: case 16: {
            // 0x501C80 on every command (the local
            // one too) puts him on his colour list 13 + c (c = 0x403463 = 0x6DDEE0) when
            // he is known (+0x84 bits 8-11 & this[399]) and not dead (+0x24 & 0x38000000
            // != 0x10000000), then each known man of his lists +0xFC and +0x11C (with
            // each one's team through 0x502240: +0x1A0 and the +0x1C0 squads' +0x114),
            // +0x13C, +0x15C and +0x1BC; the members have the known test alone. The
            // accountant +0x488 and the lawyer +0x48C go on list 12, not here (was:
            // every known live tag 26..31 man of the gang, the boss by raw_tag 31).
            // The lists are the recode's "on gang g's lists" (0x6D8B80,
            // gang_list_strength_of, including unpurged deaths) less the section-15 records
            // on the city's mobile list (T1, 0x450F80). REDUCTION: a promoted meeting
            // host (a 0x160 on no list, U17) is listed: the recode cannot
            // tell him from the +0x1BC owners (class 28, +0xBC 0 both).
            const int g = gang_of_colour(w, colour);
            if (g < 0) break;
            const std::uint32_t b1 = w.designated_boss_index1(static_cast<std::size_t>(g));
            if (b1 > 0 && b1 <= all.size()) {
                const core::Entity& c = all[b1 - 1];
                if (c.kind == core::EntityKind::Person && (c.alive || c.burning || c.falling) &&
                    c.identity_known_to(h))
                    add_person(bx, out, b1 - 1, h);
            }
            // Lane simrest round 4: the walk starts at the command, so a man whose list hangs off a
            // retired record (the +0x1BC re-make, the first lieutenant killed captive:
            // core::on_retired_record) and the retired record itself (`detached`) are not reached.
            // (lane trucks r2): the members carry no life test, only the
            // command does (@0x501D8A-@0x501DAE), and a dead man leaves the lists at the weekly
            // purge 0x6DF710 alone (+0xFC, +0x11C with the teams, +0x13C, +0x15C and +0x1BC are
            // all among the lists it walks). So a man who died stays on the colour list until
            // that purge (Entity::purged), and a burning or falling one (not yet dead) is on it.
            for (std::size_t i = 0; i < all.size(); ++i) {
                const core::Entity& e = all[i];
                if (e.kind != core::EntityKind::Person) continue;
                if (w.fix_original_bugs() && (!e.alive || e.died || e.burning || e.falling)) continue;
                const bool lying = e.died && !e.purged && !e.delisted;
                if (!(e.alive || e.burning || e.falling || lying)) continue;
                if (e.gang != g || e.raw_tag < 28 || e.raw_tag > 31) continue;
                if (i + 1 == b1) continue;
                // 0x502240 L35/81/107 walks +0x1A0, +0x1C0 and each
                // head's +0x114. No +0x1E0 until he moves to +0x15C.
                if (e.convicted || e.held_list || e.source_section == 15) continue;
                if (e.detached || core::on_retired_record(e, all)) continue;
                if (!e.identity_known_to(h)) continue;
                add_person(bx, out, i, h);
            }
            break;
        }
        case 17:
            // 0x502640: the city's free lists +0x124 and +0x64, each known record. A retired record
            // (`detached`, e.g. the re-made head: gang -1, no employer) is on neither (lane
            // simrest round 4).
            each_person([&](const core::Entity& e) {
                return e.gang < 0 && !e.detached && e.raw_tag >= 28 && e.raw_tag <= 31 &&
                       (e.identity_known_mask & (1u << static_cast<unsigned>(h)));
            });
            break;
        case 18: case 19:
            // (b) (lane simrest round 5): 0x503120 (thunk 0x408E36, from
            // 0x4FE990) walks city+0x04 and puts every record of class byte 24 on both this[18] and
            // this[19] (and on 48 / 49 when vt+0x3C(viewer) holds), in list order: no life, known or
            // building test (the count pass 0x4FE990 the same). The class-24 records are
            // the church keepers (World::is_class24_record without its life test). 20 and 21 are
            // dead in retail. Was: the occupier of every type-7 master (biz_manager).
            for (std::size_t i = 0; i < all.size(); ++i)
                if (all[i].kind == core::EntityKind::Building && all[i].raw_tag == 24)
                    add_person(bx, out, i, h);
            break;
        case 22: each_person([](const core::Entity& e) { return e.raw_tag == 25; }); break;
        case 23:
            each_master(w, [&](const core::Cell& c) {
                if (!c.is_business()) return;
                const std::size_t m = bx.wq.biz_manager(c.fine_col, c.fine_row);
                if (m != SIZE_MAX) add_person(bx, out, m, h);
            });
            break;
        case 25:
            // 0x4FE990 L698/728/828 calls 0x502C40.,180-214 append marked
            // occupiers to 25 and the bribed subset to 55. Their sizes are the two
            // allocation counts at 0x500B50 /113-119. Types 7 and 8 skip both.
            each_master(w, [&](const core::Cell& c) {
                if ((c.type < 1 || c.type > 6) && c.type != 9) return;
                if (!core::keeper_is_class15(c) || c.occ_juror_mark != h + 1) return;
                // REDUCTION: the cell keeps no rolled name. Use its existing civilian
                // display name like the gang report, and its position for 0x4030C1.
                const auto owner = w.owner_at(c.fine_col, c.fine_row);
                ClipRow r;
                r.keeper_col = c.fine_col;
                r.keeper_row = c.fine_row;
                const auto split = owner.name.find(' ');
                if (split == std::string::npos) r.sur = owner.name;
                else {
                    r.first = owner.name.substr(0, split);
                    r.sur = owner.name.substr(split + 1);
                }
                r.text = row_text(r.first, r.sur);
                r.tick = (c.occ_bribed & (1u << h)) != 0;
                out.push_back(std::move(r));
            });
            break;
        case 27: each_person([](const core::Entity& e) { return e.raw_tag == 16; }); break;
        case 28:   // 0x501970: the D.A. bribe's witness mark (0x5DDC60)
            each_person([&](const core::Entity& e) { return e.case_witness_mark == h + 1; });
            break;
        case 30: {
            // 0x501C80: list 30 holds only the +0xFC and +0x11C men whose
            // employer is the local command. The +0x1BC owners and the promoted meeting host
            // (class byte 28 on type_index, command_tabs.h) are on no such list (2).
            const std::vector<std::size_t> tabs = core::command_tabs(w, h, SIZE_MAX);
            std::vector<std::uint32_t> second;
            if (h >= 0 && h < 4 && w.scenario_extras().gang_detail.ok) {
                const auto& gd = w.scenario_extras().gang_detail.gangs[static_cast<std::size_t>(h)];
                for (std::size_t k = gd.lieutenants_first; k < gd.lieutenants.size(); ++k)
                    second.push_back(gd.lieutenants[k].id);
            }
            each_person([&](const core::Entity& e) {
                if (e.gang != h || e.raw_tag != 28 || e.type_index != 31) return false;
                const std::size_t i = static_cast<std::size_t>(&e - all.data());
                return std::find(tabs.begin(), tabs.end(), i) != tabs.end() || e.second_list ||
                       std::find(second.begin(), second.end(), e.id) != second.end();
            });
            break;
        }
        case 31:
            each_master(w, [&](const core::Cell& c) {
                if (!((c.premises && c.premises->owner_gang == h) || c.runner_gang == h)) return;
                const std::size_t m = bx.wq.biz_manager(c.fine_col, c.fine_row);
                if (m != SIZE_MAX) add_person(bx, out, m, h);
            });
            break;
        case 26:
            // 0x502C40 0x5A4720: the Squealers' business people - the
            // occupier of every cell of type 1..6 or 9 (a part cell of 3 / 9 skipped; the
            // master walk) whose tip mark (0x5A4720: +0x24 bit 0x100000 << g) carries the
            // viewer. A tag-28 front is an entity. NOT DONE: the tag-15 keeper
            // (Cell::occ_tip_marks) has no entity or name to list; none is invented.
            each_master(w, [&](const core::Cell& c) {
                if ((c.type < 1 || c.type > 6) && c.type != 9) return;
                const std::size_t i = static_cast<std::size_t>(c.runner_entity);
                if (i == 0 || i > all.size()) return;
                const core::Entity& f = all[i - 1];
                if (f.kind == core::EntityKind::Person && f.alive &&
                    ((f.tip_marks >> h) & 1u) != 0)
                    add_person(bx, out, i - 1, h);
            });
            break;
        case 29:   // 0x501970: the civilians carrying the viewer's tip mark
            each_person([&](const core::Entity& e) {
                return e.raw_tag == 16 && ((e.tip_marks >> h) & 1u) != 0;
            });
            break;
        default:   // 20, 21 (dead in retail), 24: empty.
            break;
    }
    // 0x4FE990 sorts with 0x6FE000 over the comparator 0x503760: strcmp of the
    // surnames (vt+0x74), then of the forenames (vt+0x70), unsigned bytes (2).
    // std::string's compare is unsigned-lexicographic. REDUCTION (tie order only): retail's
    // qsort is unstable; equal full names keep the fill order here.
    if (list > 2)
        std::stable_sort(out.begin(), out.end(), [](const ClipRow& a, const ClipRow& b) {
            const int c = a.sur.compare(b.sur);
            return c != 0 ? c < 0 : a.first.compare(b.first) < 0;
        });
    return out;
}

void clipboard_page_filter(const BookContext& bx, std::vector<ClipRow>& rows) {
    apply_verb_filter(bx, rows);
}

std::vector<ClipRow> clipboard_buildings(const BookContext& bx, int cat, int sub) {
    std::vector<ClipRow> out;
    std::set<std::string> names;
    const ClipPage pg = clip_page(bx);
    each_master(bx.app.world, [&](const core::Cell& c) {
        if (!building_in_slot(bx, c, cat, sub)) return;
        // 0x50BBE0: while the card composes a row is kept only if its cell is set in
        // the page plane (before the name de-duplication 0x5074F0).
        if (pg.plane && !pg.plane->test(c.fine_col, c.fine_row)) return;
        // 0x5074F0 names the rows by vt+0xF8 = 0x5268E0, no knowledge gate.
        std::string nm = bx.wq.cell_get_name(c);
        if (!nm.empty()) names.insert(std::move(nm));
    });
    // GAPBOOK: 0x503AF0 sorts each list with 0x406E92 over 0x507450 (thunk 0x402171): strcmp
    // of the records' vt+0xF8 names - the std::set's order.
    for (const std::string& nm : names) {   // 0x5074F0: one row per type name
        ClipRow r;
        r.text = nm;
        out.push_back(std::move(r));
    }
    return out;
}

// A fresh box (0x5FADD0 L59 caret 0, 0x5FA5A0 caret hidden, blink
// deadline now + 500) that takes the keyboard (0x5FBB70: only when no edit
// holds it; the recode's other holders are the team line and the save-name edit).
static void clipboard_take_keyboard(const BookContext& bx) {
    BookState& st = bx.st;
    ClipboardState& cb = st.cb;
    cb.caret = 0;
    cb.caret_on = false;
    cb.blink_ms = st.clock_ms + 500;
    cb.search_held = false;
    cb.focus = !setup_has_keyboard(st.setup);   // 0x5FBB70: only when no edit holds it (GAPUI: the picker's)
}

void clipboard_open(const BookContext& bx) {
    ClipboardState& cb = bx.st.cb;
    if (cb.open) return;
    const ClipMask m = page_mask(bx);
    cb.open = true;
    cb.search.clear();
    clipboard_take_keyboard(bx);
    cb.highlight.clear();
    // The mask alone picks the column (0x5ED910-0x5EDA50). A category left from the last time would pass for a pick
    // below, and the Audit card (mode 2) then came up with the last list, such as the officials.
    cb.cat = -1;
    cb.sub = -1;
    // 0x5ED8F0: People if the mask allows, else Buildings, else 2, else 3.
    if (m[0] & 1) set_mode(bx, 0);
    if (cb.cat < 0 && (m[0] & 2)) set_mode(bx, 1);
    if (cb.cat < 0 && (m[0] & 4)) set_mode(bx, 2);
    if (cb.cat < 0 && (m[0] & 8)) set_mode(bx, 3);
    if (cb.cat < 0) cb.open = false;
    cb.focus = cb.open;   // 0x50ED00 -> 0x5FBB70: the new box has the keyboard (above)
    bx.st.map_dirty = true;
}

void clipboard_close(const BookContext& bx) {
    BookState& st = bx.st;
    ClipboardState& cb = st.cb;
    if (!cb.open) return;
    cb.open = false;
    cb.focus = false;   // 0x5FA720: the box goes, and the keyboard with it
    cb.search_held = false;
    cb.has_report_mask = false;
    cb.highlight.clear();
    cb.rows.clear();
    st.map_dirty = true;
    // 0x50ED00's report close (0x5207F0 case 2 / 0x6C7A90 case 5) clears
    // +14559, the officer card.
    if (payroll_card_route(st)) payroll_card_hide(st);
    // 0x50ED00: closing it on left page 8 ends the Lawyer report it served (the
    // Squealers 720 / Employed Police 724; 0x6C7A90 cases 1 / 5 reset the rest).
    if (st.left_mode == BookLeft::Lawyer &&
        (st.law_report == kLawRepSquealers || st.law_report == kLawRepPolice))
        st.law_report = kLawRepNone;
    // 0x50ED00(0) on page 7: closing it ends the Accountant report it served.
    if (st.left_mode == BookLeft::Accountant && (st.acct_report == 1 || st.acct_report == 2))
        st.acct_report = -1;
}

// 0x686CA0: after the card's dismiss the lists rebuild (0x4FE290 /
// 0x507B00), +11448 = -1 / +11464 = 1 and 0x5083A0 picks the first enabled category under the
// report's mask. A list left: 0x50E000 shows it again. None: 0x50ED00(0) shuts the Clipboard (and
// the report it served), 0x50B660 restores the open mask, +5324 = -1.
void clipboard_payroll_reselect(const BookContext& bx) {
    BookState& st = bx.st;
    ClipboardState& cb = st.cb;
    if (cb.open) {
        set_mode(bx, cb.mode);
        if (cb.cat >= 0 && cb.sub >= 0) return;
        clipboard_close(bx);
    }
    cb.has_report_mask = false;
    if (st.left_mode == BookLeft::Accountant) st.acct_report = -1;
    if (st.left_mode == BookLeft::Lawyer) st.law_report = kLawRepNone;
}

bool clipboard_open_bribed(const BookContext& bx) {
    ClipboardState& cb = bx.st.cb;
    cb.open = true;
    clipboard_take_keyboard(bx);
    cb.has_report_mask = false;
    cb.search.clear();
    cb.highlight.clear();
    set_mode(bx, 3);
    if (cb.cat >= 0) return true;
    cb.open = false;
    cb.focus = false;
    return false;
}

bool clipboard_open_payroll(const BookContext& bx) {
    ClipboardState& cb = bx.st.cb;
    cb.open = true;
    clipboard_take_keyboard(bx);
    cb.search.clear();
    cb.highlight.clear();
    cb.has_report_mask = true;
    cb.report_mask.fill(0);
    cb.report_mask[0] = 1;   // People
    cb.report_mask[2] = 2;   // Police: sub 1, On Payroll
    set_mode(bx, 0);
    if (cb.cat >= 0 && cb.sub >= 0) return true;
    cb.open = false;
    cb.focus = false;
    cb.has_report_mask = false;
    return false;
}

bool clipboard_open_squealers(const BookContext& bx) {
    // 0x6C97D0 / 0x6C9640 psL28-44: the mask {3, 0 x6, 8, 4, 0xFF, 0xFF, 0xFF, 0, 0xFF, 0, 0}
    // (byte 7 = category 6 sub bit 3 = list 26, byte 8 = category 7 sub bit 2 = list 29).
    // CHOICE (named): the building bytes 9-11 / 13 are left 0 - their rows are the custom
    // list's whitelist 0x50BD30 (not ported), which the recode cannot honour.
    ClipboardState& cb = bx.st.cb;
    cb.open = true;
    clipboard_take_keyboard(bx);
    cb.search.clear();
    cb.highlight.clear();
    cb.has_report_mask = true;
    cb.report_mask.fill(0);
    cb.report_mask[0] = 1;
    cb.report_mask[7] = 8;
    cb.report_mask[8] = 4;
    set_mode(bx, 0);
    if (cb.cat >= 0 && cb.sub >= 0) return true;
    cb.open = false;
    cb.focus = false;
    cb.has_report_mask = false;
    return false;
}

bool clipboard_bribed_any(const BookContext& bx) {
    for (int c = 0; c < 7; ++c) {
        const ClipStrip* ss = sub_strip(3, c);
        for (int s = 0; ss && s < ss->n; ++s) {
            const int li = list_index(3, c, s);
            if (li >= 0 && !clipboard_people(bx, li).empty()) return true;
        }
    }
    return false;
}

bool clipboard_payroll_any(const BookContext& bx) {
    return !clipboard_people(bx, 8).empty();
}

void clipboard_refresh(const BookContext& bx) {
    if (!bx.st.cb.open) return;
    rebuild(bx);
    rebuild_tray(bx);
}

void clipboard_track(const BookContext& bx) {
    ClipboardState& cb = bx.st.cb;
    if (!cb.open) {
        cb.armed_kind = -1;
        return;
    }
    if (cb.armed_kind == bx.st.order_pending && cb.armed_class == bx.st.recruit_class) return;
    cb.armed_kind = bx.st.order_pending;
    cb.armed_class = bx.st.recruit_class;   // U9.3: 0x5B10E0 -> 0x5BB160 re-masks
    // The Accountant's two reports hold their own mode and mask.
    if (cb.mode == 3 || cb.has_report_mask) return;
    // The verb helpers pick their default column (0x5B1D70 -> 0x401442 / 0x40918D):
    // people for the person verbs, Audit's own, buildings for the rest.
    const int ui = clipboard_ui_id(cb.armed_kind);
    int mode = cb.mode;
    if (ui == 24) mode = 2;
    else if (ui == 7 || ui == 11 || ui == 13 || ui == 14 || ui == 17 || ui == 19 ||
             ui == 22 || ui == 25) mode = 0;
    else if (ui != 0) mode = 1;
    set_mode(bx, mode);
}

void clipboard_step(const BookContext& bx, int delta) {
    ClipboardState& cb = bx.st.cb;
    if (!cb.open || cb.rows.empty()) return;
    const int n = static_cast<int>(cb.rows.size());
    const int next = std::clamp(cb.sel + delta, 0, n - 1);
    if (next < cb.scroll) cb.scroll = next;
    if (next >= cb.scroll + kClipRows) cb.scroll = next - kClipRows + 1;
    pick_row(bx, next);
}

namespace {
// 0x50B720 (the edit box's change notice, op 9): trailing spaces off down to
// index 1 (index 0 is never trimmed), then 0x5076E0 (people, modes 0 / 2 / 3) or
// 0x507830 (buildings, mode 1): a binary search over the rows in their current
// order with the CRT _strncmp(typed, row, strlen(typed)) - case sensitive, unsigned
// bytes - walked back from the hit while the row above also matches. The walk's floor
// is `j > 0`, so row 0 is only ever answered by a binary-search hit on row 0
// itself (1b / 1d). The person row's compared string is wsprintfA("%s %s",
// surname, forename) @0x507714-@0x50773A (no comma). No such row, or an empty box:
// nothing moves.
void search_rows(const BookContext& bx) {
    ClipboardState& cb = bx.st.cb;
    std::string key = cb.search;
    while (key.size() > 1 && key.back() == ' ') key.pop_back();   // i > 0: index 0 stays
    if (key.empty() || cb.rows.empty()) return;
    const auto row_key = [&](const ClipRow& r) {
        return cb.mode == 1 ? r.text : r.sur + " " + r.first;
    };
    const auto cmp = [&](int i) {
        const std::string rk = row_key(cb.rows[static_cast<std::size_t>(i)]);
        return std::strncmp(key.c_str(), rk.c_str(), key.size());
    };
    int lo = 0, hi = static_cast<int>(cb.rows.size()) - 1, hit = -1;
    while (hi >= lo) {
        const int mid = lo + ((hi - lo) >> 1);
        const int c = cmp(mid);
        if (c < 0) hi = mid - 1;
        else if (c > 0) lo = mid + 1;
        else { hit = mid; break; }
    }
    if (hit < 0) return;
    int best = hit;
    for (int j = hit - 1; j > 0 && cmp(j) == 0; --j) best = j;
    const int n = static_cast<int>(cb.rows.size());
    int top = best;
    if (best + kClipRows > n) top = n - kClipRows;
    if (top < 0) top = 0;
    cb.scroll = top;
    cb.sel = best;
}
// The characters the box takes. 0x5FAAF0 hands every byte
// above 0x1F to the filter 0x5FB7A0; for the Clipboard's box (mode 0: its
// init block's +28 is 0) the filter keeps a byte only when it is in the
// string at off_7A5954 (0x7A59A0, read from the exe): a-z, space, A-Z, 0-9,
// the Latin-1 0xC0-0xFF and , . ? ! " £ $ % & * ( ) [ ] + - # > < /.
void blink_restart(const BookContext& bx) {   // 0x5FAAF0: each key read
    bx.st.cb.blink_ms = bx.st.clock_ms + 500;
    bx.st.cb.caret_on = true;
}
}  // namespace

void clipboard_type(const BookContext& bx, const std::string& text, bool hi_rung) {
    ClipboardState& cb = bx.st.cb;
    // (0x5FAAF0 reads the key queue only while the box has the keyboard, +272.)
    if (!clipboard_has_keyboard(bx.st) || text.empty()) return;
    // Per key (0x5FAAF0): the blink restarts, a character outside
    // the charset (0x5FB7A0, off_7A5954) is dropped, any other goes in at the caret
    // (0x5FB110, refused on a full line) and message 9 -> 0x50B720 runs per key,
    // inserted or refused. Latin-1 bytes as before; a code point above
    // 0xFF is no byte and is refused.
    const std::size_t max = clipboard_search_max(hi_rung);
    edit_for_each_cp(text, [&](unsigned cp) {
        blink_restart(bx);
        if (cp > 0xFFu || cp <= 0x1Fu || !edit_char_ok(cp)) return;
        (void)edit_insert(cb.search, cb.caret, max,
                          static_cast<char>(static_cast<unsigned char>(cp)));
        search_rows(bx);
    });
}

int clipboard_search_x(const PageSpace& ps) { return search_rect(ps).x; }
WidgetRect clipboard_search_rect(const PageSpace& ps) { return search_rect(ps); }

// GAPUI: the Set Up picker's edit box (0x5424B0(1) -> 0x62A1D0 from the Clipboard's record +502): the same
// window, painted as the Clipboard's (0x5FA7B0): text from the top-left on a surface of the box's size, the
// caret (2 px) while it has the keyboard, blinking each 500 ms.
void setup_box_paint(const BookContext& bx, const BookPaint& p) {
    const AppAssets& a = bx.app.assets;
    if (!a.pal || !a.ui_font || !bx.st.setup.open) return;
    SetupBox& box = bx.st.setup.box;
    fill_search_band(bx, p);
    const WidgetRect sr = search_rect(p.ps);
    if (!box.text.empty()) {
        present::Framebuffer surf;
        surf.w = sr.w;
        surf.h = sr.h;
        surf.px.assign(static_cast<std::size_t>(sr.w) * static_cast<std::size_t>(sr.h), (*a.pal)[245]);
        a.ui_font->draw(surf, 0, 0, box.text, (*a.pal)[87], p.ps.ts);
        for (int y = 0; y < sr.h; ++y) {
            const int oy = sr.y + y;
            if (oy < 0 || oy >= p.out.h) continue;
            for (int x = 0; x < sr.w; ++x) {
                const int ox = sr.x + x;
                if (ox < 0 || ox >= p.out.w) continue;
                p.out.px[static_cast<std::size_t>(oy) * static_cast<std::size_t>(p.out.w) +
                         static_cast<std::size_t>(ox)] =
                    surf.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(sr.w) +
                            static_cast<std::size_t>(x)];
            }
        }
    }
    if (!box.focus) return;
    if (bx.st.clock_ms > box.blink_ms) {
        box.blink_ms = bx.st.clock_ms + 500;
        box.caret_on = !box.caret_on;
    }
    if (box.caret_on) {
        const std::size_t c = std::min(box.caret, box.text.size());
        const int bar = std::max(1, static_cast<int>(2.0f * p.ps.ts));
        const int cx = c == 0 ? 0 : a.ui_font->text_width(box.text.substr(0, c), p.ps.ts) - bar;
        fill_rect(p.out, sr.x + cx, sr.y, bar, a.ui_font->line_height(p.ps.ts), (*a.pal)[87]);
    }
}

// A press on the picker's box (0x5FAAF0): the other edits lose the keyboard, this one takes
// it and the caret goes to the pressed column (rel_x < 0: the end of the text).
void setup_box_press(const BookContext& bx, const SprFont* font, float rel_x, float scale,
                     bool hi_rung) {
    BookState& st = bx.st;
    SetupBox& box = st.setup.box;
    st.team_focus = false;
    st.save_name_focus = false;
    st.cb.focus = false;
    box.focus = true;
    const std::size_t len = box.text.size();
    const std::size_t cap = clipboard_search_max(hi_rung);
    if (rel_x < 0.0f || font == nullptr) {
        box.caret = std::min(len, cap);
        return;
    }
    std::string padded = box.text;
    if (padded.size() < cap) padded.append(cap - padded.size(), ' ');
    std::size_t k = 0;
    while (k < cap && static_cast<float>(font->text_width(padded.substr(0, k), scale)) < rel_x) ++k;
    box.caret = k == cap ? std::min(len, cap) : std::min(k, len);
}

void clipboard_backspace(const BookContext& bx) {
    ClipboardState& cb = bx.st.cb;
    if (!clipboard_has_keyboard(bx.st)) return;
    blink_restart(bx);
    edit_backspace(cb.search, cb.caret);   // 0x5FB280: nothing at caret 0
    search_rows(bx);                       // posted even then
}

void clipboard_key(const BookContext& bx, EditKey k, bool hi_rung) {
    ClipboardState& cb = bx.st.cb;
    if (!clipboard_has_keyboard(bx.st)) return;
    blink_restart(bx);
    edit_key(cb.search, cb.caret, clipboard_search_max(hi_rung), k);
    if (k == EditKey::Delete) search_rows(bx);   // 0x5FB400 posts message 9; the caret keys none
}

void clipboard_search_press(const BookContext& bx, const SprFont* font, float rel_x,
                            float scale, bool hi_rung) {
    BookState& st = bx.st;
    ClipboardState& cb = st.cb;
    // 0x5FAAF0: the other edits lose the keyboard (0x62EDC0), this one takes it
    // (the key queue flushed, +272 = 1); the blink fields stay.
    st.team_focus = false;
    st.save_name_focus = false;
    st.setup.box.focus = false;   // GAPUI
    cb.focus = true;
    const std::size_t len = cb.search.size();
    const std::size_t cap = clipboard_search_max(hi_rung);
    if (rel_x < 0.0f || font == nullptr) {
        cb.caret = std::min(len, cap);
        return;
    }
    // Over the column table +320 (the text padded to the capacity).
    std::string padded = cb.search;
    if (padded.size() < cap) padded.append(cap - padded.size(), ' ');
    std::size_t k = 0;
    while (k < cap && static_cast<float>(font->text_width(padded.substr(0, k), scale)) < rel_x) ++k;
    cb.caret = k == cap ? std::min(len, cap) : std::min(k, len);
}

void clipboard_return(const BookContext& bx) {
    if (bx.st.cb.open) bx.st.cb.focus = false;
}

std::vector<ClipRow> clipboard_diplomacy_rows(const BookContext& bx) {
    const BookState& st = bx.st;
    const core::World& w = bx.app.world;
    // Tab 713 (Unattached): the people tray's list 17 (0x751140: cat 3, sub 6);
    // the buildings tray greys the tab (+17108 = 2), so there is no list then.
    if (st.dip_unattached) return st.dip_tray == 0 ? clipboard_people(bx, 17) : std::vector<ClipRow>{};
    if (st.dip_gang < 0 || static_cast<std::size_t>(st.dip_gang) >= w.gangs().size()) return {};
    const int colour = w.gangs()[static_cast<std::size_t>(st.dip_gang)].colour_index;
    if (st.dip_tray == 0) return clipboard_people(bx, kClipColourList0 + colour);   // 0x751140: 13 + the colour
    std::set<std::string> names;
    const int h = human_of(bx);
    each_master(w, [&](const core::Cell& c) {
        if (c.known_to(h) && held_by(c, st.dip_gang)) {
            std::string nm = bx.wq.cell_place_name(c.fine_col, c.fine_row);
            if (!nm.empty()) names.insert(std::move(nm));
        }
    });
    std::vector<ClipRow> out;
    for (const std::string& nm : names) {
        ClipRow r;
        r.text = nm;
        out.push_back(std::move(r));
    }
    return out;
}

void clipboard_diplomacy_layout(const BookContext& bx, const PageSpace& ps, WidgetList& wl) {
    BookState& st = bx.st;
    const std::vector<ClipRow> rows = clipboard_diplomacy_rows(bx);
    const int n = static_cast<int>(rows.size());
    st.dip_list_scroll = std::clamp(st.dip_list_scroll, 0, std::max(0, n - kClipRows));
    if (st.dip_list_scroll > 0)
        wl.add(kClipUpId, frame_rect(bx, ps, kUpB, 240), [&bx] {
            // A page back, stopping at the top (the Clipboard's own
            // arrow below): the last page starts at rows - 11, so a bare
            // subtraction went negative.
            bx.st.dip_list_scroll = std::max(0, bx.st.dip_list_scroll - kClipRows);
            bx.cues.play(UiCue::Click);
        });
    if (st.dip_list_scroll + kClipRows < n)
        wl.add(kClipDownId, frame_rect(bx, ps, kDownB, 241), [&bx] {
            bx.st.dip_list_scroll += kClipRows;
            bx.cues.play(UiCue::Click);
        });
    for (int i = 0; i < 2; ++i)
        wl.add(kClipTrayId0 + i, frame_rect(bx, ps, tray_item(i), 248 + static_cast<std::size_t>(i)),
               [&bx, i] {
                   bx.st.dip_tray = i;
                   // 0x5ECBA0: the buildings tray greys tab 713 and a
                   // selected 713 falls back to tab 0.
                   if (i == 1 && bx.st.dip_unattached) {
                       bx.st.dip_unattached = false;
                       bx.st.dip_gang = std::max(0, human_of(bx));   // the fallback if no red gang
                       const auto& gs = bx.app.world.gangs();
                       for (std::size_t g = 0; g < gs.size(); ++g)
                           if (gs[g].colour_index == 0) {
                               bx.st.dip_gang = static_cast<int>(g);
                               break;
                           }
                   }
                   bx.st.dip_list_scroll = 0;
                   bx.st.dip_place.clear();
                   bx.cues.play(UiCue::Click);
               });
    for (int i = 0; i < kClipRows && st.dip_list_scroll + i < n; ++i) {
        const B b = row_b(i);
        const ClipRow r = rows[static_cast<std::size_t>(st.dip_list_scroll + i)];
        wl.add(kClipRowId0 + i,
               WidgetRect{ps.BX(b), ps.BY(b), static_cast<int>((ps.hi ? 196.0f : 168.0f) * ps.s),
                          static_cast<int>((ps.hi ? 21.0f : 16.0f) * ps.s)},
               [&bx, r] {
                   BookState& c = bx.st;
                   bx.cues.play(UiCue::Click);
                   // 0x50F3C0, then 0x7511C0: the map follows, the card list moves
                   // to this person; someone not on the cards just deselects.
                   c.dip_row = r.ent;
                   c.dip_card = -1;
                   if (r.ent != SIZE_MAX) {
                       const core::Entity& e = bx.app.world.entities().all()[r.ent];
                       clip_person_row(bx, e.on_map() ? e.fine_col : -1,
                                       e.on_map() ? e.fine_row : -1,
                                       e.raw_tag >= 26 && e.raw_tag <= 31);   // 0x50F3C0
                       c.dip_place.clear();
                       if (c.dip_list_target) c.dip_list_target(r.ent);
                       return;
                   }
                   // 0x50F050(row) on page 14: every building of the list with that name lights,
                   // one alone centres the map, and the cards go to its occupier (vt+0xA8) if he
                   // is known to the player.
                   c.dip_place = r.text;
                   std::vector<std::pair<int, int>> ms;
                   std::uint32_t man1 = 0;
                   each_master(bx.app.world, [&](const core::Cell& cell) {
                       if (!cell.known_to(human_of(bx)) || !held_by(cell, c.dip_gang) ||
                           bx.wq.cell_place_name(cell.fine_col, cell.fine_row) != r.text)
                           return;
                       if (ms.empty()) man1 = cell.runner_entity;
                       ms.emplace_back(cell.fine_col, cell.fine_row);
                   });
                   highlight_cells(bx, ms);
                   const auto& all = bx.app.world.entities().all();
                   if (man1 > 0 && man1 <= all.size() && all[man1 - 1].alive &&
                       known_rival(all[man1 - 1], human_of(bx)) && c.dip_list_target)
                       c.dip_list_target(man1 - 1);
               });
    }
}

void clipboard_diplomacy_draw(const BookContext& bx, const BookPaint& p, float mx, float my) {
    const BookState& st = bx.st;
    const AppAssets& a = bx.app.assets;
    const PageSpace& ps = p.ps;
    p.put_hotB(a.mg_cb, 244, kBOrdBackdrop);
    p.put_hotB(a.mg_cb, 247, kTrayPos);
    p.put_hotB(a.mg_cb, 248 + static_cast<std::size_t>(st.dip_tray & 1), tray_item(st.dip_tray & 1));
    fill_search_band(bx, p);
    const std::vector<ClipRow> rows = clipboard_diplomacy_rows(bx);
    const int n = static_cast<int>(rows.size());
    // The draw reads the rows at the scroll the layout would clamp
    // to (the state is const here; a click earlier in the frame, or a list
    // that shrank, can leave it outside the list).
    const int top = std::clamp(st.dip_list_scroll, 0, std::max(0, n - kClipRows));
    if (top > 0) p.put_hotB(a.mg_cb, 240, kUpB);
    if (top + kClipRows < n) p.put_hotB(a.mg_cb, 241, kDownB);
    if (!a.pal) return;
    for (int i = 0; i < kClipRows && top + i < n; ++i) {
        const ClipRow& r = rows[static_cast<std::size_t>(top + i)];
        const B b = row_b(i);
        const bool over = point_in_rect(mx, my, ps.BX(b), ps.BY(b),
                                        static_cast<int>((ps.hi ? 196.0f : 168.0f) * ps.s),
                                        static_cast<int>((ps.hi ? 21.0f : 16.0f) * ps.s));
        int ink = r.ink ? r.ink : 87;
        if (over) ink = 181;
        if (r.ent != SIZE_MAX ? st.dip_row == r.ent : !st.dip_place.empty() && st.dip_place == r.text) ink = 3;
        p.textB(b, r.text, present::ink_colour(*a.pal, static_cast<std::uint8_t>(ink)));
    }
}

void clipboard_layout(const BookContext& bx, const PageSpace& ps, WidgetList& wl, float press_x) {
    ClipboardState& cb = bx.st.cb;
    if (!cb.open) return;
    wl.add(kClipCloseId, frame_rect(bx, ps, kCloseB, 245), [&bx] {
        bx.cues.play(UiCue::Click);
        clipboard_close(bx);
    });
    const int n = static_cast<int>(cb.rows.size());
    if (cb.scroll > 0)
        wl.add(kClipUpId, frame_rect(bx, ps, kUpB, 240), [&bx] {
            bx.cues.play(UiCue::Click);
            ClipboardState& c = bx.st.cb;
            c.scroll = std::max(0, c.scroll - kClipRows);
        });
    if (cb.scroll + kClipRows < n)
        wl.add(kClipDownId, frame_rect(bx, ps, kDownB, 241), [&bx] {
            bx.cues.play(UiCue::Click);
            ClipboardState& c = bx.st.cb;
            c.scroll = std::min(static_cast<int>(c.rows.size()) - kClipRows, c.scroll + kClipRows);
        });
    if (cb.mode <= 1)
        for (int i = 0; i < 2; ++i)
            if (cb.tray[static_cast<std::size_t>(i)] != 2)
                wl.add(kClipTrayId0 + i, frame_rect(bx, ps, tray_item(i), 248 + static_cast<std::size_t>(i)),
                       [&bx, i] {
                           bx.cues.play(UiCue::Click);
                           set_mode(bx, i);
                       });
    const ClipStrip& cs = kCatStrip[std::clamp(cb.mode, 0, 3)];
    for (int i = 0; i < cs.n; ++i)
        if (cb.cat_state[static_cast<std::size_t>(i)] != 2)
            wl.add(kClipCatId0 + i, frame_rect(bx, ps, cat_item(i), static_cast<std::size_t>(cs.lit) + i),
                   [&bx, i] {
                       bx.cues.play(UiCue::Click);
                       ClipboardState& c = bx.st.cb;
                       if (c.cat == i) return;
                       c.cat = i;
                       c.sub = -1;
                       c.scroll = 0;
                       c.sel = -1;
                       rebuild(bx);
                       clip_press_repaint(bx);   // 0x50F3C0(-1) / 0x50F050(-1)
                   });
    if (const ClipStrip* ss = sub_strip(cb.mode, cb.cat))
        for (int i = 0; i < ss->n; ++i)
            if (cb.sub_state[static_cast<std::size_t>(i)] != 2)
                wl.add(kClipSubId0 + i,
                       frame_rect(bx, ps, sub_item(i), static_cast<std::size_t>(ss->lit) + i, ss->bank_c),
                       [&bx, i] {
                           bx.cues.play(UiCue::Click);
                           ClipboardState& c = bx.st.cb;
                           c.sub = i;
                           c.scroll = 0;
                           c.sel = -1;
                           rebuild(bx);
                           clip_press_repaint(bx);
                       });
    if (gang_subs(cb.mode, cb.cat) >= 0)
        gang_switch_layout(bx, ps, wl, gang_switch_at(cb.mode), [&bx] {
            bx.st.cb.sel = -1;
            rebuild(bx);
            rebuild_tray(bx);
            clip_press_repaint(bx);
        });
    for (int i = 0; i < kClipRows && cb.scroll + i < n; ++i) {
        const B b = row_b(i);
        wl.add(kClipRowId0 + i,
               WidgetRect{ps.BX(b), ps.BY(b),
                          static_cast<int>((ps.hi ? 196.0f : 168.0f) * ps.s),
                          static_cast<int>((ps.hi ? 21.0f : 16.0f) * ps.s)},
               [&bx, i] {
                   bx.cues.play(UiCue::Click);
                   pick_row(bx, bx.st.cb.scroll + i);
               });
    }
    // The search box (rec +502, its own edit window in retail): a press on it
    // takes the keyboard back after a Return gave it up and places the caret at the
    // pressed column (0x5FAAF0).
    wl.add(kClipSearchId, search_rect(ps),
           [&bx, rel = press_x < 0.0f ? -1.0f
                                      : std::max(0.0f, press_x - static_cast<float>(search_rect(ps).x)),
            sc = ps.ts, hi = ps.hi] {
               clipboard_search_press(bx, bx.app.assets.ui_font ? &*bx.app.assets.ui_font : nullptr, rel,
                                      sc, hi);
               bx.st.cb.search_held = true;   // +148 == 9 stays latched while the button is down
           });
    // 0x5903D0's tail: the plate itself takes the click (returns 9).
    // And 9 is the deny cursor - 0x5FF080 answers 8 only for
    // the ids 10 / 100-298 / 400 / 418-438 / 700-818, so the bare plate is
    // dead paper to the cursor (BookScreen::live stops at it).
    wl.add(kClipBackId, frame_rect(bx, ps, kBOrdBackdrop, 244), [] {}).live = false;
}

void clipboard_draw(const BookContext& bx, const BookPaint& p, float mx, float my) {
    const ClipboardState& cb = bx.st.cb;
    if (!cb.open) return;
    const AppAssets& a = bx.app.assets;
    const PageSpace& ps = p.ps;
    const auto strip = [&](const ClipStrip& s, const B& pos, auto item, const auto& state, int gangs = -1) {
        const auto& bank = s.bank_c ? a.mg_cc : a.mg_cb;
        p.put_hotB(bank, s.base, pos);
        const bool second = gangs >= 0 && gang_tab_row(bx, 0) != 0;
        if (second) {
            std::array<WidgetRect, 4> tabs{};
            for (int k = 0; k < 4; ++k)
                tabs[static_cast<std::size_t>(k)] =
                    frame_rect(bx, ps, item(gangs + k), static_cast<std::size_t>(s.lit) + gangs + k, s.bank_c);
            second_gang_tabs(p, tabs);
        }
        for (int i = 0; i < s.n; ++i) {
            const int st = state[static_cast<std::size_t>(i)];
            if (st == 1 && second && i >= gangs && i < gangs + 4)
                put_gang_picture(p, bank, static_cast<std::size_t>(s.lit) + gangs, gang_tab_row(bx, i - gangs),
                                 ps.BX(item(i)), ps.BY(item(i)));
            else if (st == 1)
                p.put_hotB(bank, static_cast<std::size_t>(s.lit) + i, item(i));
            else if (st == 2)
                p.put_hotB(bank, static_cast<std::size_t>(s.dis) + i, item(i));
        }
    };
    p.put_hotB(a.mg_cb, 244, kBOrdBackdrop);
    p.put_hotB(a.mg_cb, 254, kBOrdListPlate);
    if (cb.mode <= 1) {
        p.put_hotB(a.mg_cb, 247, kTrayPos);
        for (int i = 0; i < 2; ++i) {
            const int st = cb.tray[static_cast<std::size_t>(i)];
            if (st == 1) p.put_hotB(a.mg_cb, 248 + static_cast<std::size_t>(i), tray_item(i));
            else if (st == 2) p.put_hotB(a.mg_cb, 250 + static_cast<std::size_t>(i), tray_item(i));
        }
    }
    strip(kCatStrip[std::clamp(cb.mode, 0, 3)], kCatPos, cat_item, cb.cat_state);
    if (const ClipStrip* ss = sub_strip(cb.mode, cb.cat))
        strip(*ss, kSubPos, sub_item, cb.sub_state, gang_subs(cb.mode, cb.cat));
    if (gang_subs(cb.mode, cb.cat) >= 0) gang_switch_draw(bx, p, gang_switch_at(cb.mode), mx, my);
    const auto over = [&](const WidgetRect& r) {
        return point_in_rect(mx, my, r.x, r.y, r.w, r.h);
    };
    const bool lmb = bx.st.lmb;
    const WidgetRect cr = frame_rect(bx, ps, kCloseB, 245);
    p.put_hotB(a.mg_cb, lmb && over(cr) ? 246u : 245u, kCloseB);
    const int n = static_cast<int>(cb.rows.size());
    if (cb.scroll > 0) {
        const WidgetRect r = frame_rect(bx, ps, kUpB, 240);
        p.put_hotB(a.mg_cb, lmb && over(r) ? 242u : 240u, kUpB);
    }
    if (cb.scroll + kClipRows < n) {
        const WidgetRect r = frame_rect(bx, ps, kDownB, 241);
        p.put_hotB(a.mg_cb, lmb && over(r) ? 243u : 241u, kDownB);
    }
    if (a.pal) {
        fill_search_band(bx, p);
        // The text draws from the window's top-left (0x5FADD0 L145: no text-widget
        // -3 bias) on a surface of the box's size, so a glyph crossing the right edge is cut
        // (0x5FA7B0 L50); then the caret while the box holds the keyboard.
        const WidgetRect sr = search_rect(ps);
        if (!cb.search.empty() && a.ui_font) {
            present::Framebuffer surf;
            surf.w = sr.w;
            surf.h = sr.h;
            surf.px.assign(static_cast<std::size_t>(sr.w) * static_cast<std::size_t>(sr.h), (*a.pal)[245]);
            a.ui_font->draw(surf, 0, 0, cb.search, (*a.pal)[87], ps.ts);
            for (int y = 0; y < sr.h; ++y) {
                const int oy = sr.y + y;
                if (oy < 0 || oy >= p.out.h) continue;
                for (int x = 0; x < sr.w; ++x) {
                    const int ox = sr.x + x;
                    if (ox < 0 || ox >= p.out.w) continue;
                    p.out.px[static_cast<std::size_t>(oy) * static_cast<std::size_t>(p.out.w) +
                             static_cast<std::size_t>(ox)] =
                        surf.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(sr.w) +
                                static_cast<std::size_t>(x)];
                }
            }
        }
        if (clipboard_has_keyboard(bx.st) && a.ui_font) {
            ClipboardState& wc = bx.st.cb;
            if (bx.st.clock_ms > wc.blink_ms) {
                wc.blink_ms = bx.st.clock_ms + 500;
                wc.caret_on = !wc.caret_on;
            }
            if (wc.caret_on) {
                const std::size_t c = std::min(wc.caret, wc.search.size());
                const int bar = std::max(1, static_cast<int>(2.0f * ps.ts));
                const int cx = c == 0 ? 0 : a.ui_font->text_width(wc.search.substr(0, c), ps.ts) - bar;
                fill_rect(p.out, sr.x + cx, sr.y, bar, a.ui_font->line_height(ps.ts), (*a.pal)[87]);
            }
        }
        for (int i = 0; i < kClipRows && cb.scroll + i < n; ++i) {
            const ClipRow& r = cb.rows[static_cast<std::size_t>(cb.scroll + i)];
            const B b = row_b(i);
            const WidgetRect rr{ps.BX(b), ps.BY(b),
                                static_cast<int>((ps.hi ? 196.0f : 168.0f) * ps.s),
                                static_cast<int>((ps.hi ? 21.0f : 16.0f) * ps.s)};
            int ink = r.ink ? r.ink : 87;
            if (over(rr)) ink = 181;
            if (cb.sel == cb.scroll + i) ink = 3;
            p.textB(b, r.text, present::ink_colour(*a.pal, static_cast<std::uint8_t>(ink)));
            if (r.mark) p.put_hotB(a.mg_cb, 252, row_flag_b(i));
            if (r.tick) p.put_hotB(a.mg_cb, 253, row_flag_b(i));
        }
    }
}

}  // namespace goc::game::ui::book
