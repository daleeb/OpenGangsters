#include "core/sim/command_tabs.h"
#include "game/ui/legend_windows.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <numeric>

#include "core/sim/world.h"
#include "game/playing_tables.h"
#include "game/spr_font.h"
#include "game/pixel_font.h"
#include "game/ui/chrome.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"

namespace goc::game::ui {

namespace {
const std::string kCountSeparator(10, '\x01');
constexpr int kStyle8H = 23;                    // the strip band (0x407A72)
constexpr int kStyle8Fr = 72;                   // All / Owned / Protected

bool name_less(const std::string& a, const std::string& b) {
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const int ca = std::tolower(static_cast<unsigned char>(a[i]));
        const int cb = std::tolower(static_cast<unsigned char>(b[i]));
        if (ca != cb) return ca < cb;
    }
    return a.size() < b.size();
}
}  // namespace

void ScrollList::place(int screen_h) {
    const int n = static_cast<int>(rows.size());
    if (combo) {
        // 0x6FEE40 / 0x6FE910: visible = min(this[96], count); the rows are cut at the screen bottom
        // (at least one); the scroll bar is sticky (this[88]).
        visible = std::min(std::max(1, max_rows), std::max(1, n));
        if (row_h > 0 && y + pad + visible * row_h > screen_h)
            visible = std::clamp((screen_h - 2 * pad - y) / row_h, 1, visible);
        scrolls = true;
        first = std::clamp(first, 0, std::max(0, n - visible));
        return;
    }
    visible = n;
    scrolls = false;
    if (row_h > 0 && y + n * row_h > screen_h) {
        visible = std::max(1, (screen_h - y) / row_h);
        scrolls = visible < n;
    }
    first = std::clamp(first, 0, std::max(0, n - visible));
}

void ScrollList::thumb(int& track_h, int& thumb_y, int& thumb_h) const {
    const int n = static_cast<int>(rows.size());
    track_h = std::max(0, height() - 2 * arrow_h);
    const int scale = n ? (track_h * 256) / n : 0;
    thumb_h = (visible * scale) >> 8;
    thumb_y = (first * scale) >> 8;
    if (visible + first == n) thumb_y = track_h - thumb_h;
}

int ScrollList::hit_id(int px, int py) const {
    // 0x6FEAE0: only a scrolling list has ids, and only in the bar column (x >= this[84], the text width).
    if (!scrolls) return 9;
    const int mx = px - x - pad, my = py - y - pad;
    if (mx < w - arrow_w) return 9;
    if (my < arrow_h) return 403;
    if (height() - arrow_h < my) return 404;
    int track = 0, ty = 0, th = 0;
    thumb(track, ty, th);
    if (my < ty + arrow_h) return 405;
    if (ty + arrow_h + th < my) return 406;
    return 407;
}

void ScrollList::select(int i) {
    // 0x6FF110: this[82] = i, this[90] = i clamped to count - visible (no lower clamp in retail; the
    // selected row is never negative here).
    const int n = static_cast<int>(rows.size());
    sel = i;
    first = std::max(0, std::min(i, n - visible));
}

bool ScrollList::press(int px, int py) {
    const int h = height();
    if (px < x || py < y || py >= y + h + 2 * pad || px >= x + w + 2 * pad) return false;
    const int n = static_cast<int>(rows.size());
    if (combo && !open) {
        // 0x6FF460: the closed drop-down opens, its view at the selected row.
        open = true;
        first = std::max(0, std::min(sel, n - visible));
        return true;
    }
    const int id = hit_id(px, py);
    if (id == 9) {
        // the pressed row, then the closed height (this[23] = this[75]).
        const int r = first + (py - y - pad) / std::max(1, row_h);
        if (r >= 0 && r < n) sel = r;
        if (combo) {
            open = false;
            first = std::max(0, std::min(sel, n - visible));
        }
        return true;
    }
    // the edge branch of each id.
    const int last_top = std::max(0, n - visible);
    int track = 0, ty = 0, th = 0;
    switch (id) {
        case 403: first = std::max(0, first - 1); break;
        case 404:
            if (n - visible > first) ++first;
            break;
        case 405: first = std::max(0, first - visible); break;
        case 406: first = std::max(0, std::min(first + visible, last_top)); break;
        case 407:
            thumb(track, ty, th);
            dragging = true;
            drag_y0 = py;
            drag_thumb0 = ty;
            break;
        default: break;
    }
    pressed = id;
    return true;
}

void ScrollList::held(bool lmb_down, int py) {
    if (!lmb_down) {
        // the button up clears the held id and the drag.
        pressed = 0;
        dragging = false;
        return;
    }
    if (!dragging || pressed != 407) return;
    // first = ((mouse + thumb start - mouse start) << 8) / ((track << 8) / count), clamped.
    const int n = static_cast<int>(rows.size());
    const int track = std::max(0, height() - 2 * arrow_h);
    const int scale = n ? (track * 256) / n : 0;
    if (scale <= 0) return;
    const int v = ((py + drag_thumb0 - drag_y0) * 256) / scale;
    first = std::clamp(v, 0, std::max(0, n - visible));
}

void ScrollList::hover_at(int px, int py) {
    // the row under the pointer, at most the last visible one.
    if (!combo || !open || px < x || py < y || py >= y + height() + 2 * pad) {
        hover = -1;
        return;
    }
    hover = std::min((py - y - pad) / std::max(1, row_h), visible - 1);
    if (hover < 0) hover = -1;
}

void ScrollList::close() {
    // the closed height, the view back at the selection.
    if (!combo || !open) return;
    open = false;
    const int n = static_cast<int>(rows.size());
    first = std::max(0, std::min(sel, n - visible));
}

int legend_prefix_search(std::string text, const std::vector<std::string>& names, bool any_case) {
    // 0x544350: the trailing spaces go, down to index 1.
    for (std::size_t i = text.empty() ? 0 : text.size() - 1; i > 0; --i) {
        if (text[i] != ' ') break;
        text.erase(i);
    }
    if (text.empty() || names.empty()) return -1;
    const std::size_t len = text.size();
    const auto cmp = [&](int i) {
        const std::string& n = names[static_cast<std::size_t>(i)];
        if (!any_case) return std::strncmp(text.c_str(), n.c_str(), len);
        const std::string head = n.substr(0, len);
        return name_less(text, head) ? -1 : name_less(head, text) ? 1 : 0;
    };
    int lo = 0, hi = static_cast<int>(names.size()) - 1, mid = 0;
    for (;;) {
        mid = lo + ((hi - lo) >> 1);
        const int c = cmp(mid);
        if (c < 0) hi = mid - 1;
        else if (c > 0) lo = mid + 1;
        else break;
        if (lo > hi) return -1;
    }
    // The walk back: result = the lowest consecutive match that is at least 1 (entry 0 is not tested).
    int res = mid;
    for (;;) {
        res = mid--;
        if (mid < (any_case ? 0 : 1)) break;
        if (cmp(mid) != 0) break;
    }
    return res;
}

bool legend_strip_step(LegendStrip& s, int run, int prot) {
    bool recount = false;
    legend_strip_run(s, run, prot, [&](bool) { recount = true; });
    return recount;
}

void KindWin::set_rows(const std::vector<int>& rec, const std::vector<std::string>& rec_names,
                       const std::vector<int>& counts_by_record, const std::string* retain, int row_h,
                       int arrow_w, int arrow_h, int screen_h,
                       const std::function<int(const std::string&)>& measure) {
    kinds = rec;
    names = rec_names;
    counts = counts_by_record;
    std::vector<std::string>& rows = list.rows;
    rows.clear();
    if (rec.empty()) {
        rows.push_back("--------NONE--------");   // 0x544000: aNone (0x79D290) when the count is 0
    } else {
        for (std::size_t i = 0; i < rec.size(); ++i) {
            const std::size_t r = static_cast<std::size_t>(rec[i]);
            const int c = r < counts_by_record.size() ? counts_by_record[r] : 0;
            // aS_62 (0x79D2A8): the name, ten 0x01 (tab stops), the count.
            rows.push_back(names[i] + kCountSeparator + std::to_string(c));
        }
    }
    list.combo = true;
    list.pad = 3;                // 0x6FFAA0: config word 1
    list.max_rows = 6;           // config word 5
    list.row_h = row_h;
    list.arrow_w = arrow_w;
    list.arrow_h = arrow_h;
    int wide = 0;
    // 0x01 is a field separator here, not a printable sprite. Reserve
    // enough space even when the widest name and count are on different rows.
    int count_w = 0;
    for (const auto& row : rows) {
        const auto tab = row.rfind(kCountSeparator);
        wide = std::max(wide, measure(row.substr(0, tab)));
        if (tab != std::string::npos) count_w = std::max(count_w, measure(row.substr(tab + kCountSeparator.size())));
    }
    if (count_w) wide += 8 + count_w;
    list.first = 0;
    list.hover = -1;
    list.pressed = 0;
    list.dragging = false;
    list.open = false;           // 0x6FEE40: this[23] = one row
    list.place(screen_h);
    list.w = wide + 4 + arrow_w;   // 0x6FEBD0: this[84] = widest + 4, this[83] = + the arrow
    list.select(0);              // 0x544000's last call, 0x6FF110(0)
    if (retain && !retain->empty()) {
        const int idx = legend_prefix_search(*retain, names, any_case);   // 0x408193 = 0x544350
        if (idx >= 0) list.select(idx);
    }
}

void KindWin::search() {
    const int idx = legend_prefix_search(box, names, any_case);
    if (idx >= 0) list.select(idx);
}

void LegendWindows::build_kind_list(const data::EconomicsTable& t,
                                    std::vector<std::string>& names,
                                    std::vector<int>& kinds) {
    const core::BusinessRows br = core::BusinessRows::of(t);
    std::vector<int> all;
    for (int i = 0; i < br.legal + 15; ++i)
        if (!br.name_of(t, i).empty()) all.push_back(i);
    std::stable_sort(all.begin(), all.end(), [&](int a, int b) {
        return name_less(br.name_of(t, a), br.name_of(t, b));
    });
    names.clear();
    kinds = all;
    for (int k : all) names.push_back(br.name_of(t, k));
}

int LegendWindows::row_height() const {
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    return (f ? f->line_height() : 9) + 2;   // 0x6FEE40: sub_406730() + 2 (the font's line height)
}

int LegendWindows::measure(const std::string& t) const {
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    return f ? f->text_width(t, 1.0f) : 6 * static_cast<int>(t.size());
}

void LegendWindows::rebuild(KindWin& w, const core::World& world, int screen_h, bool retain) {
    const int mode = control_mode_of(w.strip);
    const bool gang_view = w.gang >= 0 && w.gang <= 3;
    const std::vector<int> counts = world.legend_counts(gang_view ? w.gang : 0xFF, mode, local_gang_);
    std::string keep;
    if (retain) {
        // 0x544700: the selected row's record name, read before the rebuild.
        const int sel = w.list.sel;
        if (!w.kinds.empty() && sel >= 0 && sel < static_cast<int>(w.names.size()))
            keep = w.names[static_cast<std::size_t>(sel)];
    }
    std::vector<int> rec;
    std::vector<std::string> nm;
    for (std::size_t i = 0; i < all_kinds_.size(); ++i) {
        const int k = all_kinds_[i];
        // 0x543630: a gang's rows keep only the records its mode lists; 0xFF keeps every row.
        if (!gang_view || world.legend_row_listed(k, w.gang, mode)) {
            rec.push_back(k);
            nm.push_back(all_names_[i]);
        }
    }
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    (void)f;
    int aw = 13, ah = 17;
    if (assets_.arrows_bank && assets_.arrows_bank->size() >= 2) {
        aw = (*assets_.arrows_bank)[0].w;
        ah = (*assets_.arrows_bank)[1].h;
    }
    w.any_case = world.fix_original_bugs();
    w.list.x = x0_;
    w.list.y = w.y0 + KindWin::kBoxH;
    w.set_rows(rec, nm, counts, keep.empty() ? nullptr : &keep, row_height(), aw, ah, screen_h,
               [this](const std::string& t) { return measure(t); });
    if (gang_view) {
        // 0x543630: +360 = city +0xA1C + 4g (the run total), +364 = +0xA0C + 4g less it.
        w.strip.seen_run = world.census_run_total(static_cast<std::size_t>(w.gang));
        w.strip.seen_prot =
            world.census_racket_total(static_cast<std::size_t>(w.gang)) - w.strip.seen_run;
    }
}

void LegendWindows::open_kind_win(KindWin& w, int gang, int y0, const core::World& world,
                                  int local_gang, int screen_h) {
    w = KindWin{};
    w.gang = gang;
    w.y0 = y0;
    local_gang_ = local_gang;
    rebuild(w, world, screen_h, false);
}

void LegendWindows::sync(unsigned layers, const core::World& world,
                         const WorldQueries& wq, int local_gang, int screen_h,
                         int S) {
    const int sh = screen_h / std::max(1, S);
    screen_h_ = sh;
    scale_ = std::max(1, S);
    local_gang_ = local_gang;
    if (const data::EconomicsTable* econ = playing_economics(world, assets_); all_kinds_.empty() && econ) {
        build_kind_list(*econ, all_names_, all_kinds_);
    }
    const bool want_lt = (layers & 8u) != 0;
    if (want_lt && !lt_open_) {
        // 0x7006F0: gang+0xFC's lieutenants; "None" when empty.
        lts_ = ScrollList{};
        lt_index1_.clear();
        for (const auto i : core::command_tabs(world, local_gang, SIZE_MAX)) {
            lts_.rows.push_back(wq.person_nick_sur(i));
            lt_index1_.push_back(static_cast<std::uint32_t>(i) + 1);
        }
        if (lts_.rows.empty()) lts_.rows.push_back("None");
        const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
        lts_.x = x0_ + kLtPad;
        lts_.y = y0_ + kLtFaceH;
        lts_.row_h = f ? f->line_height() : 9;
        lts_.sel = 0;
        int wide = 70;   // 0x7006F0: max(listW, 70) + 8
        for (const std::string& r : lts_.rows)
            wide = std::max(wide, f ? f->text_width(r, 1.0f) : 0);
        lts_.place(sh);
        lts_.w = wide;
        lt_w_ = wide + 2 * kLtPad;
        lt_open_ = true;
    } else if (!want_lt) {
        lt_open_ = false;
    }
    if (const std::uint32_t man = lieutenant(); man > 0 && man <= world.entities().all().size())
        lt_man_ = world.entities().all()[man - 1];
    const bool want_control = (layers & 0x20u) != 0;
    if (want_control && !control_open_) {
        // 0x754960 mask 0x20: 0x407766(local gang) = 0x543580, the style-8 window.
        open_kind_win(control_, local_gang >= 0 && local_gang <= 3 ? local_gang : 0xFF,
                      y0_ + kStyle8H, world, local_gang, sh);
        control_open_ = true;
    } else if (!want_control) {
        control_open_ = false;
        control_.focus = false;
    }
    const bool want_types = (layers & 0x100u) != 0;
    if (want_types && !types_open_) {
        // mask 0x100: 0x407766(255), the Business Types window (gang 0xFF).
        open_kind_win(types_, 0xFF, y0_, world, local_gang, sh);
        types_open_ = true;
    } else if (!want_types) {
        types_open_ = false;
        types_.focus = false;
    }
    if (control_open_ && control_.gang <= 3) {
        // A strip press asked for a recount (0x544700: no retention).
        if (control_.rebuild_req) {
            control_.rebuild_req = false;
            rebuild(control_, world, sh, false);
        }
        // 0x544700, once per update: the disabled faces and the recounts.
        const std::size_t g = static_cast<std::size_t>(control_.gang);
        const int run = world.census_run_total(g);
        const int prot = world.census_racket_total(g) - run;
        legend_strip_run(control_.strip, run, prot,
                         [&](bool retain) { rebuild(control_, world, sh, retain); }, world.fix_original_bugs());
    }
}

void LegendWindows::set_origin(int x, int y) {
    const int dx = x - x0_, dy = y - y0_;
    if (dx == 0 && dy == 0) return;
    x0_ = x;
    y0_ = y;
    lts_.x += dx;
    lts_.y += dy;
    for (KindWin* w : {&control_, &types_}) {
        w->list.x += dx;
        w->list.y += dy;
        w->y0 += dy;
    }
}

bool LegendWindows::over(float x, float y) const {
    const int px = static_cast<int>(x) / scale_, py = static_cast<int>(y) / scale_;
    const auto in = [&](int x0, int y0, int w, int h) {
        return px >= x0 && px < x0 + w && py >= y0 && py < y0 + h;
    };
    if (x < 0 || y < 0) return false;
    if (lt_open_ && in(x0_, y0_, lt_w_, kLtFaceH + lts_.height() + 2)) return true;
    for (const KindWin* w : {&control_, &types_}) {
        if (w == &control_ ? !control_open_ : !types_open_) continue;
        const int top = w == &control_ ? y0_ : w->y0;
        // The client draw_kind_win fills (0x543440), the strip above it included.
        if (in(x0_, top, w->list.w + 2 * w->list.pad + 3,
               w->y0 - top + KindWin::kBoxH + w->list.total_h() + 2 * w->list.pad + 3))
            return true;
    }
    return false;
}

void LegendWindows::close_all() {
    lt_open_ = control_open_ = types_open_ = false;
    control_.focus = types_.focus = false;
}

bool LegendWindows::has_keyboard() const {
    return (control_open_ && control_.focus) || (types_open_ && types_.focus);
}

void LegendWindows::type(const std::string& text, bool backspace,
                         const std::vector<book::EditKey>& keys, bool enter) {
    KindWin* w = control_open_ && control_.focus ? &control_
                 : types_open_ && types_.focus   ? &types_
                                                 : nullptr;
    if (!w) return;
    // 0x5FAAF0: every printable key through the 0x5FB7A0 filter, Backspace, Delete post message 9 (the
    // typed search); the caret keys post none.
    book::edit_for_each_cp(text, [&](unsigned cp) {
        if (!book::edit_char_ok(cp)) return;
        book::edit_insert(w->box, w->caret, KindWin::kBoxCap, static_cast<char>(cp));
        w->search();
    });
    if (backspace) {
        book::edit_backspace(w->box, w->caret);
        w->search();
    }
    for (const book::EditKey k : keys) {
        book::edit_key(w->box, w->caret, KindWin::kBoxCap, k);
        if (k == book::EditKey::Delete) w->search();
    }
    if (enter) w->focus = false;
}

KindWin* LegendWindows::win_with_box_at(int px, int py) {
    for (KindWin* w : {&control_, &types_}) {
        if (w == &control_ ? !control_open_ : !types_open_) continue;
        if (px >= x0_ && px < x0_ + w->list.w + 2 * w->list.pad && py >= w->y0 &&
            py < w->y0 + KindWin::kBoxH)
            return w;
    }
    return nullptr;
}

bool LegendWindows::click(float x, float y, int S) {
    const int s = std::max(1, S);
    const int px = static_cast<int>(x) / s, py = static_cast<int>(y) / s;
    bool taken = false;
    if (control_open_) {
        const auto& ic = assets_.winicons_bank;
        int fx = x0_;
        for (int i = 0; i < 3 && ic && !taken; ++i) {
            const std::size_t fr = static_cast<std::size_t>(kStyle8Fr + i);
            if (fr >= ic->size()) break;
            const int w = (*ic)[fr].w;
            if (py >= y0_ && py < y0_ + kStyle8H && px >= fx && px < fx + w) {
                // 0x544570 / 0x544700: the face's state decides (a disabled one is code 11).
                if (legend_strip_press(control_.strip, i)) control_.rebuild_req = true;
                taken = true;
            }
            fx += w;
        }
    }
    if (!taken) {
        if (KindWin* b = win_with_box_at(px, py)) {
            // 0x5FAAF0: the press takes the keyboard (no other edit has it) and puts the caret
            // at the pressed column of the padded text.
            KindWin* other = b == &control_ ? &types_ : &control_;
            other->focus = false;
            b->focus = true;
            std::string padded = b->box;
            if (padded.size() < KindWin::kBoxCap) padded.append(KindWin::kBoxCap - padded.size(), ' ');
            const int rel = px - x0_ - 2;
            std::size_t k = 0;
            while (k < KindWin::kBoxCap && measure(padded.substr(0, k)) < rel) ++k;
            b->caret = k == KindWin::kBoxCap ? std::min(b->box.size(), KindWin::kBoxCap)
                                             : std::min(k, b->box.size());
            taken = true;
        }
    }
    for (KindWin* w : {&control_, &types_}) {
        if (taken) break;
        if (w == &control_ ? !control_open_ : !types_open_) continue;
        if (w->list.press(px, py)) taken = true;
    }
    // 0x6FF460: a press that is not on an open drop-down closes it.
    for (KindWin* w : {&control_, &types_}) {
        if (!w->list.open) continue;
        const ScrollList& l = w->list;
        if (!(px >= l.x && px < l.x + l.w + 2 * l.pad && py >= l.y &&
              py < l.y + l.height() + 2 * l.pad))
            w->list.close();
    }
    if (!taken && lt_open_)   // a press beside the list is still the window's
        taken = lts_.press(px, py) || (px >= x0_ && px < x0_ + lt_w_ && py >= y0_ && py < y0_ + kLtFaceH + lts_.height() + 2);
    return taken;
}

void LegendWindows::tick(bool lmb_down, float mouse_x, float mouse_y, int S) {
    const int s = std::max(1, S);
    const int px = static_cast<int>(mouse_x) / s, py = static_cast<int>(mouse_y) / s;
    for (KindWin* w : {&control_, &types_}) {
        if (w == &control_ ? !control_open_ : !types_open_) continue;
        w->list.held(lmb_down, py);
        w->list.hover_at(px, py);
    }
}

int LegendWindows::kind_pick() const {
    if (control_open_) return control_.pick();
    if (types_open_) return types_.pick();
    return -1;
}

std::uint32_t LegendWindows::lieutenant() const {
    if (!lt_open_ || lts_.sel < 0 ||
        lts_.sel >= static_cast<int>(lt_index1_.size()))
        return 0;
    return lt_index1_[static_cast<std::size_t>(lts_.sel)];
}

void LegendWindows::draw_list(present::Framebuffer& fb, const ScrollList& l,
                              int S) const {
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    const int s = std::max(1, S);
    const auto pal = [&](int i) {
        return assets_.pal ? (*assets_.pal)[static_cast<std::uint8_t>(i)]
                           : assets::Rgba{0, 0, 0, 255};
    };
    if (l.combo) {
        // 0x6FE6C0: the text strip in colour 136 (config word 0), the hovered row in 251 (word 3).
        const int cx = l.x + l.pad, cy = l.y + l.pad, text_w = l.w - l.arrow_w;
        const bool held = l.pressed != 0;
        const auto arrow = [&](std::size_t fr, int ax, int ay) {
            if (!assets_.arrows_bank || fr >= assets_.arrows_bank->size()) return;
            const auto& a = (*assets_.arrows_bank)[fr];
            draw_sprite_scaled(fb, a, ax * s, ay * s, a.w * s, a.h * s);
        };
        const auto draw_row = [&](int index, int y, bool hover) {
            if (!f) return;
            const auto& row = l.rows[static_cast<std::size_t>(index)];
            const auto tab = row.rfind(kCountSeparator);
            const auto ink = hover ? pal(251) : pal(136);
            if (hover) fill_rect(fb, cx * s, y * s, text_w * s, l.row_h * s, pal(76));
            f->draw(fb, (cx + 2) * s, y * s, row.substr(0, tab), ink, static_cast<float>(s));
            if (tab == std::string::npos) return;
            const auto count = row.substr(tab + kCountSeparator.size());
            const int right = (cx + text_w - 2) * s;
            f->draw(fb, right - f->text_width(count, s), y * s, count, ink, static_cast<float>(s));
        };
        if (!l.open) {
            // the selected row and the down arrow after the text (this[84]).
            if (l.sel >= 0 && l.sel < static_cast<int>(l.rows.size())) draw_row(l.sel, cy, false);
            arrow(1, cx + text_w, cy);
            return;
        }
        const int h = l.total_h();
        for (int i = 0; i < l.visible; ++i) {
            const int r = l.first + i;
            if (r >= static_cast<int>(l.rows.size())) break;
            draw_row(r, cy + i * l.row_h, i == l.hover);
        }
        if (!l.scrolls) return;
        int track = 0, ty = 0, th = 0;
        l.thumb(track, ty, th);
        const int bx = cx + text_w;
        fill_rect(fb, bx * s, (cy + l.arrow_h) * s, l.arrow_w * s, track * s, pal(168));
        fill_rect(fb, (bx + 1) * s, (cy + l.arrow_h + ty) * s, (l.arrow_w - 2) * s, th * s, pal(102));
        arrow(held && l.pressed == 403 ? 2 : 0, bx, cy);
        arrow(held && l.pressed == 404 ? 3 : 1, bx, cy + h - l.row_h);   // L58: y + height - this[81]
        return;
    }
    const int h = l.total_h();
    fill_rect(fb, l.x * s, l.y * s, l.w * s, h * s, pal(240));   // 0x543440
    const int text_w = l.scrolls ? l.w - l.arrow_w : l.w;
    for (int i = 0; i < l.visible; ++i) {
        const int r = l.first + i;
        if (r >= static_cast<int>(l.rows.size())) break;
        const int ry = l.y + i * l.row_h;
        if (r == l.sel)
            fill_rect(fb, l.x * s, ry * s, text_w * s, l.row_h * s, pal(251));
        if (f)
            f->draw(fb, (l.x + 2) * s, ry * s, l.rows[static_cast<std::size_t>(r)],
                    assets::Rgba{20, 14, 8, 255}, static_cast<float>(s));
    }
    if (!l.scrolls) return;
    const int bx = l.x + l.w - l.arrow_w;
    int track = 0, ty = 0, th = 0;
    l.thumb(track, ty, th);
    fill_rect(fb, bx * s, (l.y + l.arrow_h) * s, l.arrow_w * s, track * s, pal(168));
    fill_rect(fb, (bx + 1) * s, (l.y + l.arrow_h + ty) * s, (l.arrow_w - 2) * s,
              th * s, pal(102));
    if (assets_.arrows_bank && assets_.arrows_bank->size() >= 2) {
        const auto& up = (*assets_.arrows_bank)[0];
        const auto& dn = (*assets_.arrows_bank)[1];
        draw_sprite_scaled(fb, up, bx * s, l.y * s, up.w * s, up.h * s);
        draw_sprite_scaled(fb, dn, bx * s, (l.y + h - l.arrow_h) * s, dn.w * s, dn.h * s);
    }
}

void LegendWindows::draw_kind_win(present::Framebuffer& fb, const KindWin& w, int S) const {
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    const int s = std::max(1, S);
    const auto pal = [&](int i) {
        return assets_.pal ? (*assets_.pal)[static_cast<std::uint8_t>(i)]
                           : assets::Rgba{0, 0, 0, 255};
    };
    // 0x543440: the client fill (240) under the box and the drop-down at its open size; the width and
    // height follow 0x543580 (the widest child + 3, the open drop-down + 23).
    const int cw = w.list.w + 2 * w.list.pad + 3;
    const int ch = KindWin::kBoxH + w.list.total_h() + 2 * w.list.pad + 3;
    fill_rect(fb, x0_ * s, w.y0 * s, cw * s, ch * s, pal(240));
    // The edit box (type 5, 26 characters): a look-only frame (no retail frame to place or colour it).
    const int bw = cw - 3;
    fill_rect(fb, x0_ * s, w.y0 * s, bw * s, KindWin::kBoxH * s, pal(168));
    fill_rect(fb, (x0_ + 1) * s, (w.y0 + 1) * s, (bw - 2) * s, (KindWin::kBoxH - 2) * s, pal(255));
    if (f) {
        const int ty = w.y0 + (KindWin::kBoxH - f->line_height()) / 2;
        f->draw(fb, (x0_ + 2) * s, ty * s, w.box, pal(136), static_cast<float>(s));
        if (w.focus) {
            const int cx = x0_ + 2 + f->text_width(w.box.substr(0, w.caret), 1.0f);
            fill_rect(fb, cx * s, (w.y0 + 2) * s, s, (KindWin::kBoxH - 4) * s, pal(136));
        }
    }
    draw_list(fb, w.list, S);
}

void LegendWindows::draw(present::Framebuffer& fb, int S) const {
    const int s = std::max(1, S);
    if (lt_open_) {
        fill_rect(fb, x0_ * s, y0_ * s, lt_w_ * s, (kLtFaceH + lts_.height() + 2) * s,
                  assets_.pal ? (*assets_.pal)[255] : assets::Rgba{0, 0, 0, 255});
        const assets::Sprite* face = lieutenant() != 0 && face_ ? face_(lt_man_) : nullptr;
        if (face)
            draw_sprite_scaled(fb, *face, (x0_ + kLtPad) * s, (y0_ + kLtPad) * s, face->w * s, face->h * s);
        draw_list(fb, lts_, S);
    }
    if (types_open_) draw_kind_win(fb, types_, S);
    if (control_open_) {
        draw_kind_win(fb, control_, S);
        const auto& ic = assets_.winicons_bank;
        const LegendStrip& st = control_.strip;
        int fx = x0_;
        for (int i = 0; i < 3 && ic; ++i) {
            const std::size_t fr = static_cast<std::size_t>(kStyle8Fr + i);
            if (fr >= ic->size()) break;
            const auto& a = (*ic)[fr];
            draw_sprite_scaled(fb, a, fx * s, y0_ * s, a.w * s, a.h * s);
            // 0x543440: the lit slot's face 100 / 101 / 102 (value - 1), a disabled Owned / Protected
            // 104 / 105.
            const std::uint8_t state = i == 0 ? st.all : i == 1 ? st.owned : st.prot;
            const std::size_t face = state == 1 ? static_cast<std::size_t>(99 + i)
                                     : state == 2 && i > 0 ? static_cast<std::size_t>(102 + i)
                                                           : 0;
            if (face != 0 && face < ic->size()) {
                const auto& b = (*ic)[face];
                draw_sprite_scaled(fb, b, fx * s, y0_ * s, b.w * s, b.h * s);
            }
            fx += a.w;
        }
    }
}

}  // namespace goc::game::ui
