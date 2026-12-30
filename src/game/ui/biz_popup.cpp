#include "game/ui/biz_popup.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "core/sim/world.h"
#include "game/pixel_font.h"
#include "game/sim_commands.h"
#include "game/ui/book_tables.h"
#include "game/ui/chrome.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"

namespace goc::game::ui {

using assets::Rgba;

BizPopupWindow::BizPopupWindow(const AppContext& app, const WorldQueries& wq,
                               UiCues& cues, PortraitFn portrait,
                               const std::vector<std::size_t>& roster)
    : app_(app), wq_(wq), cues_(cues), portrait_(std::move(portrait)),
      roster_(roster) {
    row_h_ = app_.assets.ui_font ? app_.assets.ui_font->line_height(1) : 16;
}

namespace {

const SprFont* font_ptr(const AppAssets& a) {
    return a.ui_font ? &*a.ui_font : nullptr;
}


}  // namespace

int occ_half_stars(int organisation, int business) {
    static const int kHalfStars[16] = {1, 2, 2, 3, 3, 4, 4, 5, 6, 7, 8, 8, 8, 9, 10, 10};
    const int idx = static_cast<std::uint8_t>((organisation + business) >> 1) >> 2;
    if (idx < 16) return kHalfStars[idx];
    switch (idx) {   // the open path's stack frame past the table (see the header)
        case 16: return 0x5C;
        case 17: return 0x09;
        case 18: return 0x6B;
        case 19: return 0x00;
        case 24: return 0x0B;
        case 25: return 0x2F;
        case 26: return 0x75;
        case 27: return 0x00;
        default: return 10;   // CAPTURE-RESIDUE: heap addresses / untraced frames
    }
}

// 0x6B10A0's default arm (+0x1C0): every kind of place but outside town (10), a municipal building (8) and an
// alley (12) has the picture. Streets are the recode's own card.
bool has_picture(const CellInfo& info) {
    return info.is_business || (info.type >= 1 && info.type <= 7) || info.type == 9;
}

bool BizPopupWindow::strip_for(const Selection& s, const core::Cell* cell) const {
    return cell != nullptr && has_picture(s.info) && wq_.biz_run(cell);
}

const core::Cell* BizPopupWindow::place_cell(const Selection& s) const {
    return has_picture(s.info) ? wq_.biz_cell(s.fc, s.fr) : nullptr;
}

BizPopupWindow::Occupier BizPopupWindow::occupier_of(const Selection& s, const core::Cell* cell) const {
    Occupier o;
    if (!cell || !has_picture(s.info)) return o;
    const core::World& w = app_.world;
    const int me = human_gang_idx(w);
    const bool known = wq_.biz_known(cell);
    o.ours = wq_.biz_run(cell);
    // 0x6B1840: a warehouse you don't know "just looks like a warehouse", without the line.
    o.line = cell->type != 6 || known;
    const auto& all = w.entities().all();
    const auto alive = [&](std::uint32_t index1) {
        return index1 > 0 && index1 <= all.size() && all[index1 - 1].kind == core::EntityKind::Person && all[index1 - 1].alive
                   ? &all[index1 - 1]
                   : nullptr;
    };
    o.person = alive(cell->runner_entity);
    int run_gang = cell->runner_gang;
    if (run_gang < 0 && cell->premises && cell->premises->ill_type <= 14) run_gang = cell->premises->owner_gang;
    if (!o.person && run_gang >= 0)   // a runner-less gang cell: its command (class 30)
        o.person = alive(w.designated_boss_index1(static_cast<std::size_t>(run_gang)));
    if (o.person && (o.person->raw_tag < 26 || o.person->raw_tag > 31)) o.person = nullptr;
    if (cell->type == 7 && w.grid() &&
        w.grid()->charity_subkind(cell->fine_col, cell->fine_row) == 1 && !o.person && run_gang < 0) {
        // The priest is a class-24 record, anchored at the first cell of
        // the church row. All three cells refer to the same priest.
        for (const auto& priest : all) {
            if (!core::World::is_class24_record(priest) || priest.anchor_col < 0 ||
                priest.anchor_row != cell->fine_row || priest.anchor_col / 5 != cell->fine_col / 5)
                continue;
            o.keeper = priest;
            std::string first, nick, last;
            if (wq_.person_triple(priest, first, nick, last))
                o.keeper_name = first.empty() ? last : last.empty() ? first : first + " " + last;
            break;
        }
        // Older cities can lack the priest record. Never invent a shopkeeper.
        if (o.keeper_name.empty()) o.keeper_name = "Church";
    } else if (!o.person && cell->occupied && run_gang < 0) {
        o.keeper = w.keeper_person(*cell);
        const core::World::OwnerInfo oi = w.owner_at(cell->fine_col, cell->fine_row);
        if (oi.kind == core::World::OwnerInfo::Kind::Civilian) o.keeper_name = oi.name;
    }
    o.shown = o.person != nullptr || !o.keeper_name.empty();
    // +0x170 := 0 for the player's own command (city+0x210), but in his headquarters (gang +0x2D0 / +0x2D2) 1.
    if (o.person && me >= 0) {
        const auto mine = static_cast<std::size_t>(me);
        const core::GangDef& g = w.gangs()[mine];
        const bool command = o.person == alive(w.designated_boss_index1(mine));
        const bool hq = cell->type == 2 && cell->premises && cell->premises->ill_type == 10 &&
                        cell->fine_col == g.hq_col && cell->fine_row == g.hq_row;
        if (command && !hq) o.shown = false;
    }
    // 0x6B1840 @0x6B1DFD: "This business is empty." of a place not known: this[92] = 0.
    if (!known && (cell->type == 2 || cell->type == 4)) o.shown = false;
    return o;
}

const BizSnap& BizPopupWindow::populate_snap(const core::Cell* cell) const {
    if (wq_.biz_snap_stale(snap_, cell)) {
        snap_ = wq_.biz_populate(cell);
        stars_ = -2;
    }
    return snap_;
}

void BizPopupWindow::save_wage_page(const Selection& s) {
    if (s.active && state.mode == 4) commit_wage(s);
}

void BizPopupWindow::close_window(Selection& sel) {
    if (!sel.active) return;
    save_wage_page(sel);
    state.mode = 1;
    state.confirm_text.clear();
    sel.active = false;
}

bool BizPopupWindow::confirm_page(const BizLayout& L) const {
    return L.strip && (state.mode == 2 || state.mode == 3 || state.mode == 5);
}

// The rows the body prints: the business / premises text, or on a confirm page the question.
std::vector<BizLine> BizPopupWindow::body_rows_for(const Selection& s,
                                                   const core::Cell* cell) const {
    if (strip_for(s, cell) && (state.mode == 2 || state.mode == 3 || state.mode == 5)) {
        std::vector<BizLine> q;
        for (const std::string& l : wrap_text(font_ptr(app_.assets), state.confirm_text, kBizW - 8))
            q.push_back({l, {10, 10, 10, 255}});
        return q;
    }
    const auto* font = font_ptr(app_.assets);
    const int width = kBizW - 8;
    auto rows = wq_.biz_body_lines(s.info, cell, font, width, &populate_snap(cell));
    // 0x6B1840 L579–591 / 734–746 feeds three colours to the same
    // cursor. 0x6A3380 L49–95 wraps at word boundaries. Measure the
    // whole sentence, then put each fragment back in its original ink.
    std::vector<BizLine> out;
    for (auto& row : rows) {
        if (row.runs.empty()) {
            if (row.text.empty() || !row.value.empty() || !row.cols.empty() || !font ||
                font->text_width(row.text) <= width) {
                out.push_back(std::move(row));
            } else {
                for (const auto& line : wrap_text(font, row.text, width)) out.push_back({line, row.col});
            }
            continue;
        }
        std::string text = row.text;
        for (const auto& run : row.runs) text += run.first;
        std::size_t pos = 0;
        for (const auto& line : wrap_text(font, text, width)) {
            const std::size_t end = pos + line.size();
            BizLine part{pos < row.text.size() ? row.text.substr(pos, line.size()) : "", row.col};
            std::size_t offset = row.text.size();
            for (const auto& [run, colour] : row.runs) {
                const auto begin = std::max(pos, offset);
                const auto stop = std::min(end, offset + run.size());
                if (begin < stop)
                    part.runs.emplace_back(run.substr(begin - offset, stop - begin), colour);
                offset += run.size();
            }
            out.push_back(std::move(part));
            pos = end + 1;   // skip the space at the break
        }
    }
    return out;
}

// GAPBOOK: the confirm button `i` (0 Yes, 1 No) - Buttons.spr frame 6 / 8 at client (10, 120) /
// (w - 64, 120). False without the bank (asset-less boots keep no buttons).
bool BizPopupWindow::confirm_btn_rect(int i, int cx0, int cy0, int S, int& x, int& y, int& w,
                                      int& h) const {
    const auto& bank = app_.assets.msgbox_buttons;
    const std::size_t fr = i == 0 ? 6 : 8;
    if (!bank || bank->size() <= fr + 1) return false;
    x = cx0 + (i == 0 ? 10 : kBizW - 64) * S;
    y = cy0 + 120 * S;
    w = (*bank)[fr].w * S;
    h = (*bank)[fr].h * S;
    return true;
}

BizLayout BizPopupWindow::layout_for(const Selection& s,
                                     const core::Cell* cell) const {
    BizLayout L;
    // / v0.13.49 correction: the FULL action strip (style 7 + mode 1)
    // belongs to OWNERSHIP (+0x150, the strip gate @006B14D7) — not
    // knownness. Not ours -> retail mode 6 + slot style 0: a plain view
    // with no strip/triplet.
    // STRIP-01: vt+0x5C is an occupier of ours; a shop we only protect gets the plain view.
    L.strip = strip_for(s, cell);
    L.photo = has_picture(s.info);
    L.content_y = L.strip ? kBizStripH : 0;
    L.header_x = L.photo ? 70 : 4;
    // 0x6B1840 L176/579/734 sets the body cursor below the buttons; the one-liners of a place without
    // the picture stand at (0, 0) (L163).
    L.body_y = L.content_y + (L.photo ? 75 : 0);
    L.body_rows = static_cast<int>(body_rows_for(s, cell).size());
    int bottom = L.body_y + L.body_rows * row_h_;
    if (state.mode == 4 && L.strip) {
        L.cluster_y = bottom + 4;
        bottom = L.cluster_y + kBizClusterH;
    }
    // GAPBOOK: a confirm page (modes 2 / 3 / 5) is the question in place of
    // the body (0x6B1840) and a client of height 148 (0x405FCE(w, 148) when it is not);
    // its Yes / No are Buttons.spr frames 6 / 8 at (10, 120) / (w - 64, 120) (0x6B05A0, drawn by
    // 0x6B09B0 through 0x5F9B10, frame + 1 while pressed).
    if (confirm_page(L)) {
        L.ch = kBizConfirmClientH;
        return L;
    }
    L.ch = std::max(kBizH, bottom + (row_h_ + 4) + 2);
    return L;
}

void BizPopupWindow::draw(FrameContext& fc) {
    const Selection& s = fc.sel;
    if (!s.active) return;
    present::Framebuffer& out = fc.fb;
    const int S = fc.wnd_scale;
    const AppAssets& A = app_.assets;
    const auto& ui_font = A.ui_font;
    const auto& winicons_bank = A.winicons_bank;
    const auto& bizwin_bank = A.bizwin_bank;
    const int kBizRowH = row_h_;
    const int kBizStatusH = row_h_ + 4;
    // Resolve the master cell for every selection (the knownness gates cover
    // the type-2/4 building family too, not just businesses).
    const core::Cell* cell = wq_.biz_cell(s.fc, s.fr);
    const BizLayout L = layout_for(s, cell);

    const int ch = L.ch;
    if (state.x < 0) { state.x = 12.0f; state.y = 58.0f; }   // seed (4,47)
    state.x = std::clamp(
        state.x, 0.0f,
        std::max(0.0f, static_cast<float>(out.w - (kBizW + 8) * S)));
    state.y = std::clamp(
        state.y, 34.0f,
        std::max(34.0f, static_cast<float>(out.h - (ch + 25) * S)));
    const int x = static_cast<int>(state.x), y = static_cast<int>(state.y);
    // Title picks (0x6B3C90): entity name; type 12 -> "An alley"; municipal
    // buildings keep their civic label. Business/building types print
    // aUnknown until scouted (the vt+0x90 gate).
    std::string title =
        !s.info.kind_name.empty() ? s.info.kind_name
        : s.info.is_business      ? "Business"
        : s.info.type == 8        ? "Municipal Building"
        : (s.info.type == 12 || s.info.type == 13) ? "An alley"
                                                   : "City ground";
    if (cell && s.info.type != 12 && s.info.type != 13 && (has_picture(s.info) || s.info.type == 8 || s.info.type == 10))
        title = wq_.biz_ours(cell) ? wq_.cell_get_name(*cell) : wq_.rooftop_chip_text(*cell);   // the same type switch (0x754570)
    if (cell && s.info.type != 2 && wq_.biz_run(cell)) {   // +0x1A0: our shop fronts for the block's premises
        const core::Cell* c = wq_.biz_cell(cell->fine_col / 5 * 5 + 2, cell->fine_row / 5 * 5 + 2);
        if (c && c->type == 2 && c->premises && c->premises->tile_col == cell->fine_col &&
            c->premises->tile_row == cell->fine_row)
            title += " (Front)";
    }
    draw_chrome_window(out, A, S, x, y, kBizW, ch, title);
    const int cx0 = x + 4 * S, cy0 = y + 21 * S;
    const BizActionGates ga =
        L.strip ? wq_.biz_action_gates(s.fc, s.fr) : BizActionGates{};
    const Rgba ink{10, 10, 10, 255};
    if (L.strip) {
        // ---- icon strip style 7 (§2 step 9 / §8.7): WindowIcons fr 6
        // (four 24px slots: Commence / Cease Trading 'd', repair 'e', shut 'f',
        // sell 'g') + fr 8 filler tiles to the client width. Per-slot state
        // overlays (§8.3): 1 latched -> fr 64-67, 2 disabled -> fr 68-71
        // plates. Shut/sell went LIVE under the shared disposal
        // gate; their confirm mode latches the face.
        const int slot_states[4] = {
            ga.trade,                     // 100 Commence / Cease Trading (0x6B10A0)
            ga.repair,                    // 101 Repair Business (0x6B10A0)
            !ga.shut_ok        ? 2
            : state.mode == 2  ? 1
                               : 0,       // 102 shut down
            !ga.sell_ok        ? 2
            : state.mode == 3  ? 1
                               : 0};      // 103 sell
        const bool wi_ok = winicons_bank && winicons_bank->size() > 71;
        if (wi_ok) {
            const goc::assets::Sprite& strip = (*winicons_bank)[6];
            if (strip.w > 0)
                draw_sprite_scaled(out, strip, cx0, cy0, strip.w * S,
                                   strip.h * S);
            const goc::assets::Sprite& fill = (*winicons_bank)[8];
            if (fill.w > 0)
                for (int fx = 96; fx < kBizW; fx += 32)
                    draw_sprite_scaled(out, fill, cx0 + fx * S, cy0,
                                       fill.w * S, fill.h * S);
            for (int i = 0; i < 4; ++i) {
                if (slot_states[i] == 0) continue;
                const std::size_t fr = static_cast<std::size_t>(
                    (slot_states[i] == 1 ? 64 : 68) + i);
                const goc::assets::Sprite& ov = (*winicons_bank)[fr];
                if (ov.w > 0)
                    draw_sprite_scaled(out, ov, cx0 + 24 * i * S, cy0,
                                       ov.w * S, ov.h * S);
            }
        } else {
            // Asset-less fallback: plain labelled chips, same slots.
            static const char* kFall[4] = {"P", "R", "SH", "$"};
            for (int i = 0; i < 4; ++i) {
                const int bx2 = cx0 + 24 * i * S;
                fill_rect(out, bx2, cy0, 24 * S, kBizStripH * S,
                          slot_states[i] == 2 ? Rgba{176, 170, 156, 255}
                                              : Rgba{206, 196, 174, 255});
                outline_rect(out, bx2, cy0, 24 * S, kBizStripH * S, 1,
                             Rgba{60, 50, 30, 255});
                if (ui_font)
                    ui_font->draw_centred(
                        out, bx2 + 12 * S,
                        cy0 + (kBizStripH * S - ui_font->line_height(1)) / 2,
                        kFall[i], ink, 1);
            }
        }
    }
    const int cyc = cy0 + L.content_y * S;   // content origin (below strip)
    // (adjudicated): the retail plate is TWO-ARM (0x6B09B0 steps
    // 3-4). Step 3: when the panel holds an occupier PORTRAIT (+0x114,
    // created by 0x6B4BC0 from the in-game Heads.dat manager 7C0018 when
    // "selectable" +0x170 — the KNOWN-branch of build_text) it draws the
    // occupier's 64x64 composed head at the client origin. Step 4: else
    // every building-family target (+0x1C0, set by populate BEFORE the
    // knownness branch) draws the ONE placeholder photo fr 9 —
    // BuildingWindow.spr carries no other photo and no per-venue-kind bank
    // exists anywhere in the retail assets, so the constant "butchers"
    // plate under Unknown titles IS the retail model (not an intel leak,
    // and no blank plate either). B02: whoever runs the place is shown, the shopkeepers and the
    // rivals' people too, known or not (0x6B4BC0 tests +0x170 alone; the home cell's
    // knownness only decides about the nickname).
    const Occupier occ = occupier_of(s, cell);
    const core::Entity* const face = !occ.line || !occ.shown ? nullptr
                                     : occ.person            ? occ.person
                                     : occ.keeper            ? &*occ.keeper
                                                             : nullptr;
    const assets::Sprite* occ_head = face ? portrait_(*face) : nullptr;
    if (L.photo && occ_head) {
        draw_sprite_scaled(out, *occ_head, cx0, cyc, 64 * S, 64 * S);
    } else if (L.photo && bizwin_bank && bizwin_bank->size() > 9) {
        const goc::assets::Sprite& ph = (*bizwin_bank)[9];
        if (ph.w > 0)
            draw_sprite_scaled(out, ph, cx0, cyc, ph.w * S, ph.h * S);
    }
    // The original draws the occupier's star rating beside the photo
    // when the target is "selectable" (portrait + +0x170 set, window spec
    // §8.3 step 3): full stars = BuildingWindow fr10 at (client+70+16i,
    // +35), half star fr11 appended. The value +0x1A8 is in half-star units
    // from the populate table [1,2,2,3,3,4,4,5,6,7,8,8,8,9,10,10]
    // [((+0xB5 Organisation + +0xAF Business) >> 1) >> 2] for the person
    // sub-kinds 28/29/31 (0x6B10A0 L218, @0x6B1663-@0x6B167B; SKL1: the old
    // "avg(fire, drive)" read with stealth for driving was wrong on both
    // bytes). Skill bytes are authored 0..63 (the 0x627A20 runner formula
    // divides the same two-skill sum by 126), so >>2 is the retail banding;
    // a band past the 16-entry table: occ_half_stars (retail reads its stack frame, no clamp;).
    // Only of a man of ours in a place of ours: the populate rates inside its +0x150 arm.
    if (L.photo && occ.ours && occ.shown && occ.person && bizwin_bank && bizwin_bank->size() > 11) {
        {
            const core::Entity& re = *occ.person;
            // 0x6B10A0 @0x6B15F0-@0x6B15FE rates classes 28-29 or 31;
            // the gang's command (class 30, the recode's raw_tag-31 boss) gets none.
            const auto& all_e = app_.world.entities().all();
            const bool command = is_gang(re.gang) &&
                                 app_.world.designated_boss_index1(static_cast<std::size_t>(re.gang)) ==
                                     static_cast<std::size_t>(&re - all_e.data()) + 1;
            if (!command && (re.raw_tag == 28 || re.raw_tag == 29 || re.raw_tag == 31)) {
                // +0x1A8 is the populate's snapshot, with retail's unclamped table read.
                if (stars_ == -2) stars_ = occ_half_stars(re.organisation, re.business);
                const int hs = stars_;
                const goc::assets::Sprite& fst = (*bizwin_bank)[10];
                const goc::assets::Sprite& hst = (*bizwin_bank)[11];
                int stx = cx0 + 70 * S;
                const int sty = cyc + 35 * S;
                for (int i = 0; i < hs / 2; ++i) {
                    if (fst.w > 0)
                        draw_sprite_scaled(out, fst, stx, sty, fst.w * S,
                                           fst.h * S);
                    stx += 16 * S;
                }
                if (hs % 2 == 1 && hst.w > 0)
                    draw_sprite_scaled(out, hst, stx, sty, hst.w * S,
                                       hst.h * S);
            }
        }
    }
    if (L.strip) {
        // ---- 26x25 triplet (408 sack / 409 Return to Base / 410 rate) at the §8.3
        // rects; frame groups 0-2 / 3-5 / 6-8 = normal/pressed/disabled
        // (§8.8).
        const bool wage_live = ga.pay_ok;
        const int frames[3] = {!ga.sack_ok       ? 2
                               : state.mode == 5 ? 1
                                                 : 0,      // 408 sack
                               ga.sack_ok ? 3 : 5,         // 409 (BIZ-01)
                               !wage_live        ? 8
                               : state.mode == 4 ? 7
                                                 : 6};     // wage page
        for (int i = 0; i < 3; ++i) {
            if (bizwin_bank &&
                static_cast<std::size_t>(frames[i]) < bizwin_bank->size()) {
                const goc::assets::Sprite& bf =
                    (*bizwin_bank)[static_cast<std::size_t>(frames[i])];
                if (bf.w > 0)
                    draw_sprite_scaled(out, bf, cx0 + kBizBtnX[i] * S,
                                       cyc + kBizBtnY * S, bf.w * S,
                                       bf.h * S);
            }
        }
    }
    if (ui_font) {
        // 1a (GH#1 player report, 2026-12-03): the header 0x6B4BC0. The occupier's name:
        // a class 26..31 person whose home cell (+0x3E / +0x3F, 0x664D50) is known to the
        // player (vt+0x90) as '%s "%s" %s', else '%s %s'; ink 176 when his wage +20 <
        // his demand, else 21 (@0x6B4CCF-@0x6B4CE3); a civilian keeper '%s %s' ink 21.
        // No occupier: "You don't have anyone running this business." when the player owns it
        //Else "Don't know who's running this place, boss.", ink 0. No
        // "Owner:" text and no gang / City / mood suffix exist in the exe (the recode's
        // "Owner: ... (cowed)" line is retired with CellInfo::owner_text / attach_owner).
        // B05: only where the original has the line.
        if (occ.line) {
            const auto& pal = A.pal;
            int ink_index = 0;
            const std::string hdr = header_text(s, ink_index);
            Rgba hink = pal ? (*pal)[static_cast<std::uint8_t>(ink_index)] : ink;
            hink.a = 255;   // Ink zero is black for the vacant / unknown keeper header.
            const int hw = kBizW - L.header_x - 6;
            std::vector<std::string> hl = wrap_text(font_ptr(A), hdr, hw);
            if (hl.size() > 2) hl.resize(2);
            int hy = cyc + 4 * S;   // cursor (0, 4)
            for (const std::string& hline : hl) {
                ui_font->draw(out, cx0 + L.header_x * S, hy, hline, hink, S);
                hy += kBizRowH * S;
            }
        }
        // Body rows: one string per row slot, clamped above the foot.
        const int max_y = cy0 + (ch - kBizStatusH - kBizRowH) * S;
        int ty = cy0 + L.body_y * S;
        for (const BizLine& l : body_rows_for(s, cell)) {
            if (ty > max_y) break;
            ui_font->draw(out, cx0 + 4 * S, ty, l.text, l.col, S);
            if (!l.runs.empty()) {   // GAPBOOK: the paying row's coloured runs
                int rx = ui_font->text_width(l.text);
                for (const auto& [rt, rc] : l.runs) {
                    ui_font->draw(out, cx0 + (4 + rx) * S, ty, rt, rc, S);
                    rx += ui_font->text_width(rt);
                }
            }
            if (!l.value.empty()) {
                // The row's five glyphs (0x6A3380): each steps to the next 16 px column.
                int tx = ui_font->text_width(l.text);
                for (int k = 0; k < 5; ++k) tx = (tx / 16 + 1) * 16;
                ui_font->draw(out, cx0 + (4 + tx) * S, ty, l.value, l.col, S);
            }
            if (l.icons != 0 && bizwin_bank && bizwin_bank->size() > 14) {   // 0x6B51C0: frames 12, 14, 13
                static constexpr int kCrate[3][3] = {{40, 5, 12}, {90, 10, 14}, {140, 10, 13}};
                for (int k = 0; k < 3; ++k) {
                    if ((l.icons >> k & 1) == 0) continue;
                    const goc::assets::Sprite& pic = (*bizwin_bank)[static_cast<std::size_t>(kCrate[k][2])];
                    if (pic.w > 0)
                        draw_sprite_scaled(out, pic, cx0 + kCrate[k][0] * S, ty + kCrate[k][1] * S, pic.w * S, pic.h * S);
                }
            }
            for (int tx = l.cols.empty() ? 0 : ui_font->text_width(l.text); const std::string& col : l.cols) {
                for (int k = 0; k < 3; ++k) tx = (tx / 16 + 1) * 16;
                ui_font->draw(out, cx0 + (4 + tx) * S, ty, col, l.col, S);
                tx += ui_font->text_width(col);
            }
            ty += kBizRowH * S;
        }
        // No status line - the panel has none in retail (0x6B3DE0 prints nothing; the
        // foot reservation stays until the layout item).
    }
    // ---- manager-wage page (mode 4, §8.5 widgets 199/200; -1:
    // retail draws the mgmt slider template + two spinner arrows over
    // BizPanel+0x1C8, clamp $1..999, committed to the occupier's wage).
    // No heading (the retail page is a bare slider cluster; its
    // opener's tooltip 421 reads "Hood Pay").
    if (state.mode == 4 && L.cluster_y > 0 && ui_font) {
        const int ry = cy0 + L.cluster_y * S;
        fill_rect(out, cx0 + 2 * S, ry, (kBizW - 8) * S, kBizClusterH * S,
                  Rgba{222, 212, 190, 255});
        outline_rect(out, cx0 + 2 * S, ry, (kBizW - 8) * S,
                     kBizClusterH * S, 1, Rgba{60, 50, 30, 255});
        // Spinner pair (199 down / 200 up) + the staged wage.
        const auto spin = [&](int bx2, const char* t) {
            fill_rect(out, bx2, ry + 18 * S, 18 * S, 18 * S,
                      Rgba{206, 196, 174, 255});
            outline_rect(out, bx2, ry + 18 * S, 18 * S, 18 * S, 1,
                         Rgba{60, 50, 30, 255});
            ui_font->draw_centred(out, bx2 + 9 * S, ry + 18 * S + 4 * S, t,
                                  ink, S);
        };
        spin(cx0 + 8 * S, "-");
        spin(cx0 + 74 * S, "+");
        char lv[48];
        std::snprintf(lv, sizeof(lv), "$%d", state.wage);
        ui_font->draw_centred(out, cx0 + 50 * S, ry + 22 * S, lv, ink, S);
        ui_font->draw(out, cx0 + 100 * S, ry + 22 * S, "a week", ink, S);
    }
    // ---- confirm pages (modes 2/3/5): the question is the body (above); the Yes / No buttons are
    // Buttons.spr frames 6 / 8 (0x6B05A0 / 0x5F9B10; retail draws frame + 1 while held).
    if (confirm_page(L)) {
        const auto& bank = A.msgbox_buttons;
        for (int i = 0; i < 2; ++i) {
            int bx = 0, by = 0, bw = 0, bh = 0;
            if (!confirm_btn_rect(i, cx0, cy0, S, bx, by, bw, bh)) break;
            const std::size_t fr = i == 0 ? 6u : 8u;   // CHOICE: the held frame + 1 is not drawn
            draw_sprite_scaled(out, (*bank)[fr], bx, by, bw, bh);
        }
    }
}

// The retail 0x6B0CF0 buttons hit-test their frame masks (the
// 0x6A1420 sprite_mask_hit_test discipline the clock buttons already use),
// not their bounding rects; the group base frame (0/3/6) carries the same
// silhouette as its pressed/disabled variants. Falls back to the old rect
// when the bank is absent (asset-less boots).
bool BizPopupWindow::btn_mask_hit(int i, float mx, float my, int cx0,
                                  int cyc, int S) const {
    const auto& bizwin_bank = app_.assets.bizwin_bank;
    const float ox = static_cast<float>(cx0 + kBizBtnX[i] * S);
    const float oy = static_cast<float>(cyc + kBizBtnY * S);
    if (!bizwin_bank || bizwin_bank->size() < 9 ||
        (*bizwin_bank)[static_cast<std::size_t>(i) * 3].w <= 0)
        return point_in_rect(mx, my, ox, oy, 26 * S, 25 * S);
    const goc::assets::Sprite& bf =
        (*bizwin_bank)[static_cast<std::size_t>(i) * 3];
    const int gx = static_cast<int>(std::floor((mx - ox) / S));
    const int gy = static_cast<int>(std::floor((my - oy) / S));
    if (gx < 0 || gx >= bf.w || gy < 0 || gy >= bf.h) return false;
    return bf.pixels[static_cast<std::size_t>(gy) * bf.w + gx].a != 0;
}

// Widget under the cursor, mirroring the click path's rects: strip slots
// -> 100..103, triplet -> 408/409/410 (0 = none). The captions are the
// retail Tooltips.dat ids (3).
// GAPBOOK: the popup's vt+0x78 0x6B0FA0 - 100 -> 511, 101..103 ->
// 512..514, 408..410 -> 515..517, the title 402 and the client 9 -> 507, a disabled button
// (zone 11) -> 523.
int BizPopupWindow::help_id_at(const FrameContext& fc, float x, float y) const {
    if (!fc.sel.active || state.x < 0) return 0;
    const int S = fc.wnd_scale;
    const int id = widget_at(fc.sel, x, y, S);
    if (id == 100) return 511;
    if (id >= 101 && id <= 103) return 511 + (id - 100);
    if (id >= 408 && id <= 410) return 515 + (id - 408);
    const int c = hit(fc, x, y);
    if (c == 8 && y >= state.y + 21 * S) return 523;   // an arrow over the client: a dead plate
    if (c == 8) return 0;                              // the close box (400)
    return 507;
}

int BizPopupWindow::widget_at(const Selection& s, float mx, float my,
                              int S) const {
    if (!s.active || state.x < 0 || state.dragging) return 0;
    const core::Cell* cell = place_cell(s);
    const BizLayout L = layout_for(s, cell);
    if (!L.strip) return 0;
    const int cx0 = static_cast<int>(state.x) + 4 * S;
    const int cy0 = static_cast<int>(state.y) + 21 * S;
    const int cyc = cy0 + L.content_y * S;
    if (my >= cy0 && my < cy0 + kBizStripH * S && mx >= cx0 &&
        mx < cx0 + 96 * S) {
        // 0x6B0CF0: strip slots gate on state != 2 before the
        // tooltip push — disabled plates stay caption-less. (The strip is
        // the style-7 24px slot run over a solid bar — positional
        // addressing IS the retail hit model for it.)
        const int slot = static_cast<int>(mx - cx0) / (24 * S);
        // Shutdown / Sell through the gates the draw, the cursor
        // and the click use (they were hard-wired disabled here, so their
        // captions 78 / 79 never armed).
        const BizActionGates ga = wq_.biz_action_gates(s.fc, s.fr);
        const int states[4] = {ga.trade, ga.repair, ga.shut_ok ? 0 : 2, ga.sell_ok ? 0 : 2};
        return states[slot] == 2 ? 0 : 100 + slot;
    }
    // Triplet tooltips ride the PIXEL mask (the tooltip
    // anchors before the state-2 -> code-11 downgrade).
    for (int i = 0; i < 3; ++i)
        if (btn_mask_hit(i, mx, my, cx0, cyc, S)) return 408 + i;
    return 0;
}

void BizPopupWindow::arm_hover(int widget, double dt) {
    if (widget == hover.id) {
        if (widget != 0) hover.t += dt;
    } else {
        hover.id = widget;
        hover.t = 0.0;
    }
}

// 400 ms hover arm, then the caption plate rides until the cursor leaves
// the widget (tooltip_request 0x42B4C0 behaviour).
void BizPopupWindow::draw_caption(FrameContext& fc) const {
    const AppAssets& A = app_.assets;
    if (hover.id == 0 || hover.t < 0.4 || A.tooltips.empty()) return;
    // Caption reconciliation vs the AUTHORED table: the old
    // widget-23 law (0x6B10A0) indexes into message-filter
    // captions ("Repair Business"/"All") — the shipped popup strip family
    // sits at rows 76-79 (Commence-Trading/Repair/Shutdown/Sell, widget-24).
    // Each recode button carries the authored caption for the ACTION it
    // performs: Commence / Cease Trading 76 (widget 100 is retail's
    // toggle) / Repair Business 77 / Shutdown 78 / Sell Business 79; the triplet
    // = Sack Hood 419 / Return to Base 420 / Hood Pay 421 (0x6B0CF0; test-pinned vs the
    // file in tests/test_helpdat.cpp).
    static const std::size_t kStripTips[4] = {76, 77, 78, 79};
    static const std::size_t kTripletTips[3] = {419, 420, 421};
    const std::size_t tip =
        hover.id >= 408
            ? kTripletTips[static_cast<std::size_t>(hover.id - 408)]
            : kStripTips[static_cast<std::size_t>(hover.id - 100)];
    if (tip >= A.tooltips.size() || A.tooltips[tip].empty()) return;
    const std::string& cap = A.tooltips[tip];
    present::Framebuffer& out = fc.fb;
    const Selection& s = fc.sel;
    const int S = fc.wnd_scale;
    const core::Cell* cell = place_cell(s);
    const BizLayout L = layout_for(s, cell);
    const int cx0 = static_cast<int>(state.x) + 4 * S;
    const int cy0 = static_cast<int>(state.y) + 21 * S;
    const int cyc = cy0 + L.content_y * S;
    // Anchor: strip plates sit under the strip band; triplet plates at the
    // original's (+x, +84) anchor below the button row.
    int ax, ay;
    if (hover.id >= 408) {
        ax = cx0 + kBizBtnX[hover.id - 408] * S;
        ay = cyc + 84 * S;
    } else {
        ax = cx0 + 24 * (hover.id - 100) * S;
        ay = cy0 + (kBizStripH + 1) * S;
    }
    const SprFont* cf =
        A.tip_font ? &*A.tip_font : (A.ui_font ? &*A.ui_font : nullptr);
    // hud_text draws the caption at the tooltip font's native size — the
    // plate hugs it (the chip's w=textW+6 h=lineH+6 discipline).
    const int tw =
        cf ? cf->text_width(cap, 1) : static_cast<int>(cap.size()) * 6;
    const int th = cf ? cf->line_height(1) : 10;
    const int w = tw + 12, h = th + 8;
    ax = std::clamp(ax, 0, std::max(0, out.w - w));
    ay = std::clamp(ay, 0, std::max(0, out.h - h));
    // The plan-view chip's plate style (palette 253/213/134, spec §3.3).
    const auto& pal = A.pal;
    const Rgba bg = (*pal)[253], rule = (*pal)[213], tink = (*pal)[134];
    fill_rect_alpha(out, ax, ay, w, h, bg, 245);
    outline_rect(out, ax, ay, w, h, 1, rule);
    hud_text(out, cf, ax + 6, ay + 4, 2, tink, cap);
}

void BizPopupWindow::commit_wage(const Selection& s) {
    // BIZ-02: `if (+0x1C4)` (0x6B0700 L25, 0x6B3DE0 L289 / L359 / L497): an untouched page saves
    // nothing, so a pay the city file wrote is not turned into a change either.
    if (!state.wage_changed) return;
    state.wage_changed = false;
    const std::size_t mi = wq_.biz_manager(s.fc, s.fr);
    if (mi == SIZE_MAX) return;
    const CmdResult r = app_.cmd.set_manager_wage(
        {static_cast<std::uint32_t>(mi), state.wage});
    (void)r;   // No "Wage set" line
}

std::string BizPopupWindow::gangster_name(const core::Entity& e) const {
    std::string f, n, l;
    (void)wq_.person_triple(e, f, n, l);
    const core::Cell* home = wq_.biz_cell(e.home_col, e.home_row);
    const bool known = home && wq_.biz_known(home);
    return known && !n.empty() ? f + " \"" + n + "\" " + l : f + " " + l;
}

std::string BizPopupWindow::header_text(const Selection& s, int& ink_index) const {
    std::string hdr;
    ink_index = 0;
    const Occupier o = occupier_of(s, wq_.biz_cell(s.fc, s.fr));
    if (o.shown && o.person) {
        const core::Entity& occ = *o.person;
        hdr = gangster_name(occ);
        ink_index = occ.paid_wage() + 20 < static_cast<std::int16_t>(occ.wage_demand) ? 176 : 21;
    } else if (o.shown) {
        hdr = o.keeper_name;   // first + last
        ink_index = 21;
    }
    if (hdr.empty()) {
        hdr = o.ours ? "You don't have anyone running this business."
                     : "Don't know who's running this place, boss.";
        ink_index = 0;
    }
    return hdr;
}

void BizPopupWindow::follow_drag(const platform::InputFrame& in) {
    if (!state.dragging) return;
    if (!in.lmb_down) {
        state.dragging = false;
    } else {
        // Keep the left edge out of the unpositioned (negative x) state.
        state.x = static_cast<float>(std::max(0, static_cast<int>(in.mouse_x - state.drag_dx) & ~3));
        state.y = in.mouse_y - state.drag_dy;
    }
}

void BizPopupWindow::spin_repeat(const platform::InputFrame& in, double dt,
                                 const FrameContext& fc, bool book_open) {
    if (state.spin_dir == 0) return;
    const Selection& sel = fc.sel;
    bool held_on_arrow = false;
    if (in.lmb_down && !book_open && state.mode == 4 && sel.active &&
        state.x >= 0) {
        const int S = fc.wnd_scale;
        const core::Cell* cell = place_cell(sel);
        const BizLayout L = layout_for(sel, cell);
        if (L.cluster_y > 0) {
            const int cx0 = static_cast<int>(state.x) + 4 * S;
            const int ry = static_cast<int>(state.y) + 21 * S + L.cluster_y * S;
            const int bx2 = cx0 + (state.spin_dir < 0 ? 8 : 74) * S;
            held_on_arrow = in.mouse_x >= bx2 && in.mouse_x < bx2 + 18 * S &&
                            in.mouse_y >= ry + 18 * S &&
                            in.mouse_y < ry + 36 * S;
        }
    }
    if (!held_on_arrow) {
        state.spin_dir = 0;
        state.spin_hold = 0.0;
    } else {
        state.spin_hold += dt;
        if (state.spin_hold >= 0.3) {
            state.wage = std::clamp(state.wage + state.spin_dir, 1, 999);
            state.wage_changed = true;
        }
    }
}

// The popup hit-test (0x6B0CF0) reports DISABLED slots dead and
// the base mapper (0x735F80) turns dead/0 - and the strip's between-slot
// dead zone 11 - into deny 9; enabled widgets keep the arrow 8; the movable
// title shows the move arrows (402 -> 11). Slot/button liveness mirrors the
// click path and the draw-side state plates exactly.
void BizPopupWindow::layout(const FrameContext& fc) {
    const Selection& s = fc.sel;
    up_ = s.active;
    if (!s.active) {
        last_cell_ = nullptr;
        last_fc_ = last_fr_ = -1;
        return;
    }
    const core::Cell* cell = wq_.biz_cell(s.fc, s.fr);
    const bool moved = cell ? cell != last_cell_
                            : (last_cell_ != nullptr || s.fc != last_fc_ || s.fr != last_fr_);
    if (moved) stamp_ = next_open_stamp();
    last_cell_ = cell;
    last_fc_ = s.fc;
    last_fr_ = s.fr;
}

int BizPopupWindow::hit(const FrameContext& fc, float mx3, float my3) const {
    const Selection& sel = fc.sel;
    if (!sel.active || state.x < 0) return -1;
    const int S = fc.wnd_scale;
    const core::Cell* cell = place_cell(sel);
    const BizLayout L = layout_for(sel, cell);
    const float ow = static_cast<float>((kBizW + 8) * S);
    const float oh = static_cast<float>((L.ch + 25) * S);
    if (!point_in_rect(mx3, my3, state.x, state.y, ow, oh)) return -1;
    const int h0 = chrome_hit(S, static_cast<int>(state.x),
                              static_cast<int>(state.y), mx3, my3);
    int want = h0 == 402 ? 11 : h0 == 400 ? 8 : 10;
    if (want == 10 && L.strip) {
        const int cx0 = static_cast<int>(state.x) + 4 * S;
        const int cy0 = static_cast<int>(state.y) + 21 * S;
        const int cyc = cy0 + L.content_y * S;
        if (my3 >= cy0 && my3 < cy0 + kBizStripH * S) {
            // Icon strip: 4 slots ('d'..'g' = 100-103), filler tiles beyond
            // = dead zone. Shut/sell follow the shared disposal
            // gate like their clicks.
            if (mx3 >= cx0 && mx3 < cx0 + 96 * S) {
                const int slot = static_cast<int>(mx3 - cx0) / (24 * S);
                const BizActionGates ga3 = wq_.biz_action_gates(sel.fc, sel.fr);
                const int states[4] = {ga3.trade, ga3.repair,
                                       ga3.shut_ok ? 0 : 2,
                                       ga3.sell_ok ? 0 : 2};
                want = states[slot] == 2 ? 9 : 8;
            } else {
                want = 9;
            }
        } else if (my3 >= cyc + kBizBtnY * S &&
                   my3 < cyc + (kBizBtnY + 25) * S) {
            // 26x25 triplet (408 sack / 409 Return to Base / 410 rate): each gates
            // like its click. The cursor rides the PIXEL mask like the
            // click (0x6A1420 discipline).
            const BizActionGates g3 = wq_.biz_action_gates(sel.fc, sel.fr);
            const bool live3[3] = {g3.sack_ok, g3.sack_ok, g3.pay_ok};
            for (int i = 0; i < 3; ++i)
                if (btn_mask_hit(i, mx3, my3, cx0, cyc, S))
                    want = live3[i] ? 8 : 9;
        } else if (state.mode == 4 && L.cluster_y > 0) {
            // Manager-wage spinner pair (199/200).
            const int ry = cy0 + L.cluster_y * S;
            if (my3 >= ry + 18 * S && my3 < ry + 36 * S &&
                ((mx3 >= cx0 + 8 * S && mx3 < cx0 + 26 * S) ||
                 (mx3 >= cx0 + 74 * S && mx3 < cx0 + 92 * S)))
                want = 8;
        }
    }
    return want;
}

bool BizPopupWindow::click(FrameContext& fc, float click_x, float click_y) {
    Selection& sel = fc.sel;
    if (!sel.active || state.x < 0) return false;
    const int S = fc.wnd_scale;
    const core::Cell* cell = place_cell(sel);
    const BizLayout L = layout_for(sel, cell);
    const float ow = static_cast<float>((kBizW + 8) * S);
    const float oh = static_cast<float>((L.ch + 25) * S);
    if (!point_in_rect(click_x, click_y, state.x, state.y, ow, oh))
        return false;
    const int hit = chrome_hit(S, static_cast<int>(state.x),
                               static_cast<int>(state.y), click_x, click_y);
    if (hit == 400) {          // close box
        // Destroy commits a pending manager wage (§8.2 / 0x6B0700's
        // widget-410 commit); a live confirm page dies unanswered (retail
        // 400 closes).
        if (state.mode == 4) commit_wage(sel);
        state.mode = 1;
        state.confirm_text.clear();
        sel.active = false;
        cues_.play(UiCue::Click);
    } else if (hit == 402) {   // title-bar drag
        state.dragging = true;
        state.drag_dx = click_x - state.x;
        state.drag_dy = click_y - state.y;
    } else if (L.strip &&
               (state.mode == 2 || state.mode == 3 || state.mode == 5)) {
        // Confirm page: while it is up only the Yes/No pair answers
        // (retail 411/412; every other widget waits, the roster-confirm
        // convention).
        const int cx0 = static_cast<int>(state.x) + 4 * S;
        const int cy0 = static_cast<int>(state.y) + 21 * S;
        const core::Cell* cc = wq_.biz_cell(sel.fc, sel.fr);
        if (confirm_page(L) && cc) {
            // GAPBOOK: the Buttons.spr frame rects (0x6B05A0), Yes then No.
            const auto plate_hit = [&](int i) {
                int bx = 0, by = 0, bw = 0, bh = 0;
                if (!confirm_btn_rect(i, cx0, cy0, S, bx, by, bw, bh)) return false;
                return click_x >= bx && click_x < bx + bw && click_y >= by && click_y < by + bh;
            };
            const int human = human_gang_idx(app_.world);
            if (plate_hit(0)) {   // YES (411)
                // The SELECTED cell: the commands resolve its master + the
                // shared deny lines.
                const CellGangCmd at{static_cast<std::uint32_t>(sel.fc),
                                     static_cast<std::uint32_t>(sel.fr),
                                     human};
                if (state.mode == 2) {
                    const CmdResult r = app_.cmd.book_shutdown(at);
                    (void)r;   // No status text (retail's feedback is the rebuilt body)
                } else if (state.mode == 3) {
                    const CmdResult r = app_.cmd.book_sale(at);
                    (void)r;   // No status text
                } else {
                    const CmdResult r = app_.cmd.sack_manager(at);
                    if (r.ok) std::printf("[popup] sacked entity %zu\n", r.entity);
                }
                state.mode = 1;
                state.confirm_text.clear();
                cues_.play(UiCue::Click);
            } else if (plate_hit(1)) {   // NO
                state.mode = 1;
                state.confirm_text.clear();
                cues_.play(UiCue::Click);
            }
        }
    } else if (L.strip) {
        // ---- client widgets: rects mirror the layout (the hit-boxes are
        // the drawn boxes). Disabled slots are dead zones like the
        // original's hit code 11.
        const int human = human_gang_idx(app_.world);
        const int cx0 = static_cast<int>(state.x) + 4 * S;
        const int cy0 = static_cast<int>(state.y) + 21 * S;
        const int cyc = cy0 + L.content_y * S;
        // Icon strip band: slot = (x - x0) / 24 (§5.1).
        const bool in_strip = click_y >= cy0 &&
                              click_y < cy0 + kBizStripH * S &&
                              click_x >= cx0 && click_x < cx0 + 96 * S;
        const int slot =
            in_strip ? static_cast<int>(click_x - cx0) / (24 * S) : -1;
        // 26x25 triplet row (408/409/410).
        const bool in_btns = click_y >= cyc + kBizBtnY * S &&
                             click_y < cyc + (kBizBtnY + 25) * S;
        // Triplet clicks land on the PIXEL mask (0x6A1420
        // discipline) — corner clicks between the rounded button faces fall
        // through like retail.
        const auto btn = [&](int bx2) {
            const int bi = bx2 >= kBizBtnX[2]   ? 2
                           : bx2 >= kBizBtnX[1] ? 1
                                                : 0;
            return in_btns && btn_mask_hit(bi, click_x, click_y, cx0, cyc, S);
        };
        if (slot == 0) {
            // 'd' widget 100: Commence / Cease Trading (0x6B3DE0 case 'd'). State 1 (trading)
            // -> 0x407112(x, y, 0); state 0 -> 0x407112(x, y, 1); state 2 (under works) is a
            // dead slot (0x6B0CF0) and does nothing.
            const int st = wq_.biz_action_gates(sel.fc, sel.fr).trade;
            if (st != 2) {
                // BIZ-02: the toggle's own re-populate (0x6B10A0: +0x140 := 1, +0x1C8 := his pay)
                // drops a pay being edited in the original.
                if (app_.world.fix_original_bugs()) save_wage_page(sel);
                app_.cmd.set_trading({cell->fine_col, cell->fine_row, st == 0});
                state.mode = 1;
                cues_.play(UiCue::Click);
            } else {
                cues_.play(UiCue::Invalid);
            }
        } else if (slot == 1) {
            // REPAIR-01 (BIZ-03): 'e' widget 101, the hammer: Repair Business (0x6B3DE0 case 'e'
            // -> 0x4084B3(x, y, on)). Was a Collect order, which is given on the planner.
            const int st = wq_.biz_action_gates(sel.fc, sel.fr).repair;
            if (st != 2) {
                if (app_.world.fix_original_bugs()) save_wage_page(sel);
                app_.cmd.set_repair({cell->fine_col, cell->fine_row, st == 0});
                state.mode = 1;
                cues_.play(UiCue::Click);
            } else {
                cues_.play(UiCue::Invalid);
            }
        } else if (slot == 2 || slot == 3) {
            // 'f'/'g' shut/sell (LIVE): the shared disposal gate
            // opens the retail confirm page (mode 2/3, 0x6B0CF0);
            // every denied arm beeps + explains (surface).
            const BizActionGates ga = wq_.biz_action_gates(sel.fc, sel.fr);
            const bool ok2 = slot == 2 ? ga.shut_ok : ga.sell_ok;
            if (ok2) {
                save_wage_page(sel);   // 0x6B3DE0 case 'f'; 'g' leaves it to the window's end
                if (slot == 2) {
                    state.mode = 2;
                    state.confirm_text =
                        "Do you really want to shut down this business?";
                } else {
                    // Panel +0x168 = vt+0xE0 (0x626CA0), @0x6B1BFC.
                    // (0x6B1BFC-@0x6B1C47): "...sell for " + money(+0x168) + " " + "?".
                    const std::string q =
                        "Do you really want to sell for " +
                        format_money(app_.world.cell_quote_value(cell->fine_col, cell->fine_row)) +
                        " ?";
                    state.mode = 3;
                    state.confirm_text = q;
                }
                cues_.play(UiCue::Click);
            } else {
                cues_.play(UiCue::Invalid);
            }
        } else if (btn(kBizBtnX[0])) {
            // 408 sack (LIVE): our stationed manager -> the mode-5
            // confirm with the retail sack string (0x7A5290 form); denied
            // arms explain.
            const BizActionGates ga = wq_.biz_action_gates(sel.fc, sel.fr);
            if (ga.sack_ok) {
                save_wage_page(sel);   // 0x6B3DE0 case 408
                state.mode = 5;
                state.confirm_text = "Do you really want to sack " +
                                     gangster_name(app_.world.entities().all()[ga.manager]) + "?";
                cues_.play(UiCue::Click);
            } else {
                cues_.play(UiCue::Invalid);
            }
        } else if (btn(kBizBtnX[1])) {
            // BIZ-01 (GitHub #10): 409 = Return to Base (0x6B3DE0 -> 0x686960). Was a Raid
            // order, which is given on the planner.
            const BizActionGates ga = wq_.biz_action_gates(sel.fc, sel.fr);
            if (ga.sack_ok && human >= 0) {
                app_.cmd.return_manager({static_cast<std::uint32_t>(sel.fc),
                                         static_cast<std::uint32_t>(sel.fr), human});
                if (state.mode == 4) state.mode = 1;   // the wage page goes with him
                cues_.play(UiCue::Click);
            } else {
                cues_.play(UiCue::Invalid);
            }
        } else if (btn(kBizBtnX[2])) {
            // 410: manager-wage page toggle (1; live only with
            // our own manager occupying); leaving commits (§8.5).
            const std::size_t mi = wq_.biz_manager(sel.fc, sel.fr);
            if (!wq_.biz_action_gates(sel.fc, sel.fr).pay_ok) {
                // Disabled -> the deny cue (retail has no text).
                cues_.play(UiCue::Invalid);
            } else if (state.mode == 4) {
                commit_wage(sel);
                state.mode = 1;
                cues_.play(UiCue::Click);
            } else {
                state.mode = 4;
                // 0x6B10A0 L223 seeds the spinner from the manager's
                // pay. The 1..999 limits apply when editing the amount.
                state.wage = app_.world.entities().all()[mi].paid_wage();
                state.wage_changed = false;
                cues_.play(UiCue::Click);
            }
        } else if (state.mode == 4 && L.cluster_y > 0) {
            // Wage spinners (199 down / 200 up), $1..999; arming spin_dir
            // feeds the 300 ms-then-every-frame hold repeat (+0x130/+0x134
            // gates).
            const int ry = cy0 + L.cluster_y * S;
            const auto sp = [&](int bx2) {
                return click_x >= bx2 && click_x < bx2 + 18 * S &&
                       click_y >= ry + 18 * S && click_y < ry + 36 * S;
            };
            if (sp(cx0 + 8 * S)) {
                state.wage = std::max(1, state.wage - 1);
                state.wage_changed = true;
                state.spin_dir = -1;
                state.spin_hold = 0.0;
                cues_.play(UiCue::Click);
            } else if (sp(cx0 + 74 * S)) {
                state.wage = std::min(999, state.wage + 1);
                state.wage_changed = true;
                state.spin_dir = 1;
                state.spin_hold = 0.0;
                cues_.play(UiCue::Click);
            }
        }
    }
    return true;   // the window body swallows the press
}

}  // namespace goc::game::ui
