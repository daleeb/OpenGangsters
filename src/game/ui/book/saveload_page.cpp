#include "game/ui/book/saveload_page.h"
#include "game/ui/book/lawyer_page.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <functional>
#include <string_view>
#include <system_error>
#include <utility>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/pixel_font.h"
#include "game/spr_font.h"
#include "game/ui/book/objectives_page.h"
#include "game/ui/book/piece_hit.h"
#include "game/ui/hud_style.h"
#include "game/ui/chrome.h"
#include "game/ui/scaled_blit.h"
#include "platform/short_date.h"
#include "util/path_text.h"

namespace goc::game::ui::book {

bool ensure_slot_dir(const std::string& slot_path) {
    const std::filesystem::path dir = util::text_path(slot_path).parent_path();
    if (dir.empty()) return true;   // the working directory itself
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return std::filesystem::is_directory(dir, ec);
}

using assets::Rgba;

namespace {

// 0x5EC440 opens a type-14 window at record +436. 0x704E30 L406
// builds button set 0 (0x4A5830,186-211): one centred Buttons fr10,
// four pixels above the client bottom. Use the book's native chrome tier.
struct ObjectivesBox {
    int scale = 1, cw = 0, ch = 0;
    WidgetRect frame, close, ok;
};

ObjectivesBox objectives_box(const PageSpace& ps, const AppAssets& a, const ObjectivesPage& page, bool fix_bugs) {
    const int x = ps.BX(kBOptObjWin);
    const int y = ps.BY(kBOptObjWin);
    const int scale = std::max(1, static_cast<int>(ps.s));
    const int cw = static_cast<int>(kOptObjWinW * ps.s) / scale - 8;
    const auto* button = a.msgbox_buttons && a.msgbox_buttons->size() > 10
                             ? &(*a.msgbox_buttons)[10] : nullptr;
    const int bw = button ? button->w : 55, bh = button ? button->h : 30;
    // 0x4A5480 L37, 0x4A5830,211: start at the button
    // height plus 32, add one line until the text fits above that.
    // 0x738520 changes the extent only. 0x736B90
    // clips the viewport at the screen edge, not the client.
    const int width = ps.hi ? kOptObjWinW * 4 / 5 : kOptObjWinW;
    const int text = ps.W(page.height(ps, width - 16));
    const int step = std::max(1, ps.W(13) / scale);
    int ch = bh + 32 + (text + step * scale - 1) / (step * scale) * step;
    if (fix_bugs) ch = std::min(ch, std::max(bh + 32, (ps.Y(476) - y) / scale - 25));
    return {scale, cw, ch, {x, y, (cw + 8) * scale, (ch + 25) * scale},
            {x + 4 * scale, y, 25 * scale, 21 * scale},
            {x + (4 + (cw - bw) / 2) * scale, y + (21 + ch - 4 - bh) * scale,
             bw * scale, bh * scale}};
}

// A SaveAndLoad.spr record's frame rect on the active rung: the frame's
// pixel size is set-native (the hi rung's 800 art 1:1 at the page scale,
// the 640 art through W()) — exactly BookPaint::put_at's blit box.
// with the frame's hot spot, the retail blit's: knob fr44 (6,2 / 4,1), fr45
// (9,1 / 14,6) paint and hit there.
WidgetRect art_rect(const PageSpace& ps, const AppAssets& a, const B& b,
                    std::size_t fr) {
    const auto& bank = book_bank(a, ps.hi, a.sav_bank);
    int w = 0, h = 0, hx = 0, hy = 0;
    if (bank && fr < bank->size()) {
        w = (*bank)[fr].w;
        h = (*bank)[fr].h;
        hx = static_cast<int>((*bank)[fr].hotspot_x * ps.s);
        hy = static_cast<int>((*bank)[fr].hotspot_y * ps.s);
    }
    const int sw = ps.hi ? static_cast<int>(w * ps.s) : ps.W(w);
    const int sh = ps.hi ? static_cast<int>(h * ps.s) : ps.W(h);
    return {ps.BX(b) + hx, ps.BY(b) + hy, sw, sh};
}

// 0x6A1420 (the Volume panel's knob test 0x592450 via 0x62A670): the press
// is a hit only on an opaque pixel of the frame (retail: the frame's 1-bit mask at
// bit (1 << (7 - (dx & 7))) of mask[(dx >> 3) + dy * ceil(w / 8)]; the recode's sprite alpha
// stands for it). `r` = art_rect's window box of the frame, so a window point maps back to
// the frame pixel through the rung's scale.
std::function<bool(int, int)> frame_mask(const PageSpace& ps, const AppAssets& a, std::size_t fr,
                                         const WidgetRect& r) {
    const auto& bank = book_bank(a, ps.hi, a.sav_bank);
    if (!bank || fr >= bank->size() || (*bank)[fr].w <= 0 || r.w <= 0 || r.h <= 0)
        return {};
    const assets::Sprite* sp = &(*bank)[fr];
    return [sp, r](int x, int y) {
        const int gx = (x - r.x) * sp->w / r.w;
        const int gy = (y - r.y) * sp->h / r.h;
        if (gx < 0 || gy < 0 || gx >= sp->w || gy >= sp->h) return false;
        return sp->pixels[static_cast<std::size_t>(gy) * static_cast<std::size_t>(sp->w) +
                          static_cast<std::size_t>(gx)].a != 0;
    };
}

// A widget record (x, y, w, h — native per rung) on the active rung.
WidgetRect rec_rect(const PageSpace& ps, int x6, int y6, int w6, int h6,
                    int x8, int y8, int w8, int h8) {
    if (ps.hi)
        return {ps.ox + static_cast<int>(x8 * ps.s),
                ps.oy + static_cast<int>(y8 * ps.s),
                static_cast<int>(w8 * ps.s), static_cast<int>(h8 * ps.s)};
    return {ps.X(x6), ps.Y(y6), ps.W(w6), ps.W(h6)};
}

// The slot rows: the name record @444+20i, the date record @684+20i.
WidgetRect slot_name_rect(const PageSpace& ps, int i) {
    return rec_rect(ps, kBSaveSlot0.x6, kBSaveSlot0.y6 + kSaveSlotPitch6 * i,
                    kSaveSlotW, kSaveSlotH6, kBSaveSlot0.x8,
                    kBSaveSlot0.y8 + kSaveSlotPitch8 * i, kSaveSlotW,
                    kSaveSlotH8);
}
WidgetRect slot_date_rect(const PageSpace& ps, int i) {
    return rec_rect(ps, kBSaveDate0.x6, kBSaveDate0.y6 + kSaveSlotPitch6 * i,
                    kSaveDateW, kSaveSlotH6, kBSaveDate0.x8,
                    kBSaveDate0.y8 + kSaveSlotPitch8 * i, kSaveDateW,
                    kSaveSlotH8);
}
// U13: the save-name edit, vault record +1024 (640 (196,180) width 220, 800
// (227,214) width 155; 0x62A1D0 opens its window at y-3 on the 640 rung, one
// font line high).
WidgetRect save_name_rect(const PageSpace& ps) {
    return rec_rect(ps, 196, 177, 220, 16, 227, 214, 155, 21);
}
// The CD panel's track rows (@944+20i, widget ids 135-138).
WidgetRect track_rect(const PageSpace& ps, int i) {
    return rec_rect(ps, kBOptTrack0.x6, kBOptTrack0.y6 + kOptTrackPitch6 * i,
                    kOptTrackW6, kOptTrackH6, kBOptTrack0.x8,
                    kBOptTrack0.y8 + kOptTrackPitch8 * i, kOptTrackW8,
                    kOptTrackH8);
}

// A knob record moved down its travel (0x4780F0: HIWORD(y) += offset).
B knob_berth(const B& b, int off) {
    return B{b.x6, static_cast<short>(b.y6 + off), b.x8,
             static_cast<short>(b.y8 + off)};
}

// piece3 frame by state: 0 normal, 1 lit, 2 the alt (greyed) face.
std::size_t face(std::size_t n, std::size_t l, std::size_t alt, int state) {
    return state == 2 ? alt : state == 1 ? l : n;
}

// The knob offsets laid out for the rung (0x704990 at panel open; the 800
// travel differs, so a rung change re-derives them from the volumes).
void sync_offsets(OptionsState& o, bool hi) {
    if (o.off_rung == (hi ? 1 : 0)) return;
    o.sfx_off = SaveLoadPage::knob_offset(o.sfx_vol, hi);
    o.cd_off = SaveLoadPage::knob_offset(o.cd_vol, hi);
    o.off_rung = hi ? 1 : 0;
}

}  // namespace

int SaveLoadPage::knob_travel(bool hi) {
    return hi ? kOptKnobTravel8 : kOptKnobTravel6;
}

int SaveLoadPage::knob_offset(int vol, bool hi) {
    const int tr = knob_travel(hi);
    return tr - ((tr * std::clamp(vol, 0, 255)) >> 8);
}

int SaveLoadPage::knob_volume(int off, bool hi) {
    const int tr = knob_travel(hi);
    const int v = ((tr - std::clamp(off, 0, tr)) << 8) / tr;
    return v > 255 ? 255 : v;   // LOBYTE(-1)
}

std::string SaveLoadPage::slot_path(int i) const {
    const std::string stem = core::sanitize_save_stem(scene_name_);
    if (i == 10) return "saves/auto_even_" + stem + ".gocsave";
    if (i == 11) return "saves/auto_odd_" + stem + ".gocsave";
    return "saves/slot" + std::to_string(i + 1) + "_" + stem + ".gocsave";
}

// 0x703F80: wsprintfA("%s\\%s.0%i", "Saved Games", name, slot) with the 1-based
// slot, so slot 10 is ".010".
std::string SaveLoadPage::named_slot_path(const std::string& name, int i) {
    return "saves/" + name + ".0" + std::to_string(i + 1);
}

namespace {
// 0x703730: _findfirst("Saved Games\\*.0<i+1>") - the first match's name; the
// stem is the name up to its last '.'. A slot has one file. Where an old one could
// not be taken away (SAVE-05) the newest counts, then the first in name order (the
// directory order _findfirst returns is the file system's).
std::filesystem::path named_slot_find(int i) {
    const std::string ext = ".0" + std::to_string(i + 1);
    std::filesystem::path best;
    std::filesystem::file_time_type newest{};
    std::error_code ec;
    for (const auto& de : std::filesystem::directory_iterator("saves", ec)) {
        if (!de.is_regular_file(ec) || de.path().extension() != ext) continue;
        if (util::path_text(de.path().stem()).empty()) continue;
        std::error_code no_time;
        auto when = std::filesystem::last_write_time(de.path(), no_time);
        if (no_time) when = std::filesystem::file_time_type::min();
        if (!best.empty() && (when < newest || (when == newest && de.path().filename() > best.filename()))) continue;
        best = de.path();
        newest = when;
    }
    return best;
}
}  // namespace

int autosave_slot(std::uint32_t week) { return (week & 1u) != 0 ? 11 : 10; }

std::string autosave_file(std::uint32_t week) {
    return "saves/Week " + std::to_string(week + 1) +
           ((week & 1u) != 0 ? ".012" : ".011");
}

std::string listed_slot_file(int i) {
    const std::filesystem::path named = named_slot_find(i);
    return named.empty() ? std::string() : "saves/" + util::path_text(named.filename());
}

bool is_autosave_name(const std::string& fn) {
    if (fn.rfind("Week ", 0) != 0 || fn.size() < 10) return false;
    const std::string ext = fn.substr(fn.size() - 4);
    if (ext != ".011" && ext != ".012") return false;
    const std::string num = fn.substr(5, fn.size() - 9);
    if (num.empty()) return false;
    for (const char c : num)
        if (c < '0' || c > '9') return false;
    return true;
}

std::string SaveLoadPage::slot_file(int i) const {
    if (std::string named = listed_slot_file(i); !named.empty()) return named;
    std::error_code ec;
    const std::string legacy = slot_path(i);
    return std::filesystem::exists(util::text_path(legacy), ec) ? legacy : std::string();
}

std::string SaveLoadPage::slot_name(int i) const {
    const std::filesystem::path named = named_slot_find(i);
    return named.empty() ? std::string() : to_font_bytes(named.stem());
}

bool SaveLoadPage::slot_exists(int i) const { return !slot_file(i).empty(); }

std::string SaveLoadPage::trimmed_save_name(const std::string& text) {
    std::string s = text;
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

std::string SaveLoadPage::save_stem(const std::string& text) {
    // 0x703F80: the buffer is the edit's capacity, padded with spaces; the trim
    // walks back from the last character while it is a space, down to index 1.
    std::string s = text;
    if (s.size() < kSaveNameMax) s.append(kSaveNameMax - s.size(), ' ');
    std::size_t end = s.size();
    while (end > 1 && s[end - 1] == ' ') --end;
    return s.substr(0, end);
}

bool SaveLoadPage::save_name_ok() const { return bx_.st.save_accept == 0; }

bool save_name_has_keyboard(const BookState& st) {
    return st.save_name_focus && st.open && st.saveload &&
           st.opt.panel == OptPanel::SlotList && st.opt.slot_mode == 4 && st.slot_sel >= 0;
}

namespace {

// A key read by 0x5FAAF0: the blink restarts shown, 500 ms out.
void save_blink_restart(BookState& st) {
    st.save_blink_ms = st.clock_ms + 500;
    st.save_caret_on = true;
}

// U17: message 9 reaches the vault's handler 0x703630: the 12-character buffer
// never equals asc_7BD9D4's 14 spaces, so Accept goes live (+16815 = 0) and the
// buffer is copied to +16960 (the recode reads save_name at the save).
void save_name_message9(BookState& st) { st.save_accept = 0; }

}  // namespace

void save_name_type(BookState& st, const std::string& text) {
    if (!save_name_has_keyboard(st)) return;
    edit_for_each_cp(text, [&](unsigned cp) {
        save_blink_restart(st);
        // 0x5FAAF0's default arm takes > 0x1F only; 0x5FB7A0 zeroes a character
        // outside the charset - no insert and no message.
        if (cp > 0xFFu || cp <= 0x1Fu || !edit_char_ok(cp)) return;
        // Every charset byte is inserted (0x5FB110), `? " * < > /` included;
        // the Windows file-name rule fails the SAVE instead (do_save below).
        (void)edit_insert(st.save_name, st.save_caret, kSaveNameMax,
                          static_cast<char>(static_cast<unsigned char>(cp)));
        save_name_message9(st);   // posted whether the insert went in or not
    });
}

void save_name_backspace(BookState& st) {
    if (!save_name_has_keyboard(st)) return;
    save_blink_restart(st);
    edit_backspace(st.save_name, st.save_caret);   // 0x5FB280
    save_name_message9(st);
}

void save_name_key(BookState& st, EditKey k) {
    if (!save_name_has_keyboard(st)) return;
    save_blink_restart(st);
    edit_key(st.save_name, st.save_caret, kSaveNameMax, k);
    if (k == EditKey::Delete) save_name_message9(st);   // 0x5FB400 posts it
}

void save_name_click(BookState& st, const SprFont* font, float rel_x, float scale) {
    st.save_name_focus = true;
    const std::size_t len = st.save_name.size();
    if (rel_x < 0.0f || font == nullptr) {
        st.save_caret = len;
        return;
    }
    // 0x5FAAF0 over the column table +320 (the line padded with spaces
    // to its capacity, each column the sum of the widths before it).
    std::string padded = st.save_name;
    if (padded.size() < kSaveNameMax) padded.append(kSaveNameMax - padded.size(), ' ');
    std::size_t k = 0;
    while (k < kSaveNameMax &&
           static_cast<float>(font->text_width(padded.substr(0, k), scale)) < rel_x)
        ++k;
    st.save_caret = std::min(k, len);
}

bool SaveLoadPage::any_slot() const {
    for (int i = 0; i < 12; ++i)
        if (slot_exists(i)) return true;
    return false;
}

bool SaveLoadPage::tutorial() const {
    return scene_name_.rfind("tutorial:", 0) == 0;
}

std::string SaveLoadPage::slot_label(int i) const {
    std::error_code ec;
    const std::string f = slot_file(i);
    if (f.empty()) return kSlotEmpty;
    // U13: 0x703730 lists the file stem - the save name.
    if (const std::string nm = slot_name(i); !nm.empty()) return nm;
    const std::filesystem::path p = util::text_path(f);
    // Label from the GOCS header (scene + sim week), not the file size.
    std::string sscene;
    std::uint32_t sweek = 0;
    if (core::peek_save_state(f, &sscene, &sweek))
        // Display week 1-based (header stores the 0-based counter).
        return sscene + " - Week " + std::to_string(sweek + 1);
    const auto sz = std::filesystem::file_size(p, ec);
    return "Saved game (" + std::to_string(sz / 1024) + " KB)";
}

std::string SaveLoadPage::slot_date(int i) const {
    std::error_code ec;
    const std::string f = slot_file(i);
    if (f.empty()) return std::string();
    const auto ft = std::filesystem::last_write_time(util::text_path(f), ec);
    if (ec) return std::string();
    // 0x703730: localtime(st_mtime) -> GetDateFormatA(0, 0x80000001 =
    // LOCALE_NOUSEROVERRIDE | DATE_SHORTDATE): the platform layer owns the call (b).
    return platform::short_date(platform::file_time_to_time_t(ft));
}

// 0x402270 -> 0x703A20 then the panel latch: a panel button closes its own
// open panel, else resets the view (every other panel closes, the test
// stream stops, the popup dies) and opens its panel with the panel's init.
void SaveLoadPage::open_panel(OptPanel p) const {
    OptionsState& o = bx_.st.opt;
    if (o.panel == p) {
        o.panel = OptPanel::None;
        return;
    }
    options_reset(bx_.st);
    o.panel = p;
    if (p == OptPanel::Volume) {
        // 0x704990: the knob offsets from the live volumes (laid out on
        // the next pass, which knows the rung).
        o.off_rung = -1;
    } else if (p == OptPanel::Cd && hooks_.cd_open) {
        hooks_.cd_open(o.cd);   // 0x704A50
    }
}

// 106 / 107 / 108 (on press, 0x5EBCF0): the click-ack, the button lit
// while its confirm is up, the YES / NO question box (0x406F32 style 4);
// YES runs the verb through the dialog callback slot +5308.
// Saving, loading, restarting and a new city are one player's alone.
void SaveLoadPage::refuse_in_match() const {
    bx_.confirm = BookConfirm{};
    bx_.confirm.active = true;
    bx_.confirm.buttons = 0;
    bx_.confirm.text = "Not available in a multiplayer game.";
}

void SaveLoadPage::raise_quit(int id, const char* text,
                              const std::function<void()>* verb) const {
    bx_.cues.play(UiCue::Click);
    bx_.st.opt.quit_lit = id;
    if (id != kOptQuitGameId && bx_.app.world.multiplayer()) return refuse_in_match();
    bx_.confirm = BookConfirm{};
    bx_.confirm.active = true;
    bx_.confirm.text = text;
    bx_.confirm.buttons = 4;
    bx_.confirm.on_yes = [verb] {
        if (*verb) (*verb)();
    };
}

// A CD-panel control (on press): the click-ack, the edit, then the apply
// 0x704BA0 (the jukebox + the seven registry keys).
void SaveLoadPage::cd_click(void (*edit)(CdPanel&)) const {
    bx_.cues.play(UiCue::Click);
    edit(bx_.st.opt.cd);
    if (hooks_.cd_apply) hooks_.cd_apply(bx_.st.opt.cd);
}

// 0x5EBCF0: ids 100, 101, 103, 104, 105, 124, 127, 140 only latch on the press
// (click-ack, +16932 = &lit, lit = 1); their action is the widget's on_release (0x5EC440
// the release with the latch still set, over the same id).
void SaveLoadPage::latch_press(Widget& w, int id) const {
    w.on_click = [this, id] {
        bx_.cues.play(UiCue::Click);
        bx_.st.opt.latch = id;
    };
}

void SaveLoadPage::layout_slots(const PageSpace& ps, WidgetList& wl) const {
    BookState& st = bx_.st;
    OptionsState& o = st.opt;
    const AppAssets& a = bx_.app.assets;
    // U13: the name edit is its own window over the rows (0x62A1D0 builds it
    // with 0x40933B), so it is front-most; a press on it gives it the keyboard
    // back (0x5FAAF0: a click on the control takes dword_7B3B80 and
    // +272; U17: and puts the caret at the clicked column).
    if (st.slot_sel >= 0 && o.slot_mode == 4) {
        const WidgetRect er = save_name_rect(ps);
        wl.add(kSaveNameId, er,
               [this, rel = press_x_ < 0.0f
                                ? -1.0f
                                : std::max(0.0f, press_x_ - static_cast<float>(er.x)),
                sc = ps.ts] {
                   const AppAssets& aa = bx_.app.assets;
                   save_name_click(bx_.st, aa.ui_font ? &*aa.ui_font : nullptr, rel, sc);
               });
    }
    // The twelve rows (ids 109-120): the name and the date record share
    // the id. Selectable (0x5EBCF0 tail): a load list row holding a file,
    // a save list row below 10 (slots 11 / 12 are the autosave pair).
    for (int i = 0; i < 12; ++i) {
        const bool pick = (o.slot_mode == 1 && slot_exists(i)) ||
                          (o.slot_mode == 4 && i < 10);
        const auto act = [this, i, pick] {
            if (!pick) return;
            BookState& s = bx_.st;
            s.slot_sel = i;   // 0x403576 / 0x404831
            // U13: the save list's pick (0x703E70) builds the name edit, filled
            // with a used slot's name (+16764) and given the keyboard (0x5FBB70).
            // A pre-U13 file has no name: the edit starts empty. U17: 0x5FB5F0
            // leaves the caret at the end; Accept +16815 := 0 for a used slot,
            // 2 for an empty one (CHOICE: a pre-U13 file's too - it has no name).
            if (s.opt.slot_mode == 4) {
                const std::string nm = slot_name(i);
                edit_set(s.save_name, s.save_caret, kSaveNameMax, nm);
                s.save_accept = nm.empty() ? 2 : 0;
                s.save_name_focus = true;
            }
        };
        Widget& wn = wl.add(kVaultSlotId0 + i, slot_name_rect(ps, i), act);
        wn.live = pick;
        Widget& wd = wl.add(kVaultSlotId0 + i, slot_date_rect(ps, i), act);
        wd.live = pick;
    }
    if (st.slot_sel < 0) return;
    // 103 Accept: load -> "Are you sure? ..." then the load; save -> the
    // overwrite question for a used slot, else the save at once. U13: dead
    // (state 2, 0x592450's hit test skips it) without a save name.
    Widget& accept = wl.add(kVaultAcceptId, art_rect(ps, a, kBOptAccept, 28));
    accept.on_release = [this] {
        BookState& s = bx_.st;
        const int slot = s.slot_sel;
        if (slot < 0) return;
        if (bx_.app.world.multiplayer()) return refuse_in_match();
        const auto do_load = [this, slot] {
            // The same in-session reload as the boot chain
            // (scene rebuild + snapshot); foreign-scene slots refuse.
            bool ok = false;
            bool rebuilt = false;
            const std::string file = slot_file(slot);
            const bool tried = hooks_.load && !file.empty();
            if (tried) ok = hooks_.load(file, &rebuilt);
            // The one session-UI reset once the scene was rebuilt
            // (+ the HQ camera park).
            if (rebuilt && hooks_.rebuilt) hooks_.rebuilt();
            // (0x703BC0): the load answers with the factory message
            // box — "Game loaded successfully." with the one OK button
            // (code 0), or the corrupt-save text with the code-9000
            // button. Raised AFTER the session reset (which clears the
            // dialog slot).
            if (tried) {
                bx_.confirm = BookConfirm{};
                bx_.confirm.active = true;
                bx_.confirm.buttons = ok ? 0 : 9000;
                bx_.confirm.text =
                    ok ? "Game loaded successfully."
                       : "The save game file is corrupt. Please quit "
                         "Gangsters and start again.";
            }
            bx_.cues.play(ok ? UiCue::Click : UiCue::Invalid);
        };
        // U17: Accept is pressable only while live (+16815 == 0, the hit test
        // skips state 2); 0x703F80 saves under the buffer's stem.
        if (s.opt.slot_mode == 4 && s.save_accept != 0) return;
        const std::string name = save_stem(s.save_name);
        const auto do_save = [this, slot, name] {
            // 0x703F80: the game written as <name>.0<slot> and the slot's old file
            // ("%s\\%s.0%i" with its listed name; CHOICE: a pre-U13 file is the
            // slot's old file too) unlinked; the pick + its row cleared, the
            // list rescanned; a failed write answers with the code-9000 message
            // box. The original unlinks first, so a save that failed had cost the
            // old one as well: here it goes last (SAVE-01).
            const std::string old = slot_file(slot);
            // 0x7017F0 CreateFileA(CREATE_ALWAYS) refuses `? " * < >` in a
            // file name and `/` is a path separator into a folder that does not exist, so a
            // stem holding any of the six FAILS the save
            // (0x703F80: the code-9000 box). Made explicit so the
            // Linux build and ensure_slot_dir's create_directories cannot diverge.
            // B92: letters the font lacks show as '?'. While the name in the edit is
            // still the slot's own, the file keeps the one it has.
            const std::string own = listed_slot_file(slot);
            const bool same = !own.empty() && name == save_stem(slot_name(slot));
            const bool illegal = !same && name.find_first_of("?\"*<>/") != std::string::npos;
            const std::string now = same ? own : named_slot_path(font_bytes_to_utf8(name), slot);
            const bool ok = !illegal && hooks_.save && hooks_.save(now);
            if (ok) core::drop_replaced_save(old, now);
            bx_.st.slot_sel = -1;
            bx_.st.save_name_focus = false;
            if (!ok) {
                bx_.confirm = BookConfirm{};
                bx_.confirm.active = true;
                bx_.confirm.buttons = 9000;
                bx_.confirm.text = kOptSaveFailed;
            }
        };
        // The file operation is DEFERRED two vault updates so the busy plate (fr25)
        // is on screen while it runs: the new-file Accept (0x5EC440 case 0x67 L246 ->
        // 0x703F60) and the YES of the load / overwrite question (0x5FF120 @0x5FF354 ->
        // 0x704150) set busy and step 2 (load) / 5 (save); track() steps 2 -> 3 ->
        // do_load and 5 -> 6 -> do_save (0x5EC440).
        const auto defer = [this](int step, std::function<void()> fn) {
            OptionsState& oo = bx_.st.opt;
            oo.busy = true;
            oo.step = step;
            oo.run = std::move(fn);
        };
        if (s.opt.slot_mode == 1) {
            bx_.confirm = BookConfirm{};
            bx_.confirm.active = true;
            bx_.confirm.text = kOptLoadAsk;
            bx_.confirm.on_yes = [defer, do_load] { defer(2, do_load); };
        } else if (slot_exists(slot)) {
            char ask[160];
            std::snprintf(ask, sizeof(ask),
                          "Do you really want to overwrite '%s' with this "
                          "game?",
                          slot_label(slot).c_str());
            bx_.confirm = BookConfirm{};
            bx_.confirm.active = true;
            bx_.confirm.text = ask;
            bx_.confirm.on_yes = [defer, do_save] { defer(5, do_save); };
        } else {
            defer(5, do_save);
        }
    };
    latch_press(accept, kVaultAcceptId);
    if (o.slot_mode == 4 && !save_name_ok()) {
        accept.live = false;
        accept.on_click = nullptr;
        accept.on_release = nullptr;
    }
    // 104 Reject: the pick dropped (0x5EC440 case 0x68), the edit destroyed.
    Widget& reject = wl.add(kVaultRejectId, art_rect(ps, a, kBOptReject, 29));
    reject.on_release = [this] {
        bx_.st.slot_sel = -1;
        bx_.st.save_name_focus = false;
    };
    latch_press(reject, kVaultRejectId);
}

void SaveLoadPage::layout(const PageSpace& ps, WidgetList& wl) const {
    BookState& st = bx_.st;
    OptionsState& o = st.opt;
    const AppAssets& a = bx_.app.assets;
    if (o.objectives) {
        const auto box = objectives_box(ps, a, objectives_, bx_.app.world.fix_original_bugs());
        // 0x4A6060,232-252: close on press, OK on release.
        const auto close = [this] {
            bx_.st.opt.objectives = false;
            bx_.st.opt.objectives_enter = false;
        };
        wl.add(400, box.close, close);
        Widget& ok = wl.add(408, box.ok);
        ok.on_release = close;
        latch_press(ok, 408);
        wl.add(9, box.frame);   // absorb client clicks before the controls underneath
    }
    // The curls (0x58F100: tested before every page chain) - the retail boxes
    // through the button record's face (piece_hit.h). The top curl is the Help
    // toggle (spread chrome's help_click; 0x5E4500 L405 is not page gated) and the bottom curl is
    // "Hit the streets!" while planning (0x58F100); neither is a way back to the book page
    // (retail's vault leaves through its tabs).
    if (bx_.app.world.planning()) {
        const auto& lr = book_bank(a, ps.hi, a.mg_lr);
        piece_hit(ps, lr, kBCurlBot, 123, kCurlBotHit).add(wl, kVaultCurlBotId, [this] {
            if (hooks_.begin_week) hooks_.begin_week();
        });
    }
    // The shared top-tab map stays live on the vault (retail dispatches
    // 700-707 in EVERY page handler; the vault previously ate
    // the strip). The tabs are live: (MgmtBook_CursorForHit
    // 0x5FF080 shows the arrow 8 over every hit id in 700-818) — the old
    // cursor pass never listed them and showed deny.
    for (int t = 0; t < 4; ++t) {
        wl.add(700 + t, page_widget(ps, tab_rect_l(t)), [this, t] {
            set_pages(bx_.st, bx_.confirm, kLeftTabPages[t].left,
                      kLeftTabPages[t].right,
                      page_specialist_retained(bx_.app.world, kLeftTabPages[t].left));
            bx_.cues.play(UiCue::Click);
        });
    }
    wl.add(704, page_widget(ps, tab_rect_r(0)), [this] {
        set_pages(bx_.st, bx_.confirm, BookLeft::News, BookRight::Blank);
        bx_.st.news_tab = 0;
        bx_.cues.play(UiCue::Click);
    });
    wl.add(705, page_widget(ps, tab_rect_r(1)), [this] {
        set_pages(bx_.st, bx_.confirm, BookLeft::Graphs, BookRight::Graphs);
        bx_.cues.play(UiCue::Click);
    });
    wl.add(706, page_widget(ps, tab_rect_r(2)), [this] {
        set_pages(bx_.st, bx_.confirm, BookLeft::Map, BookRight::Map);
        bx_.st.map_dirty = true;
        bx_.cues.play(UiCue::Click);
    });
    // ---- the open sub-panel's controls (§3.5) ----
    switch (o.panel) {
        case OptPanel::SlotList:
            layout_slots(ps, wl);
            break;
        case OptPanel::Quit:
            wl.add(kOptRestartId, art_rect(ps, a, kBOptRestart, 34), [this] {
                raise_quit(kOptRestartId, kOptRestartAsk,
                           &hooks_.restart_city);
            });
            wl.add(kOptNewCityId, art_rect(ps, a, kBOptNewCity, 36), [this] {
                raise_quit(kOptNewCityId, kOptNewCityAsk, &hooks_.new_city);
            });
            wl.add(kOptQuitGameId, art_rect(ps, a, kBOptQuitGame, 38),
                   [this] {
                       raise_quit(kOptQuitGameId, kOptQuitAsk,
                                  &hooks_.quit_game);
                   });
            break;
        case OptPanel::Volume: {
            sync_offsets(o, ps.hi);
            // 133 / 134 (on press): the drag latch +16996; the per-frame
            // track moves the knob while LMB is held. The hit is the
            // frame's mask (0x6A1420), not the whole frame box.
            {
                const WidgetRect sr = art_rect(ps, a, knob_berth(kBOptSfxKnob, o.sfx_off), 44);
                Widget& kw = wl.add(kOptSfxKnobId, sr, [this] {
                    bx_.cues.play(UiCue::Click);
                    bx_.st.opt.drag = kOptSfxKnobId;
                });
                kw.mask = frame_mask(ps, a, 44, sr);
                const WidgetRect cr = art_rect(ps, a, knob_berth(kBOptCdKnob, o.cd_off), 45);
                Widget& cw = wl.add(kOptCdKnobId, cr, [this] {
                    bx_.cues.play(UiCue::Click);
                    bx_.st.opt.drag = kOptCdKnobId;
                });
                cw.mask = frame_mask(ps, a, 45, cr);
            }
            // 125 / 126: the mute toggles, applied live (0x4022F2 ->
            // 0x4BB310 WaveOut + Synth / 0x407676 -> 0x4BB190 the CD line).
            wl.add(kOptMuteSfxId, art_rect(ps, a, kBOptMuteSfx, 60), [this] {
                bx_.cues.play(UiCue::Click);
                OptionsState& s = bx_.st.opt;
                s.sfx_mute = !s.sfx_mute;
                if (hooks_.mutes) hooks_.mutes(s.sfx_mute, s.cd_mute);
            });
            wl.add(kOptMuteCdId, art_rect(ps, a, kBOptMuteCd, 61), [this] {
                bx_.cues.play(UiCue::Click);
                OptionsState& s = bx_.st.opt;
                s.cd_mute = !s.cd_mute;
                if (hooks_.mutes) hooks_.mutes(s.sfx_mute, s.cd_mute);
            });
            // 139: Test.wav loops on the SFX line
            // until clicked again (the stream handle +17032 is the switch).
            wl.add(kOptTestId, art_rect(ps, a, kBOptTest, 67), [this] {
                bx_.cues.play(UiCue::Click);
                OptionsState& s = bx_.st.opt;
                if (!test_live_) {
                    if (hooks_.test_start && hooks_.test_start()) {
                        test_live_ = true;
                        s.test = true;
                    }
                } else {
                    if (hooks_.test_stop) hooks_.test_stop();
                    test_live_ = false;
                    s.test = false;
                }
            });
            break;
        }
        case OptPanel::Cd: {
            // 128-130: the play-mode radios (greyed = state 2 while both
            // ambients are on: no hit id).
            // The berths are layout-file tables - read live.
            const B* const kRadio[3] = {&kBOptRandom, &kBOptCont,
                                        &kBOptRepeat};
            static constexpr std::size_t kRadioFr[3] = {47, 49, 51};
            using Edit = void (*)(CdPanel&);
            static constexpr Edit kRadioEdit[3] = {
                [](CdPanel& c) { c.random = 1; c.cont = 0; c.repeat = 0; },
                [](CdPanel& c) { c.random = 0; c.cont = 1; c.repeat = 0; },
                [](CdPanel& c) { c.random = 0; c.cont = 0; c.repeat = 1; }};
            const std::uint8_t rs[3] = {o.cd.random, o.cd.cont, o.cd.repeat};
            for (int r = 0; r < 3; ++r) {
                const WidgetRect rr =
                    art_rect(ps, a, *kRadio[r], kRadioFr[r]);
                if (rs[r] == 2) {
                    wl.add(kOptRandomId + r, rr).live = false;
                    continue;
                }
                const Edit ed = kRadioEdit[r];
                wl.add(kOptRandomId + r, rr, [this, ed] { cd_click(ed); });
            }
            // 131: GameAmbient flips (any value != 1 -> 1); 132:
            // InterfaceAmbient 1 -> 0 parks the track at 6, else -> 1.
            wl.add(kOptGameAmbId, art_rect(ps, a, kBOptGameAmb, 53), [this] {
                cd_click([](CdPanel& c) {
                    c.game_amb = c.game_amb == 1 ? 0 : 1;
                });
            });
            wl.add(kOptIfaceAmbId, art_rect(ps, a, kBOptIfaceAmb, 55),
                   [this] {
                       cd_click([](CdPanel& c) {
                           if (c.iface_amb == 1) {
                               c.iface_amb = 0;
                               c.track = 6;
                           } else {
                               c.iface_amb = 1;
                           }
                       });
                   });
            // 135-138: the track rows (no click-ack): a lit Random falls
            // back to Continuous; unless both ambients are on, the track =
            // id - 133 (2..5) and the apply runs.
            for (int i = 0; i < 4; ++i) {
                wl.add(kOptTrackId0 + i, track_rect(ps, i), [this, i] {
                    CdPanel& c = bx_.st.opt.cd;
                    if (c.random == 1) {
                        c.random = 0;
                        c.cont = 1;
                        c.repeat = 0;
                    }
                    if (c.game_amb != 1 || c.iface_amb != 1) {
                        c.track = i + 2;
                        if (hooks_.cd_apply) hooks_.cd_apply(c);
                    }
                });
            }
            break;
        }
        case OptPanel::None:
            break;
    }
    // ---- the always-visible button row ----
    // 100 Save: the save list (mode 4) — opened from closed or from the
    // load list, else closed (0x5EC440 case 0x64).
    {
        Widget& w = wl.add(kVaultSaveId, art_rect(ps, a, kBSaveTag, 16));
        w.on_release = [this] {
            OptionsState& s = bx_.st.opt;
            if (s.panel != OptPanel::SlotList || s.slot_mode == 1) {
                options_reset(bx_.st);
                s.panel = OptPanel::SlotList;
            } else {
                s.panel = OptPanel::None;
                bx_.st.slot_sel = -1;
            }
            s.slot_mode = 4;
        };
        latch_press(w, kVaultSaveId);
    }
    // 101 Load: the load list (mode 1); greyed while no slot holds a file.
    {
        Widget& w = wl.add(kVaultLoadId, art_rect(ps, a, kBLoadTag, 19));
        if (any_slot()) {
            w.on_release = [this] {
                OptionsState& s = bx_.st.opt;
                if (s.panel != OptPanel::SlotList || s.slot_mode == 4) {
                    options_reset(bx_.st);
                    s.panel = OptPanel::SlotList;
                } else {
                    s.panel = OptPanel::None;
                    bx_.st.slot_sel = -1;
                }
                s.slot_mode = 1;
            };
            latch_press(w, kVaultLoadId);
        } else {
            w.live = false;
        }
    }
    {
        Widget& w = wl.add(kOptQuitId, art_rect(ps, a, kBOptQuitBtn, 42));
        w.on_release = [this] { open_panel(OptPanel::Quit); };
        latch_press(w, kOptQuitId);
    }
    {
        Widget& w = wl.add(kOptVolumeId, art_rect(ps, a, kBOptVolBtn, 40));
        w.on_release = [this] { open_panel(OptPanel::Volume); };
        latch_press(w, kOptVolumeId);
    }
    {
        Widget& w = wl.add(kOptCdId, art_rect(ps, a, kBOptCdBtn, 57));
        w.on_release = [this] { open_panel(OptPanel::Cd); };
        latch_press(w, kOptCdId);
    }
    // 140 Objectives: not hit while the Volume panel is up; greyed in a
    // tutorial session (0x703A20: city+11970 ? 2 : 0).
    if (o.panel != OptPanel::Volume) {
        Widget& w =
            wl.add(kOptObjectivesId, art_rect(ps, a, kBOptObjBtn, 64));
        if (tutorial()) {
            w.live = false;
        } else {
            w.on_release = [this] {
                OptionsState& s = bx_.st.opt;
                if (s.objectives) {
                    s.objectives = false;
                    s.objectives_enter = false;
                } else {
                    options_reset(bx_.st);
                    s.objectives_scroll = 0;
                    s.objectives = true;
                }
            };
            latch_press(w, kOptObjectivesId);
        }
    }
}

void SaveLoadPage::track(const PageSpace& ps, float mx, float my, bool lmb) {
    BookState& st = bx_.st;
    OptionsState& o = st.opt;
    const bool up = st.open && st.saveload;
    // (0x5EC440, the head of the vault's update): a pending load / save steps
    // 2 -> 3 and 5 -> 6 (the busy plate stays up), then runs on the next update. Leaving the
    // vault resets the step first (0x703A20), so a deferred operation never runs outside it.
    if (!up) {
        o.busy = false;
        o.step = 0;
        o.run = nullptr;
    } else if (o.step == 2 || o.step == 5) {
        ++o.step;
    } else if (o.step == 3 || o.step == 6) {
        std::function<void()> fn = std::move(o.run);
        o.run = nullptr;
        o.step = 0;
        o.busy = false;
        if (fn) fn();
    }
    // 0x5EC440: a latched panel button. The id under the pointer
    // differing from the press's drops the latch (lit back to 0, no action); the release
    // with the latch still set runs the action of the id under the pointer.
    if (o.latch != 0) {
        const int latched = o.latch;
        if (!up) {
            o.latch = 0;
        } else {
            WidgetList hit;
            layout(ps, hit);
            const Widget* h = hit.at(mx, my);
            if (!h || h->id != latched) {
                o.latch = 0;
            } else if (!lmb) {
                o.latch = 0;
                if (h->on_release) h->on_release();
            }
        }
    }
    if (!up) {
        o.test = false;
        o.drag = 0;
    }
    // The stream follows its lit byte: a reset (another panel, the view
    // left, the book closed) cleared it -> close the stream.
    if (test_live_ && !o.test) {
        if (hooks_.test_stop) hooks_.test_stop();
        test_live_ = false;
    }
    if (!up) return;
    // 0x5EC440: the Quit lits drop once the dialog slot is gone.
    if (!bx_.confirm.active) o.quit_lit = 0;
    // 0x5EC440: while LMB holds a pressed knob, the knob follows
    // the mouse (grabbed 10 px below its top), clamped to the travel, and
    // 0x7049D0 re-derives BOTH volumes and applies them live.
    if (o.drag != 0) {
        if (!lmb || o.panel != OptPanel::Volume) {
            o.drag = 0;
        } else {
            sync_offsets(o, ps.hi);
            const B& kb = o.drag == kOptSfxKnobId ? kBOptSfxKnob : kBOptCdKnob;
            const int cy = static_cast<int>((my - static_cast<float>(ps.oy)) /
                                            ps.s);
            const int off = std::clamp(cy - (ps.hi ? kb.y8 : kb.y6) - 10, 0,
                                       knob_travel(ps.hi));
            (o.drag == kOptSfxKnobId ? o.sfx_off : o.cd_off) = off;
            o.sfx_vol = knob_volume(o.sfx_off, ps.hi);
            o.cd_vol = knob_volume(o.cd_off, ps.hi);
            if (hooks_.volumes) hooks_.volumes(o.sfx_vol, o.cd_vol);
        }
    }
    // The CD panel's per-frame tail (the track mirrors the jukebox).
    if (hooks_.cd_frame) hooks_.cd_frame(o.cd);
}

void SaveLoadPage::draw_objectives(const BookPaint& p) const {
    const PageSpace& ps = p.ps;
    const auto& a = bx_.app.assets;
    const auto box = objectives_box(ps, a, objectives_, bx_.app.world.fix_original_bugs());
    const auto& r = box.frame;
    // 0x4A5480 L23,35-44: style 2, fill 245. 0x4A5730 calls
    // 0x736FA0 (style 2 -> cap 17), then the client and button.
    const auto paper = a.pal ? (*a.pal)[245] : kCream;
    fill_rect_alpha(p.out, r.x, r.y, r.w, r.h, paper, 255);
    draw_chrome_frame(p.out, a, box.scale, r.x, r.y, box.cw, box.ch, 17);
    const std::size_t face = bx_.st.opt.latch == 408 || bx_.st.opt.objectives_enter ? 11u : 10u;
    const auto& ok = box.ok;
    if (a.msgbox_buttons && face < a.msgbox_buttons->size())
        draw_sprite_scaled(p.out, (*a.msgbox_buttons)[face], ok.x, ok.y, ok.w, ok.h);
    // The content in 640-design units (the hi rung's 800 berth / 1.25).
    const int x6 = ps.hi ? kBOptObjWin.x8 * 4 / 5 : kBOptObjWin.x6;
    const int y6 = static_cast<int>(static_cast<float>(r.y - ps.oy) / ps.ts);
    const int w6 = ps.hi ? kOptObjWinW * 4 / 5 : kOptObjWinW;
    const int top = static_cast<int>(static_cast<float>(25 * box.scale) / ps.ts);
    const int limit = static_cast<int>(static_cast<float>(ok.y - ps.oy) / ps.ts) - 16;
    int scroll = 0;
    if (bx_.app.world.fix_original_bugs()) {
        const int overflow = objectives_.height(ps, w6 - 16) - (limit - y6 - top);
        if (overflow > 0) {
            scroll = std::clamp(bx_.st.opt.objectives_scroll, 0, overflow);
            p.text(x6 + 8, limit + 17, "Up / Down", bx_.inks.ink);
        }
        bx_.st.opt.objectives_scroll = scroll;
    }
    objectives_.draw_at(p, x6 + 8, y6 + top, w6 - 16, limit, scroll);
}

// . The vault's records (exe 0x7AA38E.. at 640, 0x7AF07E.. at 800):
//  - a piece button ({x, y, bank 22, three frames, widget, help, tooltip}) is hit by 0x62A6C0, which
//    stores the record's tooltip id (+5052 = rec +12) and the anchor (record x + 5, record y - 10)
//    (+260 / +264) BEFORE the state test, so a greyed (state 2) button still names itself;
//  - a slot row (name @444 + 20i and date @684 + 20i: {x, y, w, h, ..., widget 109 + i, help, tooltip
//    458}) is hit by 0x62A800, which stores tooltip 458 and the anchor (x, y + h + 5).
// The tooltip id's caption is Tooltips.dat row id - 1 (452 "Save Game" .. 498 "Test SFX's", 67
// "Objectives", 457 "Game Slot"). The knobs 133 / 134 are not piece records with a tooltip and the
// track rows 135-138 carry tooltip 0 (the exe's record bytes), so those show none.
void SaveLoadPage::post_tips(const PageSpace& ps, float mx, float my) const {
    BookState& st = bx_.st;
    if (st.opt.busy) return;   // 0x42B940(0): no tip while a save / load is pending
    const auto& tips = bx_.app.assets.tooltips;
    WidgetList wl;
    layout(ps, wl);
    const Widget* w = wl.at(mx, my);
    if (w == nullptr) return;
    struct Piece {
        int widget, tip;
        const B* rec;
    };
    static const Piece kPieces[] = {
        {kVaultSaveId, 453, &kBSaveTag},    {kVaultLoadId, 454, &kBLoadTag},
        {kVaultAcceptId, 456, &kBOptAccept}, {kVaultRejectId, 457, &kBOptReject},
        {kOptRestartId, 495, &kBOptRestart}, {kOptNewCityId, 496, &kBOptNewCity},
        {kOptQuitGameId, 497, &kBOptQuitGame}, {kOptQuitId, 485, &kBOptQuitBtn},
        {kOptVolumeId, 486, &kBOptVolBtn},  {kOptCdId, 487, &kBOptCdBtn},
        {kOptRandomId, 488, &kBOptRandom},  {kOptRandomId + 1, 489, &kBOptCont},
        {kOptRandomId + 2, 490, &kBOptRepeat}, {kOptGameAmbId, 491, &kBOptGameAmb},
        {kOptIfaceAmbId, 492, &kBOptIfaceAmb}, {kOptMuteSfxId, 493, &kBOptMuteSfx},
        {kOptMuteCdId, 494, &kBOptMuteCd},  {kOptTestId, 499, &kBOptTest},
        {kOptObjectivesId, 68, &kBOptObjBtn},
    };
    const auto text = [&](int tip) -> const std::string* {
        const std::size_t row = static_cast<std::size_t>(tip - 1);
        return row < tips.size() && !tips[row].empty() ? &tips[row] : nullptr;
    };
    for (const Piece& pc : kPieces) {
        if (w->id != pc.widget) continue;
        const std::string* t = text(pc.tip);
        if (t == nullptr) return;
        const int cx = (ps.hi ? pc.rec->x8 : pc.rec->x6) + 5;
        const int cy = (ps.hi ? pc.rec->y8 : pc.rec->y6) - 10;
        const int ax = ps.hi ? ps.ox + static_cast<int>(static_cast<float>(cx) * ps.s) : ps.X(cx);
        const int ay = ps.hi ? ps.oy + static_cast<int>(static_cast<float>(cy) * ps.s) : ps.Y(cy);
        tip_post(st, pc.widget, ax, ay, *t, BookState::kTipPlate);
        return;
    }
    // 0x592450: the walk covers 10 rows in the save list (mode 4), 12 in the load list.
    if (w->id >= kVaultSlotId0 && w->id < kVaultSlotId0 + (st.opt.slot_mode == 4 ? 10 : 12)) {
        const std::string* t = text(kSlotTip);
        if (t == nullptr) return;
        const int below = ps.hi ? static_cast<int>(5.0f * ps.s) : ps.W(5);
        tip_post(st, w->id, w->rect.x, w->rect.y + w->rect.h + below, *t, BookState::kTipPlate);
    }
}

void SaveLoadPage::draw(const BookPaint& p, float mx, float my) const {
    const PageSpace& ps = p.ps;
    const AppAssets& a = bx_.app.assets;
    BookState& st = bx_.st;   // U17: the name caret's blink flips here
    const OptionsState& o = st.opt;
    const auto pal = [&](int i) {
        return a.pal ? (*a.pal)[static_cast<std::uint8_t>(i)]
                     : Rgba{0, 0, 0, 255};
    };
    // The rows (names, dates, tracks, @924) at the record's y plus
    // the 0x6298E0 bias: y-3 at 640, y at 800. Font lines are 15 / 21 high.
    const auto row_text = [&](const WidgetRect& r, const std::string& t,
                              Rgba ink) {
        if (!a.ui_font) return;
        a.ui_font->draw(p.out, r.x, r.y + p.text_dy(), t, ink, ps.ts);
    };
    // 0x4780F0: the vault spread, then the button row (lit = the panel
    // it opened is up), then the CD, Volume, Quit and slot-list panels.
    // All through the retail blit (the frame's hot spot added):
    // fr17, 20, 30, 31 (-2,-2), fr35-43 and 48-58 lit (-1,-1), the knobs.
    p.put_hotB(a.sav1_bank, 0, kBSavePlate);
    const bool list = o.panel == OptPanel::SlotList;
    p.put_hotB(a.sav_bank, face(16, 17, 18, (list && o.slot_mode == 4) || o.latch == kVaultSaveId ? 1 : 0),
               kBSaveTag);
    p.put_hotB(a.sav_bank,
               face(19, 20, 21,
                    !any_slot() ? 2 : (list && o.slot_mode == 1) || o.latch == kVaultLoadId ? 1 : 0),
               kBLoadTag);
    p.put_hotB(a.sav_bank, face(42, 43, 42, o.panel == OptPanel::Quit || o.latch == kOptQuitId ? 1 : 0),
               kBOptQuitBtn);
    p.put_hotB(a.sav_bank, face(40, 41, 40, o.panel == OptPanel::Volume || o.latch == kOptVolumeId ? 1 : 0),
               kBOptVolBtn);
    p.put_hotB(a.sav_bank, face(57, 58, 59, o.panel == OptPanel::Cd || o.latch == kOptCdId ? 1 : 0),
               kBOptCdBtn);
    p.put_hotB(a.sav_bank,
               face(64, 65, 66, tutorial() ? 2 : o.objectives || o.latch == kOptObjectivesId ? 1 : 0),
               kBOptObjBtn);
    if (o.panel == OptPanel::Cd) {
        p.put_hotB(a.sav_bank, 46, kBOptCdBg);
        p.put_hotB(a.sav_bank, face(47, 48, 47, o.cd.random), kBOptRandom);
        p.put_hotB(a.sav_bank, face(49, 50, 49, o.cd.cont), kBOptCont);
        p.put_hotB(a.sav_bank, face(51, 52, 51, o.cd.repeat), kBOptRepeat);
        p.put_hotB(a.sav_bank, face(53, 54, 53, o.cd.game_amb), kBOptGameAmb);
        p.put_hotB(a.sav_bank, face(55, 56, 55, o.cd.iface_amb), kBOptIfaceAmb);
        // "Selection 1".."Selection 4" (Font.spr; inks (21,176,21) at
        // 640, (21,21,21) at 800 — the 800 row has no lit colour).
        static const char* const kSel[4] = {"Selection 1", "Selection 2",
                                            "Selection 3", "Selection 4"};
        for (int i = 0; i < 4; ++i) {
            const bool lit = o.cd.track_lit[static_cast<std::size_t>(i)] == 1;
            row_text(track_rect(ps, i), kSel[i],
                     pal(lit && !ps.hi ? 176 : 21));
        }
    }
    if (o.panel == OptPanel::Volume) {
        OptionsState& om = bx_.st.opt;
        sync_offsets(om, ps.hi);
        p.put_hotB(a.sav_bank, 33, kBOptVolBg);
        p.put_hotB(a.sav_bank, 44, knob_berth(kBOptSfxKnob, om.sfx_off));
        p.put_hotB(a.sav_bank, 45, knob_berth(kBOptCdKnob, om.cd_off));
        p.put_hotB(a.sav_bank, face(60, 62, 62, o.sfx_mute ? 1 : 0),
                   kBOptMuteSfx);
        p.put_hotB(a.sav_bank, face(61, 63, 63, o.cd_mute ? 1 : 0), kBOptMuteCd);
        p.put_hotB(a.sav_bank, face(67, 68, 68, o.test ? 1 : 0), kBOptTest);
    }
    if (o.panel == OptPanel::Quit) {
        p.put_hotB(a.sav_bank, 32, kBOptQuitBg);
        p.put_hotB(a.sav_bank, face(38, 39, 38, o.quit_lit == kOptQuitGameId),
                   kBOptQuitGame);
        p.put_hotB(a.sav_bank, face(36, 37, 36, o.quit_lit == kOptNewCityId),
                   kBOptNewCity);
        p.put_hotB(a.sav_bank, face(34, 35, 34, o.quit_lit == kOptRestartId),
                   kBOptRestart);
    }
    if (list) {
        p.put_hotB(a.sav_bank, 26, kBOptSlotBg);
        // Row inks (21 / 181 / 3): the hovered selectable row lit, the
        // picked row the alt face (0x5EC440).
        for (int i = 0; i < 12; ++i) {
            const WidgetRect nr = slot_name_rect(ps, i);
            const WidgetRect dr = slot_date_rect(ps, i);
            const bool pick = (o.slot_mode == 1 && slot_exists(i)) ||
                              (o.slot_mode == 4 && i < 10);
            const auto in = [&](const WidgetRect& r) {
                return mx >= static_cast<float>(r.x) &&
                       mx < static_cast<float>(r.x + r.w) &&
                       my >= static_cast<float>(r.y) &&
                       my < static_cast<float>(r.y + r.h);
            };
            const int state = st.slot_sel == i ? 2
                              : pick && (in(nr) || in(dr)) ? 1
                                                           : 0;
            const Rgba ink = pal(state == 2 ? 3 : state == 1 ? 181 : 21);
            row_text(nr, slot_label(i), ink);
            // The paper ends before the 60-pixel date hit box at 640.
            // Keep the locale's full date and the original click target.
            const std::string date = slot_date(i);
            if (a.ui_font && !date.empty()) {
                const SprFont& font = *a.ui_font;
                const int width = ps.hi ? dr.w : std::min(dr.w, ps.W(52));
                float scale = ps.ts;
                // Re-measure after shrinking: a fractional size can switch
                // between the 640 and 800 font banks.
                while (scale > 0.1f && font.text_width(date, scale) > width)
                    scale -= 0.025f;
                const int dy = (font.line_height(ps.ts) - font.line_height(scale)) / 2;
                font.draw(p.out, dr.x, dr.y + p.text_dy() + dy, date, ink, scale);
            }
        }
        if (st.slot_sel >= 0) {
            // The picked slot: the load preview plate (fr15) or the save
            // name plate (fr27), with the slot-number piece (fr n-1).
            // U13: the load pick prints the slot's name on
            // record @924 (0x703B50); the save pick's name edit (record
            // +1024, 0x703E70) prints its text, ink 21 (the record's byte
            // +8), with the "_" caret while it has the keyboard (the
            // recode's edit-box convention).
            const B kPlate{184, 141, 215, 167};
            const B kNumber{198, 150, 237, 175};
            p.put_hotB(a.sav_bank, o.slot_mode == 1 ? 15 : 27, kPlate);
            p.put_hotB(a.sav_bank, static_cast<std::size_t>(st.slot_sel),
                       kNumber);
            if (o.slot_mode == 1)
                row_text(rec_rect(ps, 196, 180, 145, 16, 231, 214, 155, 21),
                         slot_label(st.slot_sel), pal(21));
            else {
                const WidgetRect er = rec_rect(ps, 196, 180, 220, 16, 227, 214, 155, 21);
                row_text(er, st.save_name, pal(21));
                // U17: the edit's caret (0x5FA7B0) while
                // it has the keyboard: flipped every 500 ms of the book clock, a
                // 2-px bar the text's height in its ink at column x - 2 (x 0 at
                // column 0) - the recode's old fixed "_" is gone.
                if (save_name_has_keyboard(st) && a.ui_font) {
                    if (st.clock_ms > st.save_blink_ms) {
                        st.save_blink_ms = st.clock_ms + 500;
                        st.save_caret_on = !st.save_caret_on;
                    }
                    if (st.save_caret_on) {
                        const std::size_t c = std::min(st.save_caret, st.save_name.size());
                        const int cx =
                            c == 0 ? 0
                                   : a.ui_font->text_width(st.save_name.substr(0, c), ps.ts) -
                                         static_cast<int>(2.0f * ps.ts);
                        fill_rect(p.out, er.x + cx, er.y + p.text_dy(),
                                  std::max(1, static_cast<int>(2.0f * ps.ts)),
                                  a.ui_font->line_height(ps.ts), pal(21));
                    }
                }
            }
            // Accept's dead face (state 2, U13) is its normal frame 28: the
            // record +62 piece3 triple is 28 / 30 / 28.
            if (o.busy) {
                // 0x4780F0, record +304 (SaveAndLoad fr25 at the Accept
                // berth) replaces Accept / Reject while a save or load is pending.
                p.put_hotB(a.sav_bank, 25, kBOptBusy);
            } else {
                p.put_hotB(a.sav_bank, 28, kBOptAccept);
                p.put_hotB(a.sav_bank, 29, kBOptReject);
            }
        }
    }
    if (o.objectives) draw_objectives(p);
}

}  // namespace goc::game::ui::book
