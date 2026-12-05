// Person chips - the street-view name label for player-gang
// members (register-B surface; ui_PersonNameLabel_Build 0x70E340 +
// 0x68EA80).
//
// Retail model: a two-line chip (fill palette 253, rule 213, ink 134 -
// the plan-view tooltip chip family) over the person's head; line 1 =
// the forename (vt+0x70), line 2 = the surname (vt+0x74) with a glyph
// appended as "%s %c" for player-gang persons (tags 28/29/31, player
// colour) when the glyph is not the space. 0x68EA80 switches on
// person byte +0xC4 (0068EA80: `mov al, [ecx+0C4h]` @0x68EA82), the
// CARRIED WEAPON that Hood_SetWeapon 0x6F9970 stores (Entity::weapon), not
// an order or goal byte: the chip shows his gun. The glyph codes are FONT
// glyphs, TextFont.spr frames 23..29: 10 twin pistols -> 23, 3 tommy -> 24,
// 1 rifle -> 25, 2 shotgun -> 26, 9 pistol -> 27, 4 -> 28 (club art), 11 ->
// 29 (knife art), default (unarmed, 5-8, others) -> 32 (space, no glyph).
// A dead man's +0xC4 is zeroed by the Die (0x6F84B0), so he has none.
//
// LIFE ("Street person labels"): a label is not a standing
// overlay. The street view keeps a list of them (view +0x1D0, one 16-byte
// record per labelled person) that only three triggers fill - a press on a
// drawn person (0x708470), the 1-8 team keys (0x709380) and the release of
// a drag box (0x70DC10) - and one deadline empties: every trigger writes
// view +0x174 = GetTickCount() + 4000 and the update drops the whole list
// once it has passed (0x709380 L119). 0x70E160 paints the list.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace goc::game::ui {

// One entry of the street view's label list (the retail 16-byte record:
// +0 the built surface, +4/+6 the painted x/y, +8/+9 w/h, +0xC the person).
struct PersonLabel {
    std::size_t ent = 0;        // the person's entity index (+0xC)
    std::uint32_t id = 0;       // his id when labelled (a reused slot drops out)
    // The two lines, built once like the retail surface (0x70E340 runs at the
    // trigger; nothing re-reads the names or the glyph while it shows).
    std::string line1, line2;
    // The rect it was last painted at, framebuffer px (0x70E160 stores it
    // back for the press test of 0x708470); w == 0 = not painted.
    int x = 0, y = 0, w = 0, h = 0;
    // The last draw painted this rect (an unpainted label - the zoom gate, off
    // screen - takes no press).
    bool painted = false;
};

// view +0x174: every trigger arms GetTickCount() + 4000.
inline constexpr double kLabelSeconds = 4.0;
// 0x70DC10 L200: the drag box stops after 30 hits.
inline constexpr int kLabelBoxCap = 30;
// 0x70E160: left = x - (w >> 1), top = y - h - 40, (x, y) the
// person's map point through 0x7380D0.
inline constexpr int kLabelLift = 40;
// 0x7380D0 puts a map point 38 px above the compose's plot line for the
// same person: the view's y is (wy - wx) / 2 - 48 - scrollY, the compose
// plots 32 * (e6 - 2) + ((subY - subX) >> 1) + 0x35 against scrollY - 1
// (0x5C5400 step 3), i.e. (wy - wx) / 2 - 11 - scrollY + 1.
inline constexpr int kPlotToMapPoint = 38;

inline constexpr unsigned char kGlyphTwinPistols = 23;   // weapon 10
inline constexpr unsigned char kGlyphTommy = 24;         // weapon 3
inline constexpr unsigned char kGlyphRifle = 25;         // weapon 1
inline constexpr unsigned char kGlyphShotgun = 26;       // weapon 2
inline constexpr unsigned char kGlyphPistol = 27;        // weapon 9
inline constexpr unsigned char kGlyphWeapon4 = 28;       // weapon 4 (club art)
inline constexpr unsigned char kGlyphWeapon11 = 29;      // weapon 11 (knife art)
inline constexpr unsigned char kGlyphNone = 32;

// The retail 0x68EA80 switch over the carried-weapon byte (+0xC4).
inline constexpr unsigned char weapon_glyph(int weapon_code) {
    switch (weapon_code) {
        case 1: return kGlyphRifle;
        case 2: return kGlyphShotgun;
        case 3: return kGlyphTommy;
        case 4: return kGlyphWeapon4;
        case 9: return kGlyphPistol;
        case 10: return kGlyphTwinPistols;
        case 11: return kGlyphWeapon11;
        default: return kGlyphNone;
    }
}

// Chip metrics (0x70E340): w = max(line widths)+6, h = 2*lineH+6, text
// inset (3,3) / (3, lineH+3), the wider line centred.
inline constexpr int chip_w(int w1, int w2) {
    return (w1 > w2 ? w1 : w2) + 6;
}
inline constexpr int chip_h(int line_h) { return 2 * line_h + 6; }

}  // namespace goc::game::ui
