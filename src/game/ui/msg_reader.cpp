#include "game/ui/msg_reader.h"

#include <algorithm>
#include <cstdio>
#include <utility>

#include "core/sim/world.h"
#include "game/app.h"
#include "game/pixel_font.h"
#include "game/sim_commands.h"
#include "game/ui/chrome.h"
#include "game/ui/hud_style.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/tip_surface.h"
#include "game/spr_font.h"
#include "present/camera/camera.h"
#include "present/views/gang_text.h"
#include "present/views/iso_view.h"
#include "present/views/poi_icons.h"

namespace goc::game::ui {

using assets::Rgba;

// Hints of the lower halves of the gangs' buttons: numbers behind every row of Tooltips.dat.
constexpr int kMoreMuteTip = 10001;

int msg_category(std::uint8_t type) {
    if (type <= 2) return 0;
    if (type <= 7) return 1;
    if (type == 8) return 2;
    return 3;
}

// ---- the inbox ---------------------------------------------------------------

// 0x69C370: a list rebuilt without the current record falls back to its first.
void MsgReader::remove_at(std::size_t i) {
    const int ii = static_cast<int>(i);
    const bool was_cur = inbox.cur == ii;
    inbox.msgs.erase(inbox.msgs.begin() + static_cast<std::ptrdiff_t>(i));
    if (inbox.cur > ii) --inbox.cur;
    if (was_cur) {
        inbox.cur = -1;
        for (int k = 0; k < static_cast<int>(inbox.msgs.size()); ++k)
            if (shown(k)) { inbox.cur = k; break; }
    }
}

void MsgReader::weekly_purge() {
    // 0x482450 frees the records and clears the unread bytes, but the panel's display list is
    // not touched and 0x69B4B0 only rebuilds it when the shown category's unread byte
    // is set: an open reader keeps the list it had (capture run H2). A closed reader's list is
    // rebuilt by its opener (0x482770 -> 0x69BF60), so nothing is kept for it.
    inbox.disp_stale = false;
    inbox.disp.clear();
    inbox.disp_cur = -1;
    if (inbox.open) {
        for (int i = 0; i < static_cast<int>(inbox.msgs.size()); ++i) {
            if (!shown(i)) continue;
            if (i == inbox.cur) inbox.disp_cur = static_cast<int>(inbox.disp.size());
            inbox.disp.push_back(inbox.msgs[static_cast<std::size_t>(i)]);
        }
        inbox.disp_stale = true;
    }
    inbox.msgs.clear();
    inbox.cur = -1;
    for (bool& u : inbox.unread) u = false;
    inbox.mute_all = false;
}

void MsgReader::enqueue(std::uint8_t type, std::string title,
                        std::string body, int cc, int cr, bool quiet,
                        std::uint32_t feed_id, int pos_c, int pos_r, int sub_x,
                        int sub_y) {
    const int ncat = msg_category(type);
    // 0x481E20 sets the category's unread byte: for the shown category 0x69B4B0
    // rebuilds the panel's list from the live lists (the kept one of a purge ends).
    if (ncat == inbox.shown_cat) inbox.disp_stale = false;
    int in_cat = 0;
    for (const Msg& o : inbox.msgs)
        if (msg_category(o.type) == ncat) ++in_cat;
    if (in_cat >= 10) {
        for (std::size_t i = 0; i < inbox.msgs.size(); ++i)
            if (msg_category(inbox.msgs[i].type) == ncat) {
                if (inbox.msgs[i].feed_id != 0)
                    app_.cmd.erase_telegram(inbox.msgs[i].feed_id);
                remove_at(i);
                break;
            }
    }
    Msg m;
    m.id = inbox.next_id++;
    m.type = type;
    m.title = std::move(title);
    m.body = std::move(body);
    m.cell_c = cc;
    m.cell_r = cr;
    m.pos_c = pos_c;
    m.pos_r = pos_r;
    m.sub_x = sub_x;
    m.sub_y = sub_y;
    m.week = app_.world.week();
    m.feed_id = feed_id;
    inbox.msgs.push_back(std::move(m));
    const int cat = msg_category(type);
    inbox.unread[cat] = true;
    // +172[cat] = now + 5000 BEFORE the mute test (0x481C20):
    // a muted category still blinks. The recode inbox is the human one.
    inbox.deadline_ms[static_cast<std::size_t>(cat)] = inbox.clock_ms + 5000.0;
    if (!inbox.mute_all && !inbox.filter[cat]) {
        if (!quiet) cues_.play(UiCue::Message);
        // Message-arrival auto-slam (0x74E470 via 0x481C20): the
        // clock brakes to speed 1 so the player can react. Not in autoplay
        // soaks — they need the fast-forward held.
        // Between players only where they share the clock: there it takes back this player's
        // agreement to a faster one, as his own click would.
        if (!app_.cfg.autoplay && (!app_.world.multiplayer() || app_.cmd.shared_clock())) app_.cmd.set_speed({0});
    }
}

// The retail F5-F8 street keys (0x709380):
// plain = Inbox_OpenReaderOnCategory 0x482770(0..3); with Ctrl
// held = 0x482960 (the category's newest message position) ->
// centre the street view on it (vtable+116 mode 1).
// (moved verbatim from the frame driver.)
void MsgReader::street_keys(const ActionFrame& act,
                            const platform::InputFrame& in,
                            present::Camera& cam) {
    for (const ActionEvent& e : act.events()) {
        if (!(e.ctx & kCtxStreet)) continue;
        const int cat =
            static_cast<int>(e.action) -
            static_cast<int>(Action::ReaderCat0);
        if (cat < 0 || cat > 3) continue;
        if (in.ctrl) {
            int wx = 0, wy = 0;
            if (newest_point(cat, wx, wy)) centre(cam, wx, wy);
        } else {
            open_on_category(cat);
        }
    }
}

bool MsgReader::strip_rmb_centre(int hit, bool rmb_held, bool glide,
                                 present::Camera& cam) {
    if (!rmb_held || glide) {   // dword_9008B8 = 0
        rmb_latch_ = 0;
        return false;
    }
    if (rmb_latch_ != 0) return false;   // hover forced to the latch
    rmb_latch_ = hit;                    // L924: dword_9008B8 = this[37]
    if (hit < 408 || hit > 411) return false;
    int wx = 0, wy = 0;
    if (!newest_point(hit - 408, wx, wy)) return false;
    centre(cam, wx, wy);
    return true;
}

void MsgReader::centre(present::Camera& cam, int wx, int wy) const {
    if (centre_map_view && centre_map_view(wx, wy)) return;
    float vx = 0.0f, vy = 0.0f;
    RooftopWindow::world_to_focus(wx, wy, vx, vy);
    cam.set_focus(vx, vy);
}

void MsgReader::tick(double dt) {
    inbox.clock_ms += dt * 1000.0;
    if (inbox.clock_ms > inbox.blink_next_ms) {
        inbox.blink_on = !inbox.blink_on;
        inbox.blink_next_ms = inbox.clock_ms + 1000.0;
    }
}

int MsgReader::strip_face(int slot) const {
    if (slot == 4) return inbox.mute_all ? 61 : 53;
    if (slot < 0 || slot > 3) return -1;
    const auto i = static_cast<std::size_t>(slot);
    int fr = -1;
    if (inbox.filter[i]) fr = 57 + slot;                 // muted: red cross
    if (inbox.deadline_ms[i] > inbox.clock_ms && inbox.blink_on)
        fr = 49 + slot;                                  // the blink
    return fr;
}

bool MsgReader::shown(int i) const {
    return msg_category(inbox.msgs[static_cast<std::size_t>(i)].type) ==
           inbox.shown_cat;
}

const Msg* MsgReader::current_msg() const {
    if (inbox.disp_stale)
        return inbox.disp_cur >= 0 &&
                       inbox.disp_cur < static_cast<int>(inbox.disp.size())
                   ? &inbox.disp[static_cast<std::size_t>(inbox.disp_cur)]
                   : nullptr;
    const int n = static_cast<int>(inbox.msgs.size());
    return inbox.cur >= 0 && inbox.cur < n
               ? &inbox.msgs[static_cast<std::size_t>(inbox.cur)]
               : nullptr;
}

int MsgReader::shown_count() const {
    if (inbox.disp_stale) return static_cast<int>(inbox.disp.size());
    int n = 0;
    for (int i = 0; i < static_cast<int>(inbox.msgs.size()); ++i)
        if (shown(i)) ++n;
    return n;
}

int MsgReader::shown_pos() const {
    if (inbox.disp_stale) return current_msg() != nullptr ? inbox.disp_cur + 1 : 0;
    const int n = static_cast<int>(inbox.msgs.size());
    if (inbox.cur < 0 || inbox.cur >= n || !shown(inbox.cur)) return 0;
    int k = 0;
    for (int i = 0; i <= inbox.cur; ++i)
        if (shown(i)) ++k;
    return k;
}

void MsgReader::nav(int dir) {
    if (inbox.disp_stale) {   // the kept list: the same first / prev / next / last walk
        const int dn = static_cast<int>(inbox.disp.size());
        if (dn == 0) return;
        if (dir == -2) inbox.disp_cur = 0;
        else if (dir == 2) inbox.disp_cur = dn - 1;
        else if (inbox.disp_cur + dir >= 0 && inbox.disp_cur + dir < dn)
            inbox.disp_cur += dir;
        return;
    }
    const int n = static_cast<int>(inbox.msgs.size());
    if (n == 0) return;
    if (dir == -2 || dir == 2) {
        const int from = dir < 0 ? 0 : n - 1;
        const int step = dir < 0 ? 1 : -1;
        for (int i = from; i >= 0 && i < n; i += step)
            if (shown(i)) { inbox.cur = i; return; }
    } else {
        for (int i = inbox.cur + dir; i >= 0 && i < n; i += dir)
            if (shown(i)) { inbox.cur = i; return; }
    }
}

void MsgReader::open_on_category(int cat) {
    inbox.disp_stale = false;   // 0x69BF60 rebuilds the list (0x40613B)
    inbox.disp.clear();
    inbox.disp_cur = -1;
    inbox.open = true;
    inbox.shown_cat = cat;
    inbox.cur = -1;
    for (int i = static_cast<int>(inbox.msgs.size()) - 1; i >= 0; --i)
        if (msg_category(inbox.msgs[static_cast<std::size_t>(i)].type) == cat) {
            inbox.cur = i;
            inbox.unread[cat & 3] = false;   // category viewed
            return;
        }
}

int MsgReader::bar_state(int id) const {
    if (inbox.latch == id) return 1;
    const int k = shown_pos(), n = shown_count();
    switch (id - kRdNavId0) {
        case 0: case 1: return k <= 1 ? 2 : 0;
        case 2: case 3: return k == 0 || k >= n ? 2 : 0;
        case 4: {
            // 0x69C5A0 @0x69C6E0-@0x69C70E: eye enabled only if
            // rec+12 >= 0 && rec+14 >= 0 && city W >= rec+12 && H >= rec+14,
            // `<=` as in retail (x == W, one past the last cell, is allowed).
            if (k == 0) return 2;
            const Msg& m = *current_msg();
            if (m.cell_c < 0 || m.cell_r < 0) return 2;
            if (const auto* g = app_.world.grid())
                if (m.cell_c > static_cast<int>(g->fine_width()) ||
                    m.cell_r > static_cast<int>(g->fine_height()))
                    return 2;
            return 0;
        }   // (eye bounds, below)
        case 5: return k != 0 ? 0 : 2;
        default: return 2;
    }
}

bool MsgReader::newest_point(int cat, int& wx, int& wy) const {
    for (auto it = inbox.msgs.rbegin(); it != inbox.msgs.rend(); ++it) {
        if (msg_category(it->type) != cat) continue;
        return point_of(*it, wx, wy);   // 0x482960 reads the newest record, never an older one
    }
    return false;
}

bool MsgReader::point_of(const Msg& m, int& wx, int& wy) {
    if (m.pos_c >= 0) {
        wx = 96 * m.pos_c + m.sub_x;
        wy = 96 * m.pos_r + m.sub_y;
        return true;
    }
    if (m.cell_c < 0) return false;
    wx = 96 * m.cell_c + 48;
    wy = 96 * m.cell_r + 48;
    return true;
}

bool MsgReader::latest_anchor(int cat, int& cell_c, int& cell_r) const {
    for (auto it = inbox.msgs.rbegin(); it != inbox.msgs.rend(); ++it)
        if (msg_category(it->type) == cat && it->cell_c >= 0) {
            cell_c = it->cell_c;
            cell_r = it->cell_r;
            return true;
        }
    return false;
}

void MsgReader::follow_drag(bool lmb_down, float mouse_x, float mouse_y) {
    inbox.lmb = lmb_down;
    inbox.mx = mouse_x;
    inbox.my = mouse_y;
    if (!lmb_down && inbox.latch != 0) {
        // 0x69B4B0: the release fires the latched button only over itself.
        const int id = inbox.latch;
        inbox.latch = 0;
        const Widget* w = widgets_.at(mouse_x, mouse_y, static_cast<int>(inbox.x),
                                      static_cast<int>(inbox.y));
        if (inbox.open && w != nullptr && w->id == id && bar_state(id) != 2 &&
            w->on_click)
            w->on_click();
    }
    if (!inbox.dragging) return;
    if (!lmb_down) {
        inbox.dragging = false;
    } else {
        // A negative x means the window has never been positioned.
        inbox.x = static_cast<float>(std::max(0, static_cast<int>(mouse_x - inbox.drag_dx) & ~3));
        inbox.y = mouse_y - inbox.drag_dy;
    }
}

// ---- the reader window ---------------------------------------------------------

// The reader's tab codes, 0x6A31E0 0x6A29A0
// (x = the pen relative to the run's start, one run per drawn line):
//   0x09: advance (x & 15) == 15 ? 16 : 15 - (x & 15)  (next 16k + 15 stop)
//   0x01: a per-run counter c += 16; advance x < c ? c - x : 0
// Nothing is drawn for either. A glyph / space advances as SprFont does.
int reader_tab_advance(int x) { return (x & 15) == 15 ? 16 : 15 - (x & 15); }

static bool is_tab_code(unsigned char c) { return c == 0x01 || c == 0x09; }

// The line's design-px width (scale 1).
int reader_run_width1(const SprFont& f, const std::string& s) {
    int x = 0, c = 0;
    for (const unsigned char ch : s) {
        if (ch == 0x09) {
            x += reader_tab_advance(x);
        } else if (ch == 0x01) {
            c += 16;
            if (x < c) x = c;
        } else {
            x += f.text_width(std::string(1, static_cast<char>(ch)), 1);
        }
    }
    return x;
}

// Draw one run: text pieces between the codes at their pen positions.
static void draw_run(present::Framebuffer& out, const SprFont& f, int x0, int y,
              const std::string& s, assets::Rgba ink, float S) {
    int x = 0, c = 0;
    std::string piece;
    int piece_x = 0;
    const auto flush = [&]() {
        if (!piece.empty())
            f.draw(out, x0 + static_cast<int>(static_cast<float>(piece_x) * S + 0.5f), y,
                   piece, ink, S);
        piece.clear();
    };
    for (const unsigned char ch : s) {
        if (is_tab_code(ch)) {
            flush();
            if (ch == 0x09) {
                x += reader_tab_advance(x);
            } else {
                c += 16;
                if (x < c) x = c;
            }
            continue;
        }
        if (piece.empty()) piece_x = x;
        piece += static_cast<char>(ch);
        x += f.text_width(std::string(1, static_cast<char>(ch)), 1);
    }
    flush();
}

// Word wrap for the reader body (client px at the chrome scale).
// '\n' is a HARD break — the telegram body template is "From: %s\nLocation:
// %s\nMessage: %s" and the old space-only walk fused the field seams
// ("SommersLocation:", "AVE'Message:").
std::vector<std::string> MsgReader::wrap_to_width(const std::string& text_in,
                                                  int wpx, float ts,
                                                  std::vector<int>* inks) const {
    // ((b), word-wrap 0x6A3380 / glyph runs 0x6A29A0):
    // `0x02 c` sets the ink to pal c with zero advance; each emitted line
    // is drawn in ONE ink, the one current when the line is flushed (at a
    // newline, a wrap or the end). 0x01 / 0x09 (the 16-px tab stops)
    // are break characters like ' ' (0x6A3380 L54): the one at a wrap point is
    // dropped, an inner one stays in the line and advances it (run_width1).
    std::string text;
    std::vector<std::pair<std::size_t, int>> changes;   // plain pos -> ink
    for (std::size_t p = 0; p < text_in.size(); ++p) {
        const auto ch = static_cast<unsigned char>(text_in[p]);
        if (ch == 0x02 && p + 1 < text_in.size()) {
            changes.emplace_back(text.size(),
                                 static_cast<unsigned char>(text_in[p + 1]));
            ++p;
            continue;
        }
        text += text_in[p];
    }
    const auto ink_at = [&](std::size_t pos) {
        int ink = -1;
        for (const auto& c : changes)
            if (c.first <= pos) ink = c.second;
        return ink;
    };
    const auto& ui_font = app_.assets.ui_font;
    std::vector<std::string> lines;
    if (inks) inks->clear();
    const auto flush = [&](const std::string& ln, std::size_t pos) {
        lines.push_back(ln);
        if (inks) inks->push_back(ink_at(pos));
    };
    if (!ui_font) { flush(text, text.size()); return lines; }
    std::string cur;
    std::size_t i = 0;
    std::string seps;   // the tab codes between the last word and this one
    const auto fits = [&](const std::string& s) {
        return static_cast<int>(static_cast<float>(reader_run_width1(*ui_font, s)) * ts + 0.5f) <= wpx;
    };
    while (i < text.size()) {
        const std::size_t j = text.find_first_of(std::string(" \n\x01\x09", 4), i);
        const std::size_t k = j == std::string::npos ? text.size() : j;
        const std::string word = text.substr(i, k - i);
        if (!word.empty()) {
            // Inner separators: a run carrying a tab code stays verbatim, plain
            // spaces stay the single joining space (owns that change).
            const std::string join = seps.empty() ? std::string(" ") : seps;
            if (!cur.empty() && !fits(cur + join + word)) {
                flush(cur, i);   // the break character at the wrap is dropped
                cur = word;
            } else {
                cur = cur.empty() ? word : cur + join + word;
            }
            seps.clear();
        }
        if (k < text.size() && is_tab_code(static_cast<unsigned char>(text[k])))
            seps += text[k];
        if (k < text.size() && text[k] == '\n') {
            flush(cur, k);   // hard break (keep blank lines)
            cur.clear();
            seps.clear();
        }
        i = k + 1;
    }
    if (!cur.empty()) flush(cur, text.size());
    return lines;
}

// The reader's ONE control list for the frame, in paint order: the
// strip (category mutes 100-103, generation mutes 104-109), the bar 408-413.
// Every action reads the inbox live; 412 moves this frame's street camera.
void MsgReader::layout(const FrameContext& fc) {
    const int S = fc.wnd_scale;
    const int bh = inbox.body_h;
    present::Camera* cam = &fc.cam;
    widgets_.clear();
    for (int c = 0; c < 4; ++c)
        widgets_.add(kRdFilterId0 + c,
                     reader_control_rect(kRdFilterId0 + c, S, bh), [this, c] {
                         inbox.filter[c] = !inbox.filter[c];
                         cues_.play(UiCue::Click);
                     });
    // The generation mutes write the sim-side build gates
    // (inbox+146..151).
    const int more = app_.world.gang_slots().n - kGangs;
    for (int c = 0; c < 6; ++c) {
        WidgetRect r = reader_control_rect(kRdGenMuteId0 + c, S, bh);
        const auto add = [this](int id, const WidgetRect& at, int slot) {
            widgets_.add(id, at, [this, slot] {
                app_.cmd.toggle_gen_mute({static_cast<std::uint32_t>(slot)});
                cues_.play(UiCue::Click);
            });
        };
        if (c < kGangs && c < more) {
            r.h /= 2;
            add(kRdMoreMuteId0 + c, {r.x, r.y + r.h, r.w, r.h}, core::TelegramFeed::mute_slot(kGangs + c));
        }
        add(kRdGenMuteId0 + c, r, c);
    }
    // The bar: a press latches (click), the release fires (follow_drag).
    for (int i = 0; i < 6; ++i)
        widgets_.add(
            kRdNavId0 + i, reader_control_rect(kRdNavId0 + i, S, bh),
            [this, i, cam] {
                const int n = static_cast<int>(inbox.msgs.size());
                const Msg* shown_m = current_msg();
                switch (i) {
                    case 0: nav(-2); break;
                    case 1: nav(-1); break;
                    case 2: nav(1); break;
                    case 3: nav(2); break;
                    case 4: {   // view event: the view that is up goes to the record's Pos6
                        int wx = 0, wy = 0;
                        if (shown_m != nullptr && point_of(*shown_m, wx, wy)) centre(*cam, wx, wy);
                        break;
                    }
                    case 5: {   // clear message (0x69CB20): next, else prev
                        // 0x69CB20 -> 0x482D00 searches the live lists for the id: a record
                        // the purge freed is not found (no unread byte, no rebuild), so the
                        // kept list stays as it is.
                        if (!inbox.disp_stale && inbox.cur >= 0 && inbox.cur < n) {
                            // The feed's live list loses it too (a
                            // later duplicate is no longer suppressed by it).
                            const int at = inbox.cur;
                            const std::uint32_t fid =
                                inbox.msgs[static_cast<std::size_t>(at)].feed_id;
                            if (fid != 0) app_.cmd.erase_telegram(fid);
                            int to = -1;
                            for (int k = at + 1; k < n && to < 0; ++k)
                                if (shown(k)) to = k - 1;
                            for (int k = at - 1; k >= 0 && to < 0; --k)
                                if (shown(k)) to = k;
                            inbox.msgs.erase(inbox.msgs.begin() + at);
                            inbox.cur = to;
                        }
                        break;
                    }
                    default: break;
                }
            });
}

void MsgReader::draw(FrameContext& fc) {
    if (!inbox.open) return;
    present::Framebuffer& out = fc.fb;
    const int S = fc.wnd_scale;
    const auto& ui_font = app_.assets.ui_font;
    const auto& pal = app_.assets.pal;
    // The shown record: a list that lost it falls back to its first (0x69C370).
    const int total = static_cast<int>(inbox.msgs.size());
    if (!inbox.disp_stale &&
        (inbox.cur >= total || (inbox.cur >= 0 && !shown(inbox.cur))))
        inbox.cur = -1;
    if (inbox.disp_stale ? inbox.disp_cur < 0 : inbox.cur < 0) nav(-2);
    Msg* m = const_cast<Msg*>(current_msg());
    // 0x69C5A0: the body follows the wrapped text: grown to fit, and a body
    // above the first layout's height shrinks to it (no lower clamp). The
    // measure 0x6A36C0 counts the line after the template's closing '\n'
    // (0x481000: "%s: %s\n%s: %s\n%s: %s\n"; the recode's bodies omit it).
    std::vector<int> inks;
    std::vector<std::string> body_lines;
    const int lh = ui_font ? ui_font->line_height(S) : 0;
    if (m != nullptr) {
        m->read = true;
        inbox.unread[msg_category(m->type)] = false;   // category viewed
        if (ui_font) {
            body_lines = wrap_to_width(m->body, kRdW * S,
                                       static_cast<float>(S), &inks);
            const int want = (static_cast<int>(body_lines.size()) + 1) * lh / S;
            if (want > inbox.body_h ||
                (want < inbox.body_h && kRdBodyH0 < inbox.body_h))
                inbox.body_h = want;
        }
    }
    const int bh = inbox.body_h;
    const int ch = reader_client_h(bh);
    if (inbox.x < 0) {   // the first placement, (screenW-300, 70)
        inbox.x = static_cast<float>(out.w - kRdBaseX * S);
        inbox.y = static_cast<float>(kRdBaseY);
    }
    inbox.x = std::clamp(
        inbox.x, 0.0f,
        std::max(0.0f, static_cast<float>(out.w - (kRdW + 8) * S)));
    inbox.y = std::clamp(
        inbox.y, 0.0f, std::max(0.0f, static_cast<float>(out.h - outer_h(S))));
    const int x = static_cast<int>(inbox.x), y = static_cast<int>(inbox.y);
    // The chrome; the title is the record's (its category's, 0x47FE00),
    // centred, ink pal 3 (0x69C5A0 -> 0x7389C0(title, 3, 0)), blank without one.
    draw_chrome_window(out, app_.assets, S, x, y, kRdW, ch, "");
    const assets::Rgba ink3 = pal ? (*pal)[3] : assets::Rgba{235, 225, 200, 255};
    if (m != nullptr)
        draw_chrome_title_centred(out, app_.assets, S, x, y, kRdW,
                                  kMsgCatTitles[msg_category(m->type)], ink3);
    const int cx0 = x + 4 * S;
    const int sy0 = y + 21 * S;                 // the strip
    const int by0 = sy0 + kRdStripH * S;        // the body
    const int y0 = by0 + bh * S;                // the bar
    const auto put = [&](const assets::Sprite& sp, int px, int py) {
        if (sp.w > 0)
            draw_sprite_scaled(out, sp, px + sp.hotspot_x * S,
                               py + sp.hotspot_y * S, sp.w * S, sp.h * S);
    };
    // The strip (0x736FA0: WindowIcons fr 81 = style 82 - 1). 0x69B070: fr
    // 49+c lights an unmuted category (via 0x737990 style 82), fr 82+c marks
    // a muted gang / police / FBI slot. Held on a category, 0x736FA0's case
    // 82 draws its lit face.
    if (const auto& wi = app_.assets.winicons_bank; wi && wi->size() > 87) {
        // The art runs past slot 9; 0x736FA0's rect clips it at the client.
        draw_sprite_clipped(out, (*wi)[81], cx0, sy0, S, cx0 + kRdW * S);
        for (int c = 0; c < 4; ++c)
            if (!inbox.filter[c])
                put((*wi)[static_cast<std::size_t>(49 + c)],
                    cx0 + 24 * c * S, sy0);
        const auto& gm = app_.world.telegram_feed().gen_mute();
        for (int c = 0; c < 6; ++c)
            if (gm[static_cast<std::size_t>(c)])
                put((*wi)[static_cast<std::size_t>(82 + c)],
                    cx0 + 24 * (4 + c) * S, sy0);
        // The lower halves of the gangs' buttons in a game with more than four.
        for (int c = 0; c < kGangs && c < app_.world.gang_slots().n - kGangs; ++c) {
            const bool off = gm[static_cast<std::size_t>(core::TelegramFeed::mute_slot(kGangs + c))];
            const auto fr = static_cast<std::size_t>(present::poi::gang_filter(kGangs + c, off));
            if (fr >= wi->size()) continue;
            assets::Sprite half = (*wi)[fr];
            const int top = half.h / 2;
            half.pixels.erase(half.pixels.begin(), half.pixels.begin() + static_cast<std::ptrdiff_t>(top) * half.w);
            half.h = static_cast<decltype(half.h)>(half.h - top);
            draw_sprite_scaled(out, half, cx0 + 24 * (4 + c) * S, sy0 + top * S, half.w * S, half.h * S);
        }
        if (inbox.lmb && widgets_.size() > 0) {
            const Widget* w = widgets_.at(inbox.mx, inbox.my, x, y);
            if (w != nullptr && w->id >= kRdFilterId0 && w->id < kRdGenMuteId0)
                put((*wi)[static_cast<std::size_t>(49 + w->id - kRdFilterId0)],
                    cx0 + 24 * (w->id - kRdFilterId0) * S, sy0);
        }
    }
    // The body: pal 251 (0x69AB90), the text from its top-left, ink pal 0
    // (0x69C5A0: margins 0 / w, cursor (0,0), 0x6A3380(text, 0, 0)).
    fill_rect(out, cx0, by0, kRdW * S, bh * S, pal ? (*pal)[251] : kCream);
    if (ui_font) {
        const assets::Rgba ink0 = pal ? (*pal)[0] : assets::Rgba{10, 10, 10, 255};
        int ty = by0;
        for (std::size_t li = 0; li < body_lines.size(); ++li) {
            // A line flushed under a 0x02 escape draws in that
            // palette ink (the seen person's gang colour / pal 1).
            const int pi = li < inks.size() ? inks[li] : -1;
            assets::Rgba lnk =
                pi >= 0 && pal ? present::ink_colour(*pal, static_cast<std::uint8_t>(pi)) : ink0;
            lnk.a = 255;   // Palette zero is black ink here, even though it keys out sprites.
            draw_run(out, *ui_font, cx0, ty, body_lines[li], lnk,
                     static_cast<float>(S));
            ty += lh;
        }
    }
    // The bar (0x69B070): the pal-102 filler with the counter
    // between the plates, fr1 nav plate, fr0 eye + bin plate, then each
    // button's pressed / disabled overlay.
    const int fill_w = kRdW - 48 - 96;
    if (pal) fill_rect(out, cx0 + 96 * S, y0, fill_w * S, kRdBarH * S, (*pal)[102]);
    if (ui_font) {
        // 0x69C450: "%d / %d", centred on the filler, ink pal 3.
        char num[32];
        std::snprintf(num, sizeof(num), "%d / %d", shown_pos(), shown_count());
        ui_font->draw(out,
                      cx0 + 96 * S + (fill_w * S - ui_font->text_width(num, S)) / 2,
                      y0 + (kRdBarH * S - lh) / 2, num, ink3,
                      static_cast<float>(S));
    }
    if (const auto& mb = app_.assets.msg_buttons; mb && mb->size() > 13) {
        put((*mb)[1], cx0, y0);
        put((*mb)[0], cx0 + (kRdW - 48) * S, y0);
        struct Over { int pressed, disabled, rx; };
        static constexpr Over kOver[6] = {
            {4, 10, 0}, {5, 11, 24}, {6, 12, 48}, {7, 13, 72},
            {2, 8, kRdW - 48}, {3, 9, kRdW - 24}};
        for (int i = 0; i < 6; ++i) {
            const int st = bar_state(kRdNavId0 + i);
            const Over& o = kOver[i];
            if (st != 0)
                put((*mb)[static_cast<std::size_t>(st == 2 ? o.disabled
                                                           : o.pressed)],
                    cx0 + o.rx * S, y0);
        }
    }
    // A re-laid body moves the bar: this frame's list follows it.
    layout(fc);
}

// The reader window is movable: its title shows the move arrows (402 -> 11).
// ---- hover captions (0x69BC30 / 0x7368C0 / 0x735820) -----------

int MsgReader::hover_hit_code(int S, float mx, float my) const {
    if (!inbox.open || inbox.x < 0) return 0;
    const float ow = static_cast<float>((kRdW + 8) * S);
    const float oh = static_cast<float>(outer_h(S));
    if (!point_in_rect(mx, my, inbox.x, inbox.y, ow, oh)) return 0;
    const float cx = mx - (inbox.x + static_cast<float>(4 * S));
    const float cy = my - (inbox.y + static_cast<float>(21 * S));
    if (cx < 0 || cx >= static_cast<float>(kRdW * S) || cy < 0) return 1;
    if (cy < static_cast<float>(kRdStripH * S)) {
        const int n = static_cast<int>(cx / static_cast<float>(24 * S));
        return kRdFilterId0 + std::min(n, 9);
    }
    return 9;
}

int MsgReader::hover_code(int S, float mx, float my, const HoverIn& in,
                          TipReq& req) const {
    req = {};
    const int code = hover_hit_code(S, mx, my);
    const int ix = static_cast<int>(inbox.x), iy = static_cast<int>(inbox.y);
    if (code >= kRdFilterId0 && code < kRdFilterId0 + 10) {
        if (!in.glide) {
            const int n = code - kRdFilterId0;
            req.row = prev_code_ > 103 ? code + 436 : code - 11;
            const int gang = code - kRdGenMuteId0;
            if (gang >= 0 && gang < kGangs && gang < app_.world.gang_slots().n - kGangs &&
                my >= inbox.y + static_cast<float>((21 + kRdStripH / 2) * S))
                req.row = kMoreMuteTip + gang;
            req.ax = ix + 4 * S + 24 * n * S;
            req.ay = iy + (21 + kRdStripH + 15) * S;
        }
        return code;
    }
    if (code == 9 && was_hovered_) {
        const int cx0 = ix + 4 * S;
        const int by = iy + (21 + kRdStripH) * S + inbox.body_h * S;
        const int dy = static_cast<int>(my) - by;
        if (dy >= 0 && dy < kRdBarH * S) {
            const int dx = (static_cast<int>(mx) - cx0) / S;   // design px
            const int w = kRdW;
            int id = 0, bx = 0;
            if (dx < 96) {
                // 408..411 at 0 / 24 / 48 / 72: rows 71 / 73 / 74 / 72, and
                // 410 anchors at 409's x (@0x69BD5E).
                static const int kRows[4] = {71, 73, 74, 72};
                const int i = std::clamp(dx / 24, 0, 3);
                id = kRdNavId0 + i;
                req.row = kRows[i];
                bx = (i == 2 ? 1 : i) * 24;
            } else if (dx >= w - 48 && dx < w) {
                const int i = dx >= w - 24 ? 5 : 4;
                id = kRdNavId0 + i;
                req.row = i == 4 ? 75 : 76;
                bx = w - 48 + 24 * (i - 4);
            }
            if (id != 0) {
                req.ax = cx0 + bx * S;
                req.ay = by + (kRdBarH + 15) * S;
            }
        }
    }
    return code;
}

void MsgReader::hover_frame(int S, float mx, float my, bool topmost,
                            const HoverIn& in, std::uint32_t now_ms) {
    // 0x62D850 L120: the request resets to id 0 every frame.
    TipReq req;
    if (topmost) hover_code(S, mx, my, in, req);
    tip_.update(now_ms, req.row, req.ax, req.ay);  // L139
    was_hovered_ = topmost;
    // 0x7368C0 (inside 0x69B4B0): this[37] = this[53] = the code.
    if (in.help_armed) {
        prev_code_ = 0;
    } else if (!in.lmb_held) {
        prev_code_ = hover_hit_code(S, mx, my);
    }
}

void MsgReader::draw_tip(FrameContext& fc) const {
    if (tip_.shown == 0) return;
    static const std::vector<std::string> kMore{"Filter Purple gang messages", "Filter Teal gang messages",
                                                "Filter Black gang messages", "Filter Yellow gang messages"};
    const bool more = tip_.shown >= kMoreMuteTip;
    const auto& tips = more ? kMore : app_.assets.tooltips;
    const std::size_t ti = static_cast<std::size_t>(tip_.shown - (more ? kMoreMuteTip : 1));
    if (ti >= tips.size() || tips[ti].empty() || !app_.assets.pal) return;
    const SprFont* tf = app_.assets.tip_font    ? &*app_.assets.tip_font
                        : app_.assets.ui_font   ? &*app_.assets.ui_font
                                                : nullptr;
    if (tf == nullptr) return;
    draw_tip_surface(fc.fb, *tf, *app_.assets.pal, tip_.ax, tip_.ay, tips[ti],
                     static_cast<float>(fc.wnd_scale));
}

int MsgReader::hit(const FrameContext& fc, float x, float y) const {
    if (!inbox.open || inbox.x < 0) return -1;
    const int S = fc.wnd_scale;
    const float ow = static_cast<float>((kRdW + 8) * S);
    const float oh = static_cast<float>(outer_h(S));
    if (!point_in_rect(x, y, inbox.x, inbox.y, ow, oh)) return -1;
    const int h0 = chrome_hit(S, static_cast<int>(inbox.x),
                              static_cast<int>(inbox.y), x, y);
    int want = h0 == 402 ? 11 : h0 == 400 ? 8 : 10;
    // The hover pass over the frame's control list — the strip and
    // bar widgets show the arrow.
    if (want == 10 && widgets_.hover(x, y, static_cast<int>(inbox.x),
                                     static_cast<int>(inbox.y)))
        want = 8;
    return want;
}

// GAPBOOK: the reader's vt+0x78 0x69BE50 over its zones - 100 -> 89,
// 101..103 -> 90..92, 104..109 -> 540..545, 408 -> 93, 409 -> 95, 410 -> 96, 411 -> 94, 412 -> 97,
// 413 -> 98, the title 402 and the client 9 -> 533, a disabled button (zone 11) -> 523; the close
// box 400 has none.
int MsgReader::help_id_at(const FrameContext& fc, float x, float y) const {
    if (!inbox.open || inbox.x < 0) return 0;
    const int S = fc.wnd_scale;
    const int h0 = chrome_hit(S, static_cast<int>(inbox.x), static_cast<int>(inbox.y), x, y);
    if (h0 == 400) return 0;
    if (h0 == 402) return 533;
    const Widget* w = widgets_.at(x, y, static_cast<int>(inbox.x), static_cast<int>(inbox.y));
    if (!w) return 533;
    const int id = w->id;
    if (is_bar_button(id) && bar_state(id) == 2) return 523;
    if (id == 100) return 89;
    if (id >= 101 && id <= 103) return 89 + (id - 100);
    if (id >= 104 && id <= 109) return 540 + (id - 104);
    if (id >= kRdMoreMuteId0 && id < kRdMoreMuteId0 + kGangs) return 540 + (id - kRdMoreMuteId0);
    switch (id) {
        case 408: return 93;
        case 409: return 95;
        case 410: return 96;
        case 411: return 94;
        case 412: return 97;
        case 413: return 98;
        default: return 533;
    }
}

bool MsgReader::click(FrameContext& fc, float x, float y) {
    if (!inbox.open || inbox.x < 0) return false;   // placed by the first draw
    const int S = fc.wnd_scale;
    const float ow = static_cast<float>((kRdW + 8) * S);
    const float oh = static_cast<float>(outer_h(S));
    if (!point_in_rect(x, y, inbox.x, inbox.y, ow, oh)) return false;
    const int hit0 = chrome_hit(S, static_cast<int>(inbox.x),
                                static_cast<int>(inbox.y), x, y);
    if (hit0 == 400) {           // close box
        inbox.open = false;
        cues_.play(UiCue::Click);
    } else if (hit0 == 402) {    // title drag
        inbox.dragging = true;
        inbox.drag_dx = x - inbox.x;
        inbox.drag_dy = y - inbox.y;
    } else {
        // The frame's control list routes the press. 0x69B4B0: the
        // strip acts on the press; a bar button latches unless disabled and
        // fires on the release (follow_drag).
        const Widget* w = widgets_.at(x, y, static_cast<int>(inbox.x),
                                      static_cast<int>(inbox.y));
        if (w != nullptr && is_bar_button(w->id)) {
            if (bar_state(w->id) != 2) {
                inbox.latch = w->id;
                cues_.play(UiCue::Click);
            }
        } else if (w != nullptr && w->on_click) {
            w->on_click();
        }
    }
    return true;   // the window body swallows the press
}

}  // namespace goc::game::ui
