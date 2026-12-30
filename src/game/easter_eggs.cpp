#include "game/easter_eggs.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <sstream>

#include "core/sim/world.h"
#include "game/app_assets.h"
#include "game/settings.h"

namespace goc::game {
namespace {

using core::CharacterId;

constexpr const char* kKey = "EASTER_EGGS";
constexpr std::uint32_t kAllSecrets = (1u << kSecrets) - 1;
constexpr std::uint64_t kAllHoods = (std::uint64_t{1} << core::kTemplates) - 1;
constexpr std::uint32_t bit(Secret s) { return 1u << static_cast<int>(s); }

void found(Discoveries& d, Secret s) {
    if (d.has(s)) return;
    d.found |= bit(s);
    std::printf("[eggs] found: %s\n", secret_text(s).title);
}

}  // namespace

const SecretText& secret_text(Secret s) {
    static constexpr std::array<SecretText, kSecrets> kTexts{{
        {"The Chairman", "Only a true kingpin can attract the attention of this legend.", "Win a full-length game.",
         "A gang leader"},
        {"A Million Reasons", "Some gentlemen only associate with millionaires.",
         "Have a gang that is worth $1,000,000.", "A gang leader"},
        {"Last Gang Standing", "Whoever laughs last wants nobody left to laugh along.",
         "Wipe out all three rival gangs in one game.", "A gang leader"},
        {"Playing with Fire", "Somebody in this town likes the smell of smoke.",
         "Carry out 25 arson orders, over all your games.", "A gang leader"},
        {"Made Man", "The greats of the trade only talk to their own kind.",
         "Take one of the first five places in the Hall of Fame.", "Eleven gang leaders"},
        {"The Untouchables", "Know them all, and they come when you call.",
         "Have each of the forty legendary hoods in your gang once.", "Three of them in your gang on the first day"},
        {"A Little Help", "Money makes the world go round. This town has a song for it.",
         "Type the original's money cheat.", "Its story"},
    }};
    return kTexts[std::min(static_cast<std::size_t>(s), kSecrets - 1)];
}

CharacterId secret_leader(Secret s) {
    switch (s) {
        case Secret::Lucky: return core::kLucky;
        case Secret::Diamonds: return core::kDiamonds;
        case Secret::Joker: return core::kJoker;
        case Secret::Bones: return core::kBones;
        default: return 0;
    }
}

std::optional<Secret> secret_of(CharacterId leader) {
    if (core::is_historical(leader)) return Secret::Historical;
    for (const Secret s : {Secret::Lucky, Secret::Diamonds, Secret::Joker, Secret::Bones})
        if (secret_leader(s) == leader) return s;
    return std::nullopt;
}

// What the files say is told as such; the rest is common knowledge about these people.
const char* character_story(CharacterId who) {
    switch (who) {
        case core::kLucky:
            return "Ian Livingstone was the chairman of Eidos, which published the game in 1998. Its makers gave him a "
                   "photograph and a name of his own, and the best skills in the city. He is for hire in Gold Rush, Open "
                   "Season and Ricochet, and then the paper says: LUCKY'S IN TOWN!";
        case core::kDiamonds:
            return "Charles Cornwall was the chief executive of Eidos, which published the game in 1998. He too has a "
                   "photograph and a name of his own. He is for hire in Fat Chance, Industrial, Open Season and Surrounded. "
                   "No paper ever mentioned him.";
        case core::kJoker:
            return "A note in the file calls her NOT QUITE SO SUPERHOOD: eight of her ten skills are the highest there "
                   "are. The file says she is a woman and gives her a man's head, so the original shows a man. Here she "
                   "leads with one of the original's own women's portraits.";
        case core::kBones:
            return "A note in the file calls him TORCHING LIEUTENANT: organisation, arson and stealth are the highest "
                   "there are. Some see a famous archaeologist in his name. The file does not say.";
        case 101: return "Boss of the Chicago Outfit from 1925. In the end it was his taxes: he went to prison in 1931.";
        case 102: return "He ended the old order in New York in 1931, and the five families got a commission in its place.";
        case 103: return "He built up the Chicago Outfit and handed it to Capone in 1925, after he had been shot.";
        case 104: return "A boss in Brooklyn, and once Capone's employer. He was shot at the wheel of his car in 1928.";
        case 105: return "Florist, and head of Chicago's North Side Gang. He was shot in his flower shop in 1924.";
        case 106: return "He took over the North Side Gang from O'Banion, and was shot in 1926.";
        case 107: return "He led the North Side Gang in 1929, when seven men were shot in its garage on St Valentine's "
                         "Day. He was not there.";
        case 108: return "One of New York's five families still has his name. He became its boss in 1957.";
        case 109: return "Beer and numbers in New York. He was born Arthur Flegenheimer, and was shot in Newark in 1935.";
        case 110: return "One of the six brothers who ran Chicago's Little Italy. He was shot in 1925.";
        case 111: return "The strongest boss in New York, until he was shot in a Coney Island restaurant in 1931.";
        default: return "";
    }
}

const char* secret_story(Secret s) {
    switch (s) {
        case Secret::Historical:
            return "The original fills its Hall of Fame with eleven real gangsters, names and faces, from "
                   "Data\\DefaultHST.xtx. It never let anybody play them. The file has no skills for them: as "
                   "leaders they have your own leader's.";
        case Secret::Crew:
            return "The forty legendary hoods are written by hand in Data\\Hoods.xtx. Everybody else for hire is made "
                   "up by the game.";
        case Secret::Hanson:
            return "Type I LOVE HANSON in capital letters while you watch the street, and your safe holds $50,000. Not "
                   "$50,000 more: whatever was in it is gone. Hanson had their big hit in 1997, the year before the "
                   "game came out. A second cheat, D+A+R+T, is often named. The original program has no such thing.";
        default: return character_story(secret_leader(s));
    }
}

// ---- what was found --------------------------------------------------------------------------------------

namespace {
Discoveries parse(const std::string& text) {
    Discoveries d;
    std::istringstream in(text);
    int version = 0;
    if (!(in >> version >> d.found >> d.told >> d.hoods >> d.fires >> d.fire_game >> d.fire_tick) || version != 1) return {};
    d.found &= kAllSecrets;
    d.told &= d.found;
    d.hoods &= kAllHoods;
    d.fires = std::clamp(d.fires, 0, kFiresWanted);
    return d;
}

std::string text_of(const Discoveries& d) {
    std::ostringstream out;
    out << 1 << ' ' << d.found << ' ' << d.told << ' ' << d.hoods << ' ' << d.fires << ' ' << d.fire_game << ' '
        << d.fire_tick;
    return out.str();
}
}  // namespace

Discoveries Discoveries::read(const Settings& s) { return parse(s.get_str(kKey, {})); }

void Discoveries::write(Settings& s) const {
    if (s.get_str(kKey, {}) != text_of(*this)) s.set_str(kKey, text_of(*this));
}

void Discoveries::keep(Settings& s) const {
    if (s.get_str(kKey, {}) == text_of(*this)) return;
    Discoveries d = *this;
    const Discoveries other = parse(s.stored(kKey, {}));
    d.found |= other.found;
    d.told |= other.told;
    d.hoods |= other.hoods;
    if (other.fires > d.fires) {
        d.fires = other.fires;
        d.fire_game = other.fire_game;
        d.fire_tick = other.fire_tick;
    }
    d.write(s);
}

int Discoveries::hoods_met() const { return std::popcount(hoods); }
int Discoveries::all() const { return std::popcount(found) + hoods_met(); }

bool Discoveries::may_lead(CharacterId who) const {
    const std::optional<Secret> s = secret_of(who);
    return who == 0 || (s && has(*s));
}

std::optional<Secret> secret_in_the_news(const Settings& s) {
    const std::uint32_t news = [&] { const Discoveries d = Discoveries::read(s); return d.found & ~d.told; }();
    return news == 0 ? std::nullopt : std::optional(static_cast<Secret>(std::countr_zero(news)));
}

void secret_was_in_the_news(Settings& s, Secret what) {
    Discoveries d = Discoveries::read(s);
    d.told |= bit(what) & d.found;
    d.keep(s);
}

// ---- the game that is played -----------------------------------------------------------------------------

bool goals_count(const core::World& w, bool match) {
    if (match || w.tutorial() || w.cheated()) return false;
    const core::CustomGame* c = w.custom_game();
    if (!c) return true;
    if (c->rules.elite_hoods || c->rules.rival_changes()) return false;
    if (!c->files.empty() || !c->rules.amounts().empty() || c->crew != decltype(c->crew){}) return false;
    return std::ranges::all_of(core::rule_defs(), [&](const core::RuleDef& r) {
        // Older saves use Classic to reproduce the original placement of headquarters.
        if (r.id == core::Rule::HqSpacing && c->rules.get(r.id) == 0) return true;
        return c->rules.is_stock(r.id) || r.page == core::RulePage::Eggs || r.id == core::Rule::FixOriginalBugs;
    });
}

void EggWatch::look(Settings& s, const core::World& w, const data::HoodsTable* hoods, bool match) {
    const int g = w.local_gang();
    if (g < 0 || static_cast<std::size_t>(g) >= w.gangs().size()) return;
    Discoveries d = Discoveries::read(s);
    // The forty. A mod can write other people into the table; those are not they.
    const core::CustomGame* c = w.custom_game();
    if (hoods && !w.tutorial() && (!c || c->files.empty()) && d.hoods != kAllHoods) {
        const std::size_t boss = w.designated_boss_index1(static_cast<std::size_t>(g));
        const auto& all = w.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const core::Entity& e = all[i];
            if (e.kind != core::EntityKind::Person || !e.alive || e.gang != g || i + 1 == boss) continue;
            for (std::size_t r = 0; r < hoods->size() && r < core::kTemplates; ++r)
                if (!d.met(r) && core::is_of_record(e, hoods->record(r))) {
                    d.hoods |= std::uint64_t{1} << r;
                    std::printf("[eggs] legendary hood %zu of the file: %d of %zu\n", r + 1, d.hoods_met(), core::kTemplates);
                }
        }
        if (d.hoods == kAllHoods) found(d, Secret::Crew);
    }
    // Arson. The world counts from its own start.
    const int fires = w.arsons_done();
    const int fresh = fires - std::min(fires, fires_seen_);
    fires_seen_ = fires;
    const bool again = d.fire_game == w.career_stamp() && w.sim_ticks() <= d.fire_tick;
    if (fresh > 0 && !again && goals_count(w, match)) {
        d.fires = std::min(d.fires + fresh, kFiresWanted);
        d.fire_game = w.career_stamp();
        d.fire_tick = w.sim_ticks();
        if (d.fires == kFiresWanted) found(d, Secret::Bones);
    }
    d.keep(s);
}

void EggWatch::look_at_week(Settings& s, const core::World& w, bool match) {
    const int g = w.local_gang();
    if (g < 0 || static_cast<std::size_t>(g) >= w.gangs().size() || !goals_count(w, match)) return;
    Discoveries d = Discoveries::read(s);
    const core::Outcome end = w.outcome_for(g);
    // Type 0 is the original's full game: the others end at a number of blocks, dollars or weeks.
    if (w.victory().type == 0 && core::outcome_is_win(end)) found(d, Secret::Lucky);
    if (end == core::Outcome::WinEliminate && w.gangs().size() >= 4) found(d, Secret::Joker);
    // 0x6DD2A0, the figure the paper's own "$1,000,000" story goes by: cash, goods, cars and businesses.
    if (w.gang_wealth_rating(static_cast<std::size_t>(g)) >= kMillion) found(d, Secret::Diamonds);
    d.keep(s);
}

void EggWatch::look_at_hall(Settings& s, const std::vector<HofRecord>& rows) {
    Discoveries d = Discoveries::read(s);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].is_default || rows[i].first.empty()) continue;   // the file's own men, and an empty place
        if (!rows[i].goals_count) continue;
        if (i < static_cast<std::size_t>(kHallPlace)) found(d, Secret::Historical);
        if (rows[i].wealth >= kMillion) found(d, Secret::Diamonds);
    }
    d.keep(s);
}

void EggWatch::cheat_used(Settings& s) {
    Discoveries d = Discoveries::read(s);
    found(d, Secret::Hanson);
    d.keep(s);
}

// ---- who they are ----------------------------------------------------------------------------------------

std::optional<Character> character(const AppAssets& a, CharacterId who, bool leads) {
    Character c;
    c.person.kind = core::EntityKind::Person;
    c.person.raw_tag = 29;
    if (core::is_historical(who)) {
        const std::size_t at = who - core::kFirstHistorical;
        if (at >= a.historical.size()) return std::nullopt;
        const core::HistoricalPerson& p = a.historical[at];
        c.name = {p.first, p.nick, p.last};
        c.person.gender = p.female ? 2 : 1;
        c.person.ethnic = static_cast<std::uint8_t>(p.ethnic);
        c.person.face_bits = p.face & 0x7FFFu;
    } else {
        c.record = core::character_record(who, a.hoods_table ? &*a.hoods_table : nullptr);
        const auto name = c.record ? core::record_name(*c.record, a.names_dat ? &*a.names_dat : nullptr) : std::nullopt;
        if (!name) return std::nullopt;
        c.name = *name;
        core::give_record_identity(c.person, *c.record);
        c.person.hoods_txt = true;
        if (leads && c.record->gender != 0 && a.heads_cat && c.record->ethnic < a.heads_cat->categories().size()) {
            const auto& women = a.heads_cat->categories()[c.record->ethnic].female_heads;
            if (!women.empty() && std::ranges::find(women, c.record->head) == women.end())
                c.person.face_bits = static_cast<std::uint32_t>(women.front()) & 0x3Fu;
        }
    }
    c.person.name_first = c.name.first;
    c.person.name_nick = c.name.nick;
    c.person.name_last = c.name.last;
    return c;
}

}  // namespace goc::game
