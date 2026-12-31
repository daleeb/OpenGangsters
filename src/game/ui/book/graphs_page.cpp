#include "game/ui/book/graphs_page.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/pixel_font.h"
#include "game/ui/book/gang_tabs.h"
#include "game/ui/book/graph_surface.h"
#include "game/spr_font.h"
#include "game/ui/graphs_layout.h"
#include "game/ui/hud_style.h"
#include "game/world_queries.h"
#include "present/views/gang_art.h"
#include "present/views/gang_text.h"

namespace goc::game::ui::book {

using assets::Rgba;

void GraphsPage::layout(const PageSpace& ps, WidgetList& wl) const {
    // 0x440390 L250: fewer than two samples greys the Line icon (state 2) and kills its hit.
    std::size_t nsamp = 0;
    for (const auto& h : bx_.app.world.history())
        if (!h.gang_power.empty()) ++nsamp;
    for (int t = 0; t < 11; ++t) {
        if (t == 7 && nsamp < 2) continue;
        wl.add(kGraphIconId0 + t,
               page_widget(ps, graph_icon_x(t), kGraphIconY - 2, kGraphIconW,
                           kGraphIconH),
               [this, t] {
                   BookState& st = bx_.st;
                   if (t < 7)
                       st.graph_series = t;
                   else if (t < 9)
                       st.graph_bars = t == 8;
                   else
                       st.graph_all = t == 10;
                   bx_.cues.play(UiCue::Click);
               });
    }
}

// The body below is the spread's draw verbatim (the hover probe excepted:
// the icon under the pointer comes from the page's widget list); the
// preamble binds its names to this page's context.
void GraphsPage::draw(const BookPaint& p, float mx, float my) const {
    const core::World& world = bx_.app.world;
    BookState& clip = bx_.st;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const auto& mg_gs = bx_.app.assets.mg_gs;
    const auto& mg_gs1 = bx_.app.assets.mg_gs1;
    const auto put_hot = [&](const std::optional<assets::SpriteBank>& b0,
                             std::size_t fr, int x, int y) {
        p.put_hot(b0, fr, x, y);
    };
    const auto put_at = [&](const std::optional<assets::SpriteBank>& b0,
                            std::size_t fr, int wx, int wy, bool hot) {
        p.put_at(b0, fr, wx, wy, hot);
    };
    // Graphs (mode 12) — the AUTHORED full-spread page
    // (row 3; retail setMode(12,12)). GraphScreen1 fr0
    // = the framed parchment plot canvas + scroll header + four
    // gang legend plaques at (47,39); the ELEVEN authored icon
    // triples at (129+35i,385) pick the seven series (Overall Power, Assets,
    // Territory, Manpower, Gang Loyalty,
    // Crimes, Suspicion — tooltip rows 442..447) and Line / Bar
    // / Your Data / All Data (448..451); the plot draws INTO the
    // parchment with scale-aware strokes (never per-640-px
    // dots). Data: the last-8-weeks window (the retail 8x24-
    // dword ring).
    // 0x477E70, surface 0x43E730, legend 0x440390. The header is the
    // series' own caption at rec +38 (110,56 / 146,67), colour 21, left aligned; the
    // old capitals and "Week n" are not in the exe.
    static const char* kSeries[7] = {
        "Overall Power Rating", "Assets",       "Territory Controlled", "Manpower",
        "Gang Loyalty",         "Crimes",       "Suspicion"};
    const int si = std::clamp(clip.graph_series, 0, 6);
    p.put_hotB(mg_gs1, 0, ui::kBGraphPlate);
    p.textB(ui::B{110, 56, 146, 67}, kSeries[si], (*bx_.app.assets.pal)[21]);
    // The 11-icon control row: lit face on the active series /
    // view modes; hover names the icon (the authored tooltip
    // captions).
    {
        // The hovered icon = the widget under the draw-time
        // pointer in this pass's list (the click / cursor rects).
        std::size_t win_count = 0;
        for (const auto& h : world.history())
            if (!h.gang_power.empty()) ++win_count;
        WidgetList wl;
        layout(ps, wl);
        wl.hover(mx, my);
        for (int t = 0; t < 11; ++t) {
            const int ix = ui::graph_icon_x(t);
            const bool lit =
                t < 7 ? (si == t)
                      : (t == 7    ? !clip.graph_bars
                         : t == 8  ? clip.graph_bars
                         : t == 9  ? !clip.graph_all
                                   : clip.graph_all);
            const std::size_t fr_off = (t == 7 && win_count < 2) ? 2u : (lit ? 1u : 0u);
            // Authored 800 icon row (159+44i / view 472+44i
            // at y 481).
            if (ps.hi) {
                const int wx =
                    ps.ox +
                    static_cast<int>(
                        (t < 7 ? ui::kBGraphIcon0.x8 +
                                     ui::kGraphIconPitch8 * t
                               : ui::kBGraphView0.x8 +
                                     ui::kGraphIconPitch8 *
                                         (t - 7)) *
                        ps.s);
                const int wy =
                    ps.oy +
                    static_cast<int>(ui::kBGraphIcon0.y8 * ps.s);
                put_at(mg_gs,
                       ui::graph_icon_fr(t) + fr_off, wx,
                       wy, true);
            } else {
                put_hot(mg_gs,
                        ui::graph_icon_fr(t) + fr_off, ix,
                        ui::kGraphIconY);
            }
        }
    }
    // The sampled window: history entries carrying series data.
    const auto& hist = world.history();
    std::vector<const core::WeekStat*> win;
    for (const auto& s : hist)
        if (!s.gang_power.empty()) win.push_back(&s);
    if (win.size() > 8)
        win.erase(win.begin(),
                  win.begin() + static_cast<std::ptrdiff_t>(
                                    win.size() - 8));
    const std::size_t human = human_gang_slot(world);
    const auto sample = [&](const core::WeekStat& s,
                            std::size_t g) -> long long {
        if (g >= s.gang_power.size()) return 0;
        switch (si) {
            case 0: return s.gang_power[g];
            case 1: return s.gang_assets[g];
            case 2: return s.gang_territory[g];
            case 3: return s.gang_manpower[g];
            case 4: return s.gang_loyalty[g];
            case 5: return s.gang_crimes[g];
            default: return s.gang_suspicion[g];
        }
    };
    // The surface +58 (0x7A9DE2: (80,86) 480x266 / (100,107) 600x329) rendered by
    // 0x43E730 (graph_surface.cpp): the step-table scale, 21 y ticks, the rotated y-title,
    // bars / 3-px lines from the column edges, indices 0 clear and 1 for axes and text.
    const AppAssets& ga = bx_.app.assets;
    const int sx = ps.BX(ui::B{80, 86, 100, 107}), sy = ps.BY(ui::B{80, 86, 100, 107});
    const float sf = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
    const int sw = static_cast<int>((ps.hi ? 600.0f : 480.0f) * sf);
    const int sh = static_cast<int>((ps.hi ? 329.0f : 266.0f) * sf);
    if (ga.tip_font && ga.pal) {
        GraphInput gi;
        gi.series = si;
        gi.bars = clip.graph_bars;
        gi.all = clip.graph_all;
        gi.week = static_cast<int>(world.week());
        gi.count = static_cast<int>(win.size());
        gi.W = ps.hi ? 600 : 480;
        gi.H = ps.hi ? 329 : 266;
        gi.font = &*ga.tip_font;
        const auto ink_of = [&](std::size_t k) {
            return k < world.gangs().size() ? kGangInk[static_cast<std::size_t>(world.gangs()[k].colour_index & (kMaxGangs - 1))]
                                            : std::uint8_t{0};
        };
        gi.more = world.gang_slots().n - kGangs;
        for (std::size_t k = 0; k < world.gang_slots(); ++k) {
            const bool first = k < static_cast<std::size_t>(kGangs);
            (first ? gi.colour[k] : gi.more_colour[k - kGangs]) = ink_of(k);
            for (std::size_t i = 0; i < win.size(); ++i)
                (first ? gi.rows[k] : gi.more_rows[k - kGangs])[i] = static_cast<int>(sample(*win[i], k));
        }
        for (std::size_t i = 0; i < win.size(); ++i) gi.rows[4][i] = static_cast<int>(sample(*win[i], human));
        gi.colour[4] = ink_of(human);
        const GraphSurface surf = render_graph_surface(gi);
        // 0x477E70: the surface blitted 1:1 with index 0 clear (nearest over the page scale).
        for (int dy = 0; dy < sh; ++dy) {
            const int oy = sy + dy;
            if (oy < 0 || oy >= out.h) continue;
            const int srow = std::min(surf.h - 1, dy * surf.h / std::max(1, sh));
            for (int dx = 0; dx < sw; ++dx) {
                const int ox = sx + dx;
                if (ox < 0 || ox >= out.w) continue;
                const std::uint8_t idx = surf.px[static_cast<std::size_t>(srow) * static_cast<std::size_t>(surf.w) +
                                                 static_cast<std::size_t>(std::min(surf.w - 1, dx * surf.w / std::max(1, sw)))];
                if (idx) out.px[static_cast<std::size_t>(oy) * static_cast<std::size_t>(out.w) + static_cast<std::size_t>(ox)] = present::ink_colour(*ga.pal, idx);
            }
        }
    }
    const Rgba c21 = (*ga.pal)[21];
    // Legend (0x440390): the gang's name on its colour's plaque, every live gang.
    static constexpr ui::B kLegend[4] = {{60, 434, 74, 543}, {194, 434, 241, 543},
                                         {328, 434, 408, 543}, {461, 434, 575, 543}};
    if (!more_gangs(bx_)) {
        for (std::size_t g = 0; g < world.gangs().size(); ++g)
            if (world.gangs()[g].active)
                p.textB(kLegend[world.gangs()[g].colour_index & 3], world.gangs()[g].name, c21);
        return;
    }
    // More gangs than plates: each plate's lower half is the gang four colours on, and the names take the small font.
    static constexpr ui::B kPlate[4] = {{56, 429, 70, 538}, {191, 429, 238, 538}, {324, 429, 405, 538}, {458, 429, 571, 538}};
    const int w = static_cast<int>((ps.hi ? 160.0f : 127.0f) * ps.s), h = static_cast<int>((ps.hi ? 27.0f : 22.0f) * ps.s);
    std::array<WidgetRect, 4> lower{};
    for (std::size_t k = 0; k < 4; ++k) lower[k] = {ps.BX(kPlate[k]), ps.BY(kPlate[k]) + h / 2, w, h - h / 2};
    // The blue plate's lower half in each; a colour nobody has keeps its plate whole.
    std::array<std::vector<Rgba>, 4> whole;
    const auto each = [&](const WidgetRect& r, auto&& fn) {
        std::size_t n = 0;
        for (int y = r.y; y < r.y + r.h; ++y)
            for (int x = r.x; x < r.x + r.w; ++x, ++n)
                if (x >= 0 && y >= 0 && x < out.w && y < out.h)
                    fn(n, out.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(out.w) + static_cast<std::size_t>(x)]);
    };
    for (std::size_t k = 0; k < 4; ++k) {
        whole[k].resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h - h / 2));
        each(lower[k], [&](std::size_t n, Rgba& px) { whole[k][n] = px; });
    }
    second_gang_tabs(p, lower);
    std::array<bool, kMaxGangs> used{};
    for (const auto& g : world.gangs())
        if (g.active) used[static_cast<std::size_t>(g.colour_index & (kMaxGangs - 1))] = true;
    for (std::size_t k = 0; k < 4; ++k)
        if (!used[k + kGangs]) each(lower[k], [&](std::size_t n, Rgba& px) { px = whole[k][n]; });
    const SprFont* small = ga.tip_font ? &*ga.tip_font : ga.ui_font ? &*ga.ui_font : nullptr;
    for (std::size_t g = 0; g < world.gangs().size() && small; ++g) {
        if (!world.gangs()[g].active) continue;
        const int row = world.gangs()[g].colour_index & (kMaxGangs - 1);
        const std::size_t k = static_cast<std::size_t>(row % kGangs);
        const int lh = small->line_height(ps.ts), half = h / 2;
        small->draw(out, ps.BX(kLegend[k]), ps.BY(kPlate[k]) + (row < kGangs ? 0 : half) + (half - lh) / 2,
                    world.gangs()[g].name, c21, ps.ts);
    }
}

}  // namespace goc::game::ui::book
