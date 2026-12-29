// The ONE person display-identity seed chain (v0.13.87 + its noted
// follow-up): every surface that names a person derives from the SAME
// id-keyed Names.dat pick — World::telegram_from's From slot, the app's
// book/roster surfaces (person_name), and citygen's gang display names
// ("<boss forename>'s team", 0x6CC190, off the identity
// bytes the roster roll gave him). Before this header existed, citygen
// rolled the gang surname on its own decor draw, so an AI/CLI boss's
// telegram identity and his gang's stripped-header surname could disagree.
// The fallback pool (no install / empty pools) is shared for the same
// reason: telegrams and gang headers agree even in rigs without Names.dat.
#pragma once

#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "data/names/names_dat.h"

namespace goc::core {

// The id-keyed display seed — the exact constant pair the wiring
// pinned (app person_name == World::telegram_from == citygen gang names).
inline std::uint32_t person_identity_seed(std::uint32_t entity_id) {
    return entity_id * 2654435761u + 12345u;
}

// Deterministic fallback identity (no Names.dat): the two-pool formula that
// lived in world.cpp's telegram-builder namespace — moved here verbatim so
// citygen shares it (same seed -> same name at every consumer).
inline void identity_fallback_parts(std::uint32_t seed, std::string& fore, std::string& sur);
inline std::string identity_fallback_name(std::uint32_t seed) {
    std::string fore, sur;
    identity_fallback_parts(seed, fore, sur);
    return fore + " " + sur;
}

// The two cells themselves (retail never holds a joined name, never splits one).
inline void identity_fallback_parts(std::uint32_t seed, std::string& fore, std::string& sur) {
    static const char* const kFirst[] = {
        "Tony",  "Frank",  "Vito",  "Salvatore", "Jimmy",  "Mickey", "Eddie",
        "Louie", "Rocco",  "Angelo", "Carmine",  "Paulie", "Sean",   "Otto",
        "Bruno", "Nathan", "Felix", "Maurice",   "Gus",    "Sidney"};
    static const char* const kLast[] = {
        "Moretti",  "Capella",   "Falcone", "Riley",     "Delgado", "Kowalski",
        "Marino",   "Bernstein", "Costa",   "Gallagher", "Romano",  "Weiss",
        "Lombardi", "Novak",     "Greco",   "Donnelly",  "Vitale",  "Kaminski"};
    fore = kFirst[(seed * 2246822519u) % std::size(kFirst)];
    sur = kLast[(seed * 3266489917u) % std::size(kLast)];
}

// A person's id-keyed stand-in identity as two cells: the Names.dat pick's forename
// and surname whole, else the fallback pool's.
inline void person_display_parts(const data::NamesDat* names, std::uint32_t entity_id,
                                 std::string& fore, std::string& sur) {
    const std::uint32_t seed = person_identity_seed(entity_id);
    if (names && names->pick_name_parts(seed, false, fore, sur) && !fore.empty()) return;
    identity_fallback_parts(seed, fore, sur);
}

// The full "Fore Sur" display identity for a person entity id (Names.dat
// pick keyed on the id seed, else the shared fallback pool).
inline std::string person_display_name(const data::NamesDat* names,
                                       std::uint32_t entity_id) {
    const std::uint32_t seed = person_identity_seed(entity_id);
    std::string full;
    if (names) full = names->pick_full_name(seed, false);
    if (full.empty()) full = identity_fallback_name(seed);
    return full;
}

// T1: retail's forename getter, vt+0x70 on the person classes (0x5A3A10 /
// 0x461A90, both 0x406D5C -> 0x58DEC0(+0x3C, (+0x28 >> 1) & 0xF, 1, +0x28 & 1)): the cell
// groups[ethnic].{male | female}[first-name index], whole (a forename may hold a space,
// "Li Jian"), read straight off the bytes: a man nobody rolled (spies, whose 0x663480 has no
// init2) reads group 0's first cell (W51L21C: the id-keyed Names.dat stand-in is gone). The
// shared fallback pool serves only a rig with no name pools, or an index outside a pool
// (retail reads past the array there; the recode cannot).
inline std::string person_forename(const data::NamesDat* names, const Entity& e) {
    if (!e.name_first.empty() || !e.name_last.empty()) return e.name_first;   // G2B: +2036
    if (names && e.ethnic < names->groups().size()) {
        const data::NameGroup& g = names->groups()[e.ethnic];
        const std::vector<std::string>& pool = e.gender == 2 ? g.female : g.male;
        if (e.first_name < pool.size() && !pool[e.first_name].empty())
            return pool[e.first_name];
    }
    std::string fore, sur;
    person_display_parts(nullptr, e.id, fore, sur);   // the shared fallback pool
    return fore;
}

// T1: a person's name triple as retail's getters give it - vt+0x70 forename
// (0x461A90 / 0x5A3A10, case 1), vt+0x74 surname (0x461AC0 / 0x5A3A40: case 2,
// groups[ethnic].surname[+0x3D]) and the nickname 0x461AF0 (case 3, nicks[+0x70]); 0x58DEC0
// indexes the pools with no wrap. The lt / owner / hood vtables 0x77E848 / 0x77EF60 /
// 0x77EC80 carry 0x461A90 / 0x461AC0 at +0x70 / +0x74 (thunks 0x408918 / 0x40623F). The same
// CHOICE as person_forename: no identity bytes, or an index outside a pool, takes the id-keyed
// Names.dat pick for the whole triple (its forename up to the first space, the rest the
// surname, its own nickname lane). A generated city's gang rosters roll theirs (0x58DD20 in
// city_gen); its other persons are still such persons. false only without any
// name pools.
struct PersonName {
    std::string first, nick, sur;
};
inline bool person_name_parts(const data::NamesDat* names, const Entity& e, PersonName& out) {
    out = {};
    // G2B: a command's own strings +2036 / +2064 / +2050 (vt+0x70 / +0x12C / +0x74).
    if (!e.name_first.empty() || !e.name_last.empty()) {
        out.first = e.name_first;
        out.nick = e.name_nick;
        out.sur = e.name_last;
        return true;
    }
    // W51L21C: the bytes as they stand (zeros included: 0x663480's spy reads group 0); false when
    // an index leaves its pool or there are no pools - the caller's fallback pool.
    if (names && e.ethnic < names->groups().size()) {
        const data::NameGroup& g = names->groups()[e.ethnic];
        const std::vector<std::string>& pool = e.gender == 2 ? g.female : g.male;
        if (e.first_name < pool.size() && e.second_name < g.surname.size() &&
            !pool[e.first_name].empty()) {
            out.first = pool[e.first_name];
            out.sur = g.surname[e.second_name];
            if (e.nick_name < names->nicknames().size())
                out.nick = names->nicknames()[e.nick_name];
            return true;
        }
    }
    return false;
}

// The pre-v184 display of a person nobody rolled: the id-keyed Names.dat pick. Kept for
// the load migration only (World::freeze_legacy_identities writes it into the record's own name
// strings so an old save shows the names it was played with); nothing else reads it.
inline bool person_name_parts_legacy(const data::NamesDat* names, const Entity& e, PersonName& out) {
    out = {};
    // G2B: a command's own strings +2036 / +2064 / +2050 (vt+0x70 / +0x12C / +0x74).
    if (!e.name_first.empty() || !e.name_last.empty()) {
        out.first = e.name_first;
        out.nick = e.name_nick;
        out.sur = e.name_last;
        return true;
    }
    if (names && (e.ethnic != 0 || e.first_name != 0 || e.second_name != 0) &&
        e.ethnic < names->groups().size()) {
        const data::NameGroup& g = names->groups()[e.ethnic];
        const std::vector<std::string>& pool = e.gender == 2 ? g.female : g.male;
        if (e.first_name < pool.size() && e.second_name < g.surname.size() &&
            !pool[e.first_name].empty()) {
            out.first = pool[e.first_name];
            out.sur = g.surname[e.second_name];
            if (e.nick_name < names->nicknames().size())
                out.nick = names->nicknames()[e.nick_name];
            return true;
        }
    }
    if (!names) return false;
    const std::uint32_t seed = person_identity_seed(e.id);
    // A woman's stand-in forename from the female pool.
    // The pick's two cells whole (a forename may hold a space), as person_forename.
    if (!names->pick_name_parts(seed, e.gender == 2, out.first, out.sur) || out.first.empty())
        return false;
    out.nick = names->pick_nickname(seed);
    return true;
}

// "Fore Sur" for a person: the triple's forename and surname; without name pools the shared
// fallback pool off the id seed (as person_display_name).
inline std::string person_full_name(const data::NamesDat* names, const Entity& e) {
    PersonName n;
    if (person_name_parts(names, e, n) && !n.first.empty())
        return n.sur.empty() ? n.first : n.first + " " + n.sur;
    return person_display_name(names, e.id);
}

// How a person signs a message and stands in a sighting (0x480360 .. 0x481860): `Forename "Nick" Surname`, "%s \"%s\" %s"
// over vt+0x70 / +0x12C / +0x74, for the classes 26..31 (0x712D30: only they have a nickname); anybody else
// `Forename Surname`.
inline std::string person_signature(const data::NamesDat* names, const Entity& e) {
    PersonName n;
    if (!person_name_parts(names, e, n) || n.first.empty()) return person_display_name(names, e.id);
    std::string out = n.first;
    if (e.raw_tag >= 26 && e.raw_tag <= 31 && !n.nick.empty()) out += " \"" + n.nick + "\"";
    if (!n.sur.empty()) out += " " + n.sur;
    return out;
}

}  // namespace goc::core
