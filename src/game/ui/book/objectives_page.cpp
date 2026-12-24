#include "game/ui/book/objectives_page.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <vector>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/world_queries.h"
#include "present/views/gang_text.h"

namespace goc::game::ui::book {

using assets::Rgba;

std::string ObjectivesPage::briefing() const {
    // The briefing tail is the session description city[8630] only (Session::load_scene:
    // the manifest text of a scenario, the section-25 string of a tutorial / loaded save, none for
    // a New City) - no manifest fallback, no invented text (0x704E30).
    const std::optional<std::string>& desc = bx_.app.world.description();
    // Verbatim, "XXX" included - 0x704E30 appends the stored text with no
    // search, replace or excision (the substitution / excision is retired).
    std::string brief = desc ? *desc : std::string();
    return brief;
}

void ObjectivesPage::draw_at(const BookPaint& p, int x0, int y0, int wrap_w,
                             int max_y, int scroll) const {
    content(p.ps, &p, x0, y0, wrap_w, max_y, scroll);
}

int ObjectivesPage::content(const PageSpace& ps, const BookPaint* paint, int x0, int y0,
                            int wrap_w, int max_y, int scroll) const {
    const core::World& world = bx_.app.world;
    const auto& ui_font = bx_.app.assets.ui_font;

    // The strings carry no colour code before the standings: all
    // default ink, and no "OBJECTIVES" caption (no such string in the exe).
    const Rgba kInk = bx_.inks.ink;
    const core::VictoryInfo& vic = world.victory();
    // Word-wrap helper for the page column (page-space width).
    int oy = y0 - scroll;
    const auto para = [&](const std::string& t, Rgba ink) {
        if (!ui_font) return;
        std::string line;
        std::istringstream iss(t);
        std::string word;
        while (iss >> word) {
            const std::string trial = line.empty() ? word : line + " " + word;
            if (ui_font->text_width(trial, ps.ts) > ps.W(wrap_w) &&
                !line.empty()) {
                if (paint && oy >= y0 && oy <= max_y) paint->text(x0, oy, line, ink);
                oy += 13;
                line = word;
            } else {
                line = trial;
            }
        }
        if (!line.empty()) {
            if (paint && oy >= y0 && oy <= max_y) paint->text(x0, oy, line, ink);
            oy += 13;
        }
        oy += 5;
    };
    // Header by type (the exact 0x704E30 strings).
    char hdr[128];
    switch (vic.type) {
        case 1:
            std::snprintf(hdr, sizeof(hdr),
                          "The first player to control %i blocks is "
                          "the winner.",
                          vic.target_blocks);
            para(hdr, kInk);
            para("Current territory:", kInk);
            break;
        case 2:
            std::snprintf(
                hdr, sizeof(hdr),
                "The first player to possess %s in assets "
                "is the winner.",
                format_money(static_cast<long long>(vic.target_assets))
                    .c_str());
            para(hdr, kInk);
            para("Current wealth:", kInk);
            break;
        case 3:
            std::snprintf(hdr, sizeof(hdr),
                          "The most powerful player at the end of %i "
                          "weeks is the winner.",
                          vic.target_weeks);
            para(hdr, kInk);
            para("Current power ratings:", kInk);
            break;
        default:
            para(world.description()
                     ? "Scenarios"
                     : "You are playing a normal, full length game.",
                 kInk);
            para("Current power ratings:", kInk);
            break;
    }
    // Standings: value per gang by type; eliminated gangs skipped ((flags &
    // 0x38000000) == 0x10000000 in the original = the recode's !active).
    // 0x704E30 prints `this[3884 / 3924 / 3964 + 8g + frames - 1]` of the
    // HUD object, which 0x440390 (run again by 0x5FD8A0 whenever the book opens)
    // fills from the stats ring: type 0 / 3 the 0x440390 power share (the remainder
    // walk makes the four sum to 100), type 1 field 1 (territory), type 2 field 0 (the wealth
    // rating). All of them are the NEWEST ring frame (index stats[200] - 1): the setup sample
    // (0x654C50 @0x6565C3 / 0x450F80 @0x456AE3) before the first rollover, the rollover's
    // 0x43B370 sample after. Never the live treasury, claims or 0x6608E0 share. A frame is a
    // history entry with a series (gang_power non-empty, the Graphs page's test).
    // (No frame at all only on a pre-1.3 GOCS save made before its first rollover: 0.)
    const core::WeekStat* frame = nullptr;
    for (auto it = world.history().rbegin(); it != world.history().rend(); ++it)
        if (!it->gang_power.empty()) {
            frame = &*it;
            break;
        }
    struct Standing {
        std::size_t g;
        long long v;
    };
    std::vector<Standing> rows;
    for (std::size_t g = 0; g < world.gangs().size(); ++g) {
        if (!world.gangs()[g].active) continue;
        long long v = 0;
        if (frame) {
            if (vic.type == 1) {
                if (g < frame->gang_territory.size()) v = frame->gang_territory[g];
            } else if (vic.type == 2) {
                if (g < frame->gang_assets.size()) v = frame->gang_assets[g];
            } else {
                if (g < frame->gang_power.size()) v = frame->gang_power[g];
            }
        }
        rows.push_back({g, v});
    }
    // 0x704E30's pick loop: the highest first, the lower gang slot on a tie.
    std::stable_sort(rows.begin(), rows.end(),
                     [](const Standing& a, const Standing& b) { return a.v > b.v; });
    // One line per gang (formats 0x7BDE94 / 0x7BDF74 / 0x7BE054 /
    // 0x7BE144): `\2<colour>First "Nick" Last` + 14 x \1 + `: %i%%` (types 0, 3)
    // or `: %i` (1, 2). The colour runs to the line's end. Each \1 tabs to the
    // next 16 px column of its own count (0x6A29A0), so the value starts at
    // native x 224 or right after a longer name. It names the gang's leader,
    // and the colour is byte_7AF9FC[colour row] as a game.pal index.
    const auto& pal = bx_.app.assets.pal;
    const auto& all = world.entities().all();
    for (const Standing& r : rows) {
        if (oy > max_y) break;
        const core::GangDef& gd = world.gangs()[r.g];
        std::string name = gd.name;
        const std::uint32_t b1 = world.designated_boss_index1(r.g);
        std::string first, nick, sur;
        if (b1 != 0 && b1 <= all.size() &&
            bx_.wq.person_triple(all[b1 - 1], first, nick, sur))
            name = first + " \"" + nick + "\" " + sur;
        const Rgba ink =
            pal ? (*pal)[present::kGangTextPalIndex[gd.colour_index & 3]] : kInk;
        if (paint && oy >= y0) paint->text(x0, oy, name, ink);
        if (paint && oy >= y0 && ui_font) {
            const int tab = ps.hi ? static_cast<int>(224 * ps.s) : ps.W(224);
            const std::string val = ": " + std::to_string(r.v) +
                                    (vic.type == 0 || vic.type == 3 ? "%" : "");
            ui_font->draw(paint->out,
                          ps.X(x0) + std::max(ui_font->text_width(name, ps.ts), tab),
                          ps.Y(oy) + paint->text_dy(), val, ink, ps.ts);
        }
        oy += 15;
    }
    oy += 8;
    // 0x704E30: after the standings: one empty line, then city[8630], then
    // the description in ink 1 (game.pal index 1), for every victory type.
    const std::string brief = briefing();
    const Rgba kTailInk = pal ? (*pal)[1] : kInk;
    if (world.description() && !brief.empty()) {
        // Manifest text carries '\n' newlines; wrap each line.
        std::string seg;
        for (char c : brief) {
            if (c == '\n') {
                if (!seg.empty()) para(seg, kTailInk);
                seg.clear();
            } else {
                seg.push_back(c);
            }
        }
        if (!seg.empty()) para(seg, kTailInk);
    }
    return oy - y0;
}

}  // namespace goc::game::ui::book
