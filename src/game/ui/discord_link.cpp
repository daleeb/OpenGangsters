#include "game/ui/discord_link.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <span>
#include <vector>

#include "game/pixel_font.h"
#include "game/ui/hud_style.h"

namespace goc::game::ui {

namespace {

struct Point {
    short x, y;
};

// Discord's mark in a square of 1000 x 1000: the face, then its two eyes.
constexpr Point kFace[] = {
    {847, 182}, {797, 161}, {747, 144}, {695, 130}, {643, 119}, {640, 120}, {635, 129}, {631, 137}, {626, 146},
    {622, 155}, {618, 164}, {614, 173}, {576, 168}, {538, 165}, {499, 164}, {461, 165}, {423, 168}, {386, 173},
    {382, 164}, {378, 155}, {374, 146}, {369, 137}, {365, 129}, {360, 120}, {357, 119}, {304, 130}, {253, 144},
    {202, 161}, {153, 182}, {152, 183}, {95, 280}, {52, 375}, {23, 470}, {6, 565}, {0, 659}, {4, 752},
    {5, 755}, {48, 784}, {90, 810}, {132, 832}, {173, 851}, {214, 867}, {255, 881}, {259, 880}, {268, 867},
    {277, 853}, {286, 839}, {294, 825}, {302, 811}, {310, 797}, {308, 792}, {295, 787}, {281, 781}, {268, 775},
    {255, 769}, {243, 762}, {230, 755}, {230, 750}, {232, 748}, {235, 746}, {238, 744}, {240, 742}, {243, 740},
    {245, 738}, {248, 737}, {331, 768}, {415, 787}, {500, 793}, {585, 787}, {669, 768}, {751, 737}, {754, 738},
    {757, 740}, {759, 742}, {762, 744}, {764, 746}, {767, 748}, {770, 750}, {769, 755}, {751, 766}, {731, 775},
    {712, 784}, {691, 792}, {690, 797}, {697, 811}, {705, 825}, {714, 839}, {723, 853}, {731, 867}, {741, 880},
    {744, 881}, {785, 867}, {826, 851}, {868, 832}, {910, 810}, {952, 784}, {994, 755}, {996, 752},
    {1000, 647}, {992, 546}, {972, 449}, {941, 357}, {899, 268}, {848, 183}};
constexpr Point kEyeL[] = {
    {334, 639}, {310, 635}, {289, 625}, {271, 609}, {257, 589}, {248, 565}, {244, 538}, {247, 511}, {256, 487},
    {270, 467}, {289, 451}, {310, 441}, {334, 437}, {358, 441}, {380, 451}, {398, 467}, {412, 487}, {421, 511},
    {424, 538}, {421, 565}, {412, 589}, {398, 609}, {380, 625}, {358, 635}};
constexpr Point kEyeR[] = {
    {666, 639}, {643, 635}, {621, 625}, {603, 609}, {589, 589}, {580, 565}, {577, 538}, {580, 511}, {589, 487},
    {603, 467}, {621, 451}, {642, 441}, {666, 437}, {691, 441}, {712, 451}, {731, 467}, {745, 487}, {753, 511},
    {756, 538}, {753, 565}, {744, 589}, {730, 609}, {712, 625}, {691, 635}};

constexpr int kTop = 438, kBadgeW = 26, kBadgeH = 20, kMarkW = 18, kGap = 6;   // design px of the 640x480 page

// Fills the outlines (a hole = an outline inside another) placed in the box, four samples each way per pixel.
void fill_outline(present::Framebuffer& fb, std::initializer_list<std::span<const Point>> outlines, float bx, float by,
                  float w, float h, assets::Rgba c) {
    constexpr int kSub = 4;
    const int x0 = std::max(0, static_cast<int>(std::floor(bx))), x1 = std::min(fb.w, static_cast<int>(std::ceil(bx + w)));
    const int y0 = std::max(0, static_cast<int>(std::floor(by))), y1 = std::min(fb.h, static_cast<int>(std::ceil(by + h)));
    if (x1 <= x0) return;
    std::vector<int> covered(static_cast<std::size_t>(x1 - x0));
    std::vector<float> cuts;
    for (int y = y0; y < y1; ++y) {
        std::fill(covered.begin(), covered.end(), 0);
        for (int s = 0; s < kSub; ++s) {
            const float sy = static_cast<float>(y) + (static_cast<float>(s) + 0.5f) / kSub;
            cuts.clear();
            for (const auto& o : outlines)
                for (std::size_t i = 0; i < o.size(); ++i) {
                    const Point &p = o[i], &q = o[(i + 1) % o.size()];
                    const float py = by + h * p.y / 1000.0f, qy = by + h * q.y / 1000.0f;
                    if ((py <= sy) == (qy <= sy)) continue;
                    cuts.push_back(bx + w * (p.x + static_cast<float>(q.x - p.x) * (sy - py) / (qy - py)) / 1000.0f);
                }
            std::sort(cuts.begin(), cuts.end());
            for (std::size_t k = 0; k + 1 < cuts.size(); k += 2)
                for (int x = std::max(x0, static_cast<int>(cuts[k])); x < x1 && static_cast<float>(x) < cuts[k + 1]; ++x)
                    for (int t = 0; t < kSub; ++t) {
                        const float sx = static_cast<float>(x) + (static_cast<float>(t) + 0.5f) / kSub;
                        covered[static_cast<std::size_t>(x - x0)] += sx >= cuts[k] && sx < cuts[k + 1];
                    }
        }
        for (int x = x0; x < x1; ++x) {
            const int n = covered[static_cast<std::size_t>(x - x0)];
            if (n == 0) continue;
            assets::Rgba& d = fb.px[static_cast<std::size_t>(y) * fb.w + x];
            const auto mix = [n](std::uint8_t from, std::uint8_t to) {
                return static_cast<std::uint8_t>(from + (to - from) * n / (kSub * kSub));
            };
            d = {mix(d.r, c.r), mix(d.g, c.g), mix(d.b, c.b), 255};
        }
    }
}

// The badge behind the mark: a rectangle with round corners, as an outline in the same square.
std::array<Point, 32> badge_outline() {
    std::array<Point, 32> out{};
    constexpr float kRx = 190.0f, kRy = kRx * kBadgeW / kBadgeH;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const std::size_t corner = i / 8;   // right bottom, left bottom, left top, right top
        const float a = (static_cast<float>(corner) + static_cast<float>(i % 8) / 7.0f) * 1.5707964f;
        const float cx = corner == 0 || corner == 3 ? 1000.0f - kRx : kRx, cy = corner < 2 ? 1000.0f - kRy : kRy;
        out[i] = {static_cast<short>(std::lround(cx + kRx * std::cos(a))), static_cast<short>(std::lround(cy + kRy * std::sin(a)))};
    }
    return out;
}

}  // namespace

WidgetRect discord_link_rect(const PageSpace& ps, const SprFont* font) {
    const int w = ps.W(kBadgeW) + (font ? ps.W(kGap) + font->text_width(kDiscordLabel, ps.s) : 0);
    return {ps.X(320) - w / 2, ps.Y(kTop), w, ps.W(kBadgeH)};
}

void draw_discord_link(present::Framebuffer& fb, const PageSpace& ps, const SprFont* font, const WidgetRect& r,
                       bool hover, bool pressed) {
    const int off = hover ? ps.W(2) : 0, x = r.x + off, y = r.y + off;
    const float px = static_cast<float>(ps.W(1000)) / 1000.0f;   // one design pixel (ps.s is the font's scale)
    const float bw = kBadgeW * px, bh = kBadgeH * px, mw = kMarkW * px;
    static const auto badge = badge_outline();
    fill_outline(fb, {badge}, static_cast<float>(x), static_cast<float>(y), bw, bh,
                 pressed ? assets::Rgba{62, 71, 170, 255} : assets::Rgba{88, 101, 242, 255});
    fill_outline(fb, {kFace, kEyeL, kEyeR}, static_cast<float>(x) + (bw - mw) / 2, static_cast<float>(y) + (bh - mw) / 2,
                 mw, mw, assets::Rgba{255, 255, 255, 255});
    if (!font) return;
    const int tx = x + ps.W(kBadgeW) + ps.W(kGap), ty = y + (r.h - font->line_height(ps.s)) / 2, sh = std::max(1, ps.W(1));
    font->draw(fb, tx + sh, ty + sh, kDiscordLabel, assets::Rgba{0, 0, 0, 255}, ps.s);   // the art is busy here
    font->draw(fb, tx, ty, kDiscordLabel, hover ? kGold : kWhite, ps.s);
}

}  // namespace goc::game::ui
