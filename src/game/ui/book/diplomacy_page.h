// The diplomacy page (left page mode 14, the Diplomacy tab 703).
// Rebuilt from 0x4785D0 / 0x5ECBA0 (table +5140): the gang tabs 709-713
// over the boss's card, the five settings 100-104 (cmd 45), the three
// Snitch tabs 714-716 with their offer on the money clip (116 Accept;
// 117 Reject is drawn but has no handler in retail, so no widget), and Map / Gangsters 708 with the known names. The
// prisoner actions live on the gang page's Prisoners report.
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "game/spr_font.h"
#include "game/ui/book/book_page.h"

namespace goc::game::ui::book {

inline constexpr int kDiploStanceId0 = 100;     // + 0..4
inline constexpr int kDiploTabId0 = 709;        // + gang row
inline constexpr int kDiploSnitchTabId0 = 714;  // + 0..2
inline constexpr int kDiploListId = 708;
inline constexpr int kDiploAcceptId = 116;
inline constexpr int kDiploRowId0 = 0x2430;     // + name row

// 0x751230 on the book (tabs): the k-th unspent live city snitch fills tab k (state 0,
// table = entity index + 1); never writes a 2 and never clears an entry. Called at each session
// start (after the reset) and at each week's book build.
void snitch_fill_tabs(BookState& st, const core::World& w);
// A new management window's Diplomacy page: 0x74E8D0 (the player's own tab first), then the tab
// fill. At a new game, a load and each new week.
void diplomacy_begin(BookState& st, const core::World& w);
// 0x751370 on the selected snitch: the speech text, the summed price, the clip and the
// Accept state. `st.dip_snitch` must name a filled tab.
void snitch_text(BookState& st, const core::World& w, const AppAssets& a);
// 0x6A3910 over the seven text records: the speech wrapped at `width` (the record +954), at most
// seven rows, the rest "".
std::array<std::string, 7> snitch_lines(const std::function<int(const std::string&)>& measure,
                                        const std::string& text, int width);

class DiplomacyPage {
public:
    explicit DiplomacyPage(const BookContext& bx) : bx_(bx) {}

    // The rival blocks: active gangs other than the human one in slot
    // order, at most kDiploRivalRows (one 82-px block each from y 78).
    // The authored berths (3: the retail four-gang session's
    // rivals) — the capacity, no longer a fixed four-slot walk.
    static constexpr std::size_t kDiploRivalRows = 3;
    std::vector<std::size_t> rival_rows() const;
    // The prisoner rows: indices into the abductions table whose captor is
    // a human-gang member and whose captive lives, at most 4.
    std::vector<std::size_t> prisoner_rows() const;

    // The named people of a gang (Map / Gangsters rows).
    std::vector<std::size_t> known_people(std::size_t g) const;

    void layout(const PageSpace& ps, WidgetList& wl) const;
    void draw(const BookPaint& p, float mx = -1.0f, float my = -1.0f) const;
    void draw_cards(const BookPaint& p, float mx, float my) const;
    std::vector<std::size_t> card_rows() const;
    void pick_tab(int gang, bool unattached) const;   // 709-713 (0x5ECBA0)
    // The snitch's money clip, over the right page.
    void draw_right(const BookPaint& p) const;
    // The latched Accept (0x5E4500 case 0xE): a release over 116 buys; off it clears.
    void track(const PageSpace& ps, float mx, float my, bool lmb);
    void set_portrait(std::function<const assets::Sprite*(std::size_t)> f) {
        portrait_ = std::move(f);
    }

private:
    void layout_cards(const PageSpace& ps, WidgetList& wl) const;
    std::function<const assets::Sprite*(std::size_t)> portrait_;
    const BookContext& bx_;
};

}  // namespace goc::game::ui::book
