// The newspaper's section (inner-tab) stories that need the
// closed week's sim records: 0x596640's type-6 passes (rows b
// and h), with the shared text helpers of (the 0x596490
// recase, the 0x5955D0 location line and the generators' name forms).
// The politics / law rows that read live state (the race poll 0x599780,
// the 15..17 campaign stories, the race begin 0x59B7B0, the FBI dismissal
// 0x59B9C0, the crackdown 0x599520) are composed by the paper itself
// (game/ui/newspaper.cpp) — they need no saved record.
#include <cstdio>
#include <string>

#include "core/sim/business_rows.h"
#include "core/sim/person_identity.h"
#include "core/sim/world.h"

namespace goc::core {

namespace {

bool news_upper(unsigned char c) {
    return (c >= 0x41 && c <= 0x5A) || (c >= 0xC0 && c <= 0xD6) ||
           (c >= 0xD8 && c <= 0xDE);
}

// T1: the generators' name triple, 0x59A510: vt+0x70 forename, vt+0x74
// surname and 0x406D5C(+0x70, .., 3, ..) the nickname (person_name_parts). Without name
// pools, the id-keyed fallback with the forename as the nickname, as before.
void news_name_triple(const data::NamesDat* names, const Entity& e, std::string& first,
                      std::string& nick, std::string& last) {
    PersonName pn;
    if (person_name_parts(names, e, pn) && !pn.first.empty()) {
        first = pn.first;
        nick = pn.nick.empty() ? pn.first : pn.nick;
        last = pn.sur;
        return;
    }
    person_display_parts(names, e.id, first, last);   // The two cells, no split
    nick = first;
}

}  // namespace

// 0x596490, byte for byte: `lower` starts set, and is cleared when the
// first two chars are both capitals (the leading word keeps its capital).
// A capital is lowered while `lower` is set; otherwise it is kept and sets
// `lower`. Space / '.' / ',' / '-' clear `lower` (the next capital starts a
// word). Every other byte leaves it alone.
std::string World::news_recase(std::string s) {
    bool lower = true;
    if (s.size() > 1 && news_upper(static_cast<unsigned char>(s[0])) &&
        news_upper(static_cast<unsigned char>(s[1])))
        lower = false;
    for (char& ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        if (news_upper(u)) {
            if (lower)
                ch = static_cast<char>(u + 32);
            else
                lower = true;
        } else if (ch == ' ' || ch == '.' || ch == ',' || ch == '-') {
            lower = false;
        }
    }
    return s;
}

// 0x5955D0 0x5954E0 a type-2 cell (a part answers its master's
// type and known bit, 0x6B79A0 / 0x6B7820) the local gang (city+0x505) does not know
// (vt+0x90 = 0x5256A0) is located and named by its link tile (+0x56 / +0x58, the point's own
// cell). A link still -1 / -1 stays (-1, -1). Returns false when the cell is missing
// (retail reads through null: GUARD, the point is left alone).
bool World::news_redirect_point(int& fc, int& fr) const {
    if (!grid_ || fc < 0 || fr < 0) return false;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    if (!c) return false;
    const Cell* t = c;
    if (c->cls == CellClass::BusinessB && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        t = grid_->at(c->master_col, c->master_row);
    if (!t || t->type != 2) return true;
    const int human = news_viewer();
    if (human >= 0 && t->known_to(human)) return true;
    if (!c->premises || c->premises->tile_col == 0xFFFF) { fc = fr = -1; return true; }
    fc = static_cast<std::int16_t>(c->premises->tile_col);
    fr = static_cast<std::int16_t>(c->premises->tile_row);
    return true;
}

// 0x5955D0: the redirect above, the clamped street composer 0x70A8A0 (street_title_text:
// the park zones 0x3E..0x43), the 0x596490 recase, then ONE case-sensitive "the " -> "at
// the " test (the second and third strncmp are dead copies of the first).
std::string World::news_location_l1(int fine_col, int fine_row) const {
    news_redirect_point(fine_col, fine_row);
    std::string s = news_recase(street_title_text(fine_col, fine_row));
    if (s.compare(0, 4, "the ") == 0) s = "at " + s;
    return s;
}

std::string World::news_person_name(std::uint32_t index1) const {
    const auto& all = entities_.all();
    if (index1 == 0 || index1 > all.size()) return std::string();
    const Entity& e = all[index1 - 1];
    // The gang command (0x43AB60 type 30: byte0 bit 7, the stored name
    // strings) prints his command triple, not upper-cased.
    for (std::size_t g = 0; g < gang_slots(); ++g)
        if (news_week_bosses_[g] == index1 ||
            (g < gang_boss_index1_.size() && gang_boss_index1_[g] == index1)) {
            std::string first, nick, last;
            // The command's own strings (a start identity 0x669210 wrote them) win
            // over the authored triple; the file's stand-in prints only while they are empty.
            if (index1 == news_authored_boss1_[g] && e.name_first.empty() &&
                e.name_last.empty() &&
                !(news_boss_names_[g][0].empty() &&
                  news_boss_names_[g][2].empty())) {
                first = news_boss_names_[g][0];
                nick = news_boss_names_[g][1];
                last = news_boss_names_[g][2];
            } else {
                news_name_triple(names_, e, first, nick, last);   // T1: retail's getters
            }
            return first + " `" + nick + "' " + last;
        }
    std::string first, nick, last;   // T1: retail's getters (0x59A510)
    news_name_triple(names_, e, first, nick, last);
    if (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31) {
        // detail+0xC bit 0x8000 set, byte0 >= 0: First `Nick' Last.
        return first + " `" + nick + "' " + last;
    }
    return last.empty() ? first : first + " " + last;   // "%s %s"
}

std::string World::news_person_name_plain(std::uint32_t index1) const {
    const auto& all = entities_.all();
    if (index1 == 0 || index1 > all.size()) return std::string();
    std::string first, nick, last;
    news_name_triple(names_, all[index1 - 1], first, nick, last);
    return first + " " + last;   // 0x597171-0x597197
}

std::string World::city_hall_name() const {
    if (politics_.mayor_person_index1 != 0) return news_person_name_plain(politics_.mayor_person_index1);
    std::string first, last;
    return official_name(kOfficialMayor, first, last) ? first + " " + last : std::string();
}

std::string World::news_command_display_name(std::size_t g) const {
    const std::uint32_t b1 =
        g < gang_boss_index1_.size() ? gang_boss_index1_[g] : 0;
    if (b1 != 0) return news_person_name(b1);
    return g < gangs_.size() ? gangs_[g].name : std::string();
}

// 0x596640: if the week booked any type-6 record the
// header goes first, then pass 1 prints the command deaths (byte0 bit 7)
// and pass 2 the rest (its own header is guarded by the cat-6 count, so it
// never prints twice). Each line is 0x59A510's list item:
//   the death cell not a building (GetType outside 1..10):
//       "%s, killed in the incident %s"            (name, L1)
//   else by the record's cause char:
//       0 "%s, killed in the explosion %s %s"      (name, L2, L1)
//       1 "%s, killed in the fire %s %s"
//       2 "%s, killed in the incident %s %s"
// L2 = 0x5954E0(cell, style 2) (059/005954E0.txt): a type-2 cell the local gang
// does not know is redirected to its front tile (+0x56), then the razed-names
// memo 0x406F64 = 0x668A30, else the cell's vt+0xFC(2). That slot is
// 0x407270 = 0x526A40 on every building vtable (0x77FF68, 0x77F710, 0x781600,
// 0x781B58, 0x7801B0, read from the exe), the only cells this format prints:
// news_context_line. Closed as
// retail (lane gaps1to1 r2); the old "L2 prints empty" note was stale.
void World::run_weekly_news_deaths() {
    news_death_lines_.clear();
    for (SeatPaper& p : all_gangs(seat_paper_)) p.death.clear();
    const auto& book = telemetry_.wk_death_book;
    const auto& all = entities_.all();
    if (book.empty()) return;
    news_push(news_death_lines_, &SeatPaper::death, [] {
        return std::string("The following people lost their lives in the previous week");
    });
    const auto is_command = [&](std::uint32_t i1) {
        for (std::size_t g = 0; g < gang_slots(); ++g)
            if (news_week_bosses_[g] == i1) return true;
        return false;
    };
    char buf[400];
    for (const bool pass_commands : {true, false})
        for (const DeathNote& d : book) {
            if (d.index1 == 0 || d.index1 > all.size()) continue;
            if (is_command(d.index1) != pass_commands) continue;
            news_push(news_death_lines_, &SeatPaper::death, [&]() -> std::string {
            const std::string who = news_person_name(d.index1);
            // The cell of the record (0x43AB60), not the corpse's.
            const int dcol = d.col, drow = d.row;
            const std::string l1 = news_location_l1(dcol, drow);
            const std::string l2 = news_context_line(dcol, drow, 2);
            const Cell* c = grid_ ? grid_->at(static_cast<std::uint32_t>(dcol),
                                              static_cast<std::uint32_t>(drow))
                                  : nullptr;
            const int t = c ? static_cast<std::int8_t>(c->type) : 0;
            if (t < 1 || t >= 11) {
                std::snprintf(buf, sizeof(buf), "%s, killed in the incident %s",
                              who.c_str(), l1.c_str());
            } else {
                const char* fmt =
                    d.cause == 0   ? "%s, killed in the explosion %s %s"
                    : d.cause == 1 ? "%s, killed in the fire %s %s"
                                   : "%s, killed in the incident %s %s";
                std::snprintf(buf, sizeof(buf), fmt, who.c_str(), l2.c_str(),
                              l1.c_str());
            }
            return buf;
            });
        }
}

// 0x526A40 by cell type: 1 the empty-land row, 2 the illegal table (+84), 3
// the business kind (vt+300), 6 warehouse, 7 the charity row by sub-kind, 8
// the municipal row, 9 / 10 the residential rows. The five strings are
// the FILE's columns (0x46DA80 reads them into the row +0x20..+0x30; they are
// not the mechanical "A/An X" / "the X" / ... forms on Diamond Merchant, Optometrist,
// Fabricators, Radio Station, Empty Land, F.B.I. Headquarters, US Post, Cafe,
// Whorehouse), and types 4 and 5 (and anything else outside the jump table) answer the
// literal "Unknown" (@0x526A50 default case, 0x526A40). 0x5954E0 first redirects
// a type-2 cell the local gang does not know to its linked front tile; the
// razed-names memo 0x668A30 is answered first (GAPBOOK, razed_texts_).
// CHOICE (named): where a table is not installed (the headless tests that wire only
// Economics) or a grammar column is empty, the old mechanical form is kept.
std::string World::news_context_line(int fine_col, int fine_row,
                                     int style) const {
    if (!news_redirect_point(fine_col, fine_row)) return {};
    // GAPBOOK: 0x5954E0 L46 asks 0x668A30 first - a razed building's
    // record at the point answers its phrase `style` (record +8 + 4 style); else vt+0xFC.
    if (fine_col >= 0 && fine_row >= 0 && style >= 0 && style <= 4) {
        const std::uint32_t key =
            (static_cast<std::uint32_t>(fine_col) << 16) | static_cast<std::uint32_t>(fine_row);
        for (const RazedText& r : razed_texts_)
            if (r.key == key) return r.phrase[static_cast<std::size_t>(style)];
    }
    return news_cell_name(fine_col, fine_row, style);
}

// 0x526A40 on the cell at the point with no redirect: 0x596640 L1022's direct vt+0xFC(1).
std::string World::news_cell_name(int fine_col, int fine_row, int style) const {
    if (!grid_ || fine_col < 0 || fine_row < 0) return {};
    const Cell* c = grid_->at(static_cast<std::uint32_t>(fine_col),
                              static_cast<std::uint32_t>(fine_row));
    if (!c) return {};
    if (c->master_col != 0xFFFF && c->master_row != 0xFFFF)
        if (const Cell* m = grid_->at(c->master_col, c->master_row)) c = m;
    const int t = static_cast<std::int8_t>(c->type);
    if (t < 1 || t >= 11) return {};
    if (style < 0 || style > 4) return {};
    if (t == 4 || t == 5) return "Unknown";   // 0x526A40
    if (!economics_) return {};
    const BusinessRows rows = BusinessRows::of(*economics_);
    const int row = rows.row_of(*grid_, *c);
    const std::string name = rows.name_of(*economics_, row);
    if (name.empty()) return {};
    // The file's own column (0x46DA80 +0x20 + 4*style).
    const std::string* file = nullptr;
    if (row >= rows.legal) {
        const std::size_t ir = static_cast<std::size_t>(row - rows.legal);
        if (illegal_economics_ && ir < illegal_economics_->rows().size())
            file = &illegal_economics_->rows()[ir].grammar[static_cast<std::size_t>(style)];
    } else {
        file = &(*economics_)[static_cast<std::size_t>(row)].grammar[static_cast<std::size_t>(style)];
    }
    if (file && !file->empty()) return *file;
    switch (style) {
        case 0: {
            const char f = name[0];
            const bool an = f == 'A' || f == 'E' || f == 'I' || f == 'O' || f == 'U';
            return (an ? "An " : "A ") + name;
        }
        case 1: return "the " + name;
        case 2: return "at the " + name;
        case 3: return "of the " + name;
        default: return "on the " + name;
    }
}

namespace {
std::string news_join(const std::string& l2, const std::string& l1) {
    return l2.empty() ? l1 : l2 + " " + l1;
}
std::string news_upper_text(std::string s) {
    for (char& ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        if ((u >= 0x61 && u <= 0x7A) || (u >= 0xE0 && u <= 0xF6) ||
            (u >= 0xF8 && u != 0xFF))
            ch = static_cast<char>(u - 32);
    }
    return s;
}
}  // namespace

std::string World::news_crime_text(const CrimeEvent* crime) const {
    const char* const fallback = "crimes against the community";
    if (!crime) return fallback;
    const std::string l1 = news_location_l1(crime->col, crime->row);
    switch (crime->order_type) {
        case 0x19:
            return "the bombing " + news_join(news_context_line(crime->col, crime->row, 3), l1);
        case 0x1A: {
            const std::string who = news_story_name(crime->victim_index1);
            if (!who.empty()) return "the death of " + who;
            return fallback;
        }
        case 0x1C:
            return "an arson attack " + news_join(news_context_line(crime->col, crime->row, 4), l1);
        case 0x25: return "the alleged evasion of taxes";
        case 0x29: return "the alleged corruption of officials";
        default:
            if (crime->order_type >= 0x2C && crime->order_type <= 0x3A)
                return "illegal activities in contravention of the law";
            return fallback;
    }
}

// The generators' type-26..31 arm prints `First `Nick' Last`, every other
// person `First Last`.
std::string World::news_story_name(std::uint32_t index1) const {
    const auto& all = entities_.all();
    if (index1 == 0 || index1 > all.size()) return {};
    const Entity& e = all[index1 - 1];
    if (news_is_command(index1)) return news_person_name(index1);
    std::string first, nick, last;   // T1: retail's getters
    news_name_triple(names_, e, first, nick, last);
    if (e.raw_tag < 26 || e.raw_tag > 31) return last.empty() ? first : first + " " + last;
    return first + " `" + nick + "' " + last;
}

bool World::news_is_command(std::uint32_t index1) const {
    if (index1 == 0) return false;
    for (std::size_t g = 0; g < gang_slots(); ++g)
        if (news_week_bosses_[g] == index1 ||
            (g < gang_boss_index1_.size() && gang_boss_index1_[g] == index1))
            return true;
    return false;
}

// 0x5952B0: the type byte's noun. Gang persons whose identity the local gang
// does not know (0x461600) print as Man / Woman.
std::string World::news_person_type_name(std::uint32_t index1) const {
    const auto& all = entities_.all();
    if (index1 == 0 || index1 > all.size()) return {};
    const Entity& e = all[index1 - 1];
    const int human = news_viewer();
    if (news_is_command(index1)) return "Gang leader";
    const bool known = human >= 0 && e.identity_known_to(human);
    switch (e.raw_tag) {
        case 17: case 18: return "Policeman";
        case 19: case 20: return "FBI agent";
        case 21: return "Judge";
        case 22: return "Attorney";
        case 23: return e.gender == 2 ? "Business woman" : "Business man";
        case 24: return "Priest";
        case 25: return "Reporter";
        case 26: if (known) return "Accountant"; break;
        case 27: if (known) return "Lawyer"; break;
        case 28: case 29: case 31: if (known) return "Gangster"; break;
        case 30: return "Gang leader";
        case 32: return "Mayor";
        case 33: return "Police chief";
        case 34: return "FBI director";
        case 35: return "Editor";
        case 36: return "Informant";
        default: break;
    }
    return e.gender == 2 ? "Woman" : "Man";
}

// 0x596640 L233 (tips age), (type 9 -> 0x5983D0), (court
// cases with byte0 == 3 -> 0x5987A0), (0x598140 per docket crime).
// Runs at the rollover's close; the arrest book clears with the rest of the
// event log (0x437D70).
void World::run_weekly_news_justice() {
    news_justice_lead_ = NewsLead{};
    news_justice_lead_.week = week_;
    news_law_lines_.clear();
    news_crime_lines_.clear();
    for (SeatPaper& p : all_gangs(seat_paper_)) {
        p.law.clear();
        p.crime.clear();
    }
    justice_.age_news_tips();
    const auto find_crime = [&](std::uint32_t serial) -> const CrimeEvent* {
        for (const CrimeEvent& c : justice_.crimes())
            if (c.serial == serial) return &c;
        return nullptr;
    };
    // Row c. A tip off (0x43B2E0 finds the crime on the tip list) words it
    // the other way round. A gang command into an empty slot leads.
    for (const JusticeSystem::NewsArrest& a : justice_.news_arrests()) {
        const CrimeEvent* crime = find_crime(a.crime_serial);
        const std::string who = news_story_name(a.person_index1);
        if (who.empty()) continue;
        news_push(news_law_lines_, &SeatPaper::law, [&] {
            const std::string what = news_crime_text(crime);
            return crime && crime->tip_age != 0
                       ? "Following a tip off concerning " + what + ", " + who + " was arrested"
                       : who + " was arrested in connection with " + what;
        });
        if (news_is_command(a.person_index1) && news_justice_lead_.empty() &&
            news_lead_.empty()) {
            news_justice_lead_.headline = "GANGLAND BOSS ARRESTED!";
            news_justice_lead_.subline = news_upper_text(who) +
                                         " TAKEN INTO CUSTODY ON \"TRUMPED UP\" CHARGES!";
            news_justice_lead_.subject_index1 = a.person_index1;
        }
    }
    justice_.news_arrests().clear();
    // Row d. 0x5987A0: one suspect prints the plain form; several print up
    // to ten names, each followed by ", " then the phrase and a full stop;
    // none prints only on a dropped case.
    for (const CourtCase& cc : justice_.court_cases()) {
        if (cc.state != 3) continue;
        const CrimeEvent* crime = find_crime(cc.crime_serial);
        if (!crime) continue;
        const std::size_t n = crime->suspects.size();
        if (n == 0 && cc.verdict != 3) continue;
        static const char* const kPhrase[4] = {
            "", " innocent! Jury declares not guilty of ", " found guilty of ",
            " case dropped regarding "};
        static const char* const kLead[4][2] = {
            {"", ""},
            {"CITY BENEFACTOR RELEASED!", " RELEASED AMID CLAIMS OF FALSE PROSECUTION!"},
            {"MOBSTER CONVICTED!", " SENT DOWN!"},
            {"MOBSTER CASE COLLAPSES!", " FREED!"}};
        if (cc.verdict < 1 || cc.verdict > 3) continue;
        news_push(news_law_lines_, &SeatPaper::law, [&] {
        const std::string what = news_crime_text(crime);
        std::string line;
        if (n == 0) {
            line = "Case dropped regarding " + what;
        } else if (n == 1) {
            line = news_story_name(crime->suspects[0]) + kPhrase[cc.verdict] + what;
        } else {
            for (std::size_t i = 0; i < n && i < 10; ++i)
                line += news_story_name(crime->suspects[i]) + ", ";
            line += kPhrase[cc.verdict] + what + ".";
        }
        return line;
        });
        if (news_justice_lead_.empty() && news_lead_.empty()) {
            for (const std::uint32_t s1 : crime->suspects)
                if (news_is_command(s1)) {
                    news_justice_lead_.headline = kLead[cc.verdict][0];
                    news_justice_lead_.subline =
                        news_upper_text(news_story_name(s1)) + kLead[cc.verdict][1];
                    break;
                }
        }
    }
    // Row k: the police docket, then the FBI docket; the decay gate leaves
    // exactly what the closing week filed.
    const auto& all = entities_.all();
    for (const std::uint8_t owner : {std::uint8_t{0}, std::uint8_t{1}})
        for (const CrimeEvent& c : justice_.crimes()) {
            if (c.owner != owner || c.decay == 0) continue;
            if (c.order_type != 25 && c.order_type != 26 && c.order_type != 28)
                continue;
            const bool dead = c.victim_index1 > 0 &&
                              c.victim_index1 <= all.size() &&
                              !all[c.victim_index1 - 1].alive;
            if (!dead && c.order_type != 25 && c.order_type != 28) continue;
            news_push(news_crime_lines_, &SeatPaper::crime, [&]() -> std::string {
                const std::string l1 = news_location_l1(c.col, c.row);
                const std::string l2 = news_context_line(c.col, c.row, 2);
                const std::string noun = news_person_type_name(c.victim_index1);
                if (c.order_type == 25)
                    return dead ? noun + " dies in explosion " + l2 + ", " + l1
                                : "Bomb explodes " + news_join(l2, l1);
                if (c.order_type == 28)
                    return dead ? noun + " dies in fire " + l2 + ", " + l1 : "Fire blazes " + l2;
                return l2.empty() ? noun + " killed " + l1 : noun + " killed " + l2 + " " + l1;
            });
        }
}

// / 0x596160: the crime text of a Legal Proceedings line. Unlike 0x595F70 (the
// newspaper's) it has no L1 suffix and no null check, has the 0x12 / 0x13 / 0x1B arms, and its
// 0x2C-0x3A text is the short form. The 0x5954E0 location of the bombing / trashing / arson arms
// is the Economics row (news_context_line, which carries the 0x5954E0 type-2 redirect). Off a lot retail's vt+0xFC answers "Unknown" (0x526A40).
std::string World::lawyer_crime_text(const CrimeEvent* crime) const {
    const char* const fallback = "crimes against the community";
    if (!crime) return fallback;
    const auto at = [&](int style) {
        std::string l2 = news_context_line(crime->col, crime->row, style);
        return l2.empty() ? std::string("Unknown") : l2;
    };
    switch (crime->order_type) {
        case 0x12: return "extortion";
        case 0x13: return "intimidation";
        case 0x19: return "the bombing " + at(3);
        case 0x1A: return "the death of " + lawyer_person_name(crime->victim_index1);
        case 0x1B: return "the trashing " + at(3);
        case 0x1C: return "an arson attack " + at(4);
        case 0x25: return "the alleged evasion of taxes";
        case 0x29: return "the alleged corruption of officials";
        default:
            if (crime->order_type >= 0x2C && crime->order_type <= 0x3A) return "illegal activities";
            return fallback;
    }
}

// 0x595CC0: "%s `%s' %s" (first, nick, sur) for class bytes 0x1A-0x1F, else "%s %s".
std::string World::lawyer_person_name(std::uint32_t index1, bool with_nick) const {
    const auto& all = entities_.all();
    if (index1 == 0 || index1 > all.size()) return {};
    const Entity& e = all[index1 - 1];
    if (with_nick) return news_story_name(index1);
    std::string first, nick, last;
    news_name_triple(names_, e, first, nick, last);
    return last.empty() ? first : first + " " + last;
}

// / 0x6C6D00 (psL40-L199) + 0x6C70A0 (psL24-L121): the Legal Proceedings list of gang g.
//  - the police docket (owner 0) then the F.B.I. docket (owner 1), each in its own insertion
//    order; crimes in state 5 / 6 / 7 (in court, awaiting deletion, concluded) are skipped, and a
//    crime needs 0x724D50(g): any suspect of faction g (the recode's kept faction of a convict,
//    `convicted && crime.gang == g`);
//  - one node per suspect, every suspect in suspect order, no life or gang filter: state 2 when the
//    crime is Dropped, else 1 for a held suspect (+0x84 & 0x80), else 0; agency police 0 / F.B.I.
//    1 - except a dropped F.B.I. crime, which names the police (@0x6C6F63);
//  - the append merges a state 0 / 1 node into an existing node of the same state and person when
//    both crimes share their kind and it is 7, 0x12 or 0x13: no node, the new crime's cell (the
//    victim's when the cell is unset) goes into the old node's bitmap when its type is not 2 or g
//    knows it (psL26-L100);
//  - then the court list: each case's crime (0x485BD0: the police docket when the case says so),
//    included when 0x724D50(g) and it has suspects; state 3.
std::vector<LegalNode> World::lawyer_legal_nodes(std::size_t g) const {
    std::vector<LegalNode> out;
    const auto& all = entities_.all();
    const auto& crimes = justice_.crimes();
    const int gi = static_cast<int>(g);
    const auto faction = [&](const CrimeEvent& c) {   // 0x724D50
        for (const std::uint32_t s1 : c.suspects)
            if (s1 > 0 && s1 <= all.size() &&
                (all[s1 - 1].gang == gi || (all[s1 - 1].convicted && c.gang == gi)))
                return true;
        return false;
    };
    const auto find_crime = [&](std::uint32_t serial) -> const CrimeEvent* {
        for (const CrimeEvent& c : crimes)
            if (c.serial == serial) return &c;
        return nullptr;
    };
    for (std::uint8_t docket = 0; docket < 2; ++docket) {
        for (const CrimeEvent& c : crimes) {
            if (c.owner != docket) continue;
            if (c.state == CrimeState::InCourt || c.state == CrimeState::Deleting ||
                c.state == CrimeState::Concluded)
                continue;
            if (!faction(c)) continue;
            for (const std::uint32_t s1 : c.suspects) {
                LegalNode n;
                n.state = c.state == CrimeState::Dropped
                              ? 2
                              : (s1 > 0 && s1 <= all.size() && all[s1 - 1].arrested ? 1 : 0);
                n.agency = (docket == 1 && c.state != CrimeState::Dropped) ? 1 : 0;
                n.person1 = s1;
                n.crime_serial = c.serial;
                bool merged = false;
                if (n.state == 0 || n.state == 1) {
                    for (LegalNode& o : out) {
                        if (o.state != n.state || o.person1 != n.person1) continue;
                        const CrimeEvent* oc = find_crime(o.crime_serial);
                        if (!oc || oc->order_type != c.order_type) continue;
                        if (c.order_type != 7 && c.order_type != 0x12 && c.order_type != 0x13)
                            continue;
                        merged = true;
                        int col = c.col, row = c.row;
                        if (c.col == 0xFFFF && c.victim_index1 > 0 &&
                            c.victim_index1 <= all.size()) {
                            col = all[c.victim_index1 - 1].fine_col;
                            row = all[c.victim_index1 - 1].fine_row;
                        }
                        const Cell* cell =
                            grid_ && col >= 0 && col != 0xFFFF
                                ? grid_->at(static_cast<std::uint32_t>(col),
                                            static_cast<std::uint32_t>(row))
                                : nullptr;
                        if (cell && (static_cast<std::int8_t>(cell->type) != 2 ||
                                     cell->known_to(gi)))
                            o.merged_cells.emplace_back(col, row);
                        break;
                    }
                }
                if (!merged) out.push_back(std::move(n));
            }
        }
    }
    const auto& cases = justice_.court_cases();
    for (std::size_t i = 0; i < cases.size(); ++i) {
        const CrimeEvent* c = nullptr;
        for (const CrimeEvent& k : crimes)   // 0x485BD0: the docket the case names
            if (k.serial == cases[i].crime_serial && (k.owner == 0) == (cases[i].docket == 1)) {
                c = &k;
                break;
            }
        if (!c) c = find_crime(cases[i].crime_serial);
        if (!c || c->suspects.empty() || !faction(*c)) continue;
        LegalNode n;
        n.state = 3;
        n.crime_serial = c->serial;
        n.court_idx = static_cast<int>(i);
        out.push_back(std::move(n));
    }
    return out;
}

}  // namespace goc::core
