// A custom game on one of the original's ready-made maps. A new city is made with the changed numbers
// (city_gen.cpp, rule_tables.cpp). A ready-made one has its people, money and goal in its file, so World::load
// puts the changes on top here. It does so for a save as well: the save's own state then meets the same base.
// The setting that is not changed leaves the map's own number as it is.
#include <algorithm>
#include <cstdint>
#include <vector>

#include "core/police/fbi_pool.h"
#include "core/rng/rng.h"
#include "core/rules/characters.h"
#include "core/sim/keeper_attitudes.h"
#include "core/sim/person_init.h"
#include "core/sim/world.h"

namespace goc::core {
namespace {

void move_by(std::uint8_t& v, std::int32_t by) {
    v = static_cast<std::uint8_t>(std::clamp(static_cast<std::int32_t>(v) + by, 0, 255));
}

// The third byte is what he would tell the police: more with hostility, less with fear.
template <class Four>
void move_feelings(Four& hostility, Four& fear, Four& tells, std::int32_t hate, std::int32_t dread) {
    for (std::size_t g = 0; g < 4; ++g) {
        const std::int32_t h = hostility[g], f = fear[g];
        move_by(hostility[g], hate);
        move_by(fear[g], dread);
        move_by(tells[g], (hostility[g] - h) - (fear[g] - f));
    }
}

}  // namespace

// . The records' used flags are the original's own way to have each man once: the weekly supply of hoods
// (run_hood_top_up) passes a used one over, for the player and for the rivals.
void World::hold_back_cast() {
    if (!custom_ || !hoods_table_) return;
    const auto in_the_cast = [this](const data::HoodRecord& r) {
        return (custom_->leader && same_man(r, *custom_->leader)) ||
               std::ranges::any_of(custom_->crew, [&r](const data::HoodRecord& c) { return same_man(r, c); });
    };
    for (std::size_t r = 0; r < hoods_table_->size() && r < hoods_used_.size(); ++r)
        if (in_the_cast(hoods_table_->record(r))) hoods_used_[r] = 1;
}

// A fresh city gets the people and the names its custom game asks for. No draw is taken. The leader's
// own name and face come with the start of the game (Session::start_pick), like the ones of Change Details.
void World::seat_cast(bool on_map) {
    if (!custom_) return;
    auto& all = entities_.all_mutable();
    const std::size_t boss = gang_boss_index1_[0];   // index + 1
    if (on_map && hoods_table_)   // a map can have one of them among its people: the next free man stands there
        for (std::size_t i = 0; i < all.size(); ++i) {
            Entity& e = all[i];
            if (e.kind != EntityKind::Person || i + 1 == boss) continue;
            if (!(custom_->leader && is_of_record(e, *custom_->leader)) &&
                std::ranges::none_of(custom_->crew, [&e](const data::HoodRecord& c) { return is_of_record(e, c); }))
                continue;
            for (std::size_t r = 0; r < hoods_table_->size() && r < hoods_used_.size(); ++r)
                if (hoods_used_[r] == 0) {
                    hoods_used_[r] = 1;
                    give_record_identity(e, hoods_table_->record(r));
                    give_record_skills(e, hoods_table_->record(r));
                    break;
                }
        }
    if (custom_->leader && boss > 0 && boss <= all.size()) give_record_skills(all[boss - 1], *custom_->leader);

    std::size_t next = 0;   // the crew takes the places of the gang's first hoods
    for (std::size_t i = 0; i < all.size() && next < custom_->crew.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != 0 || e.raw_tag != 29) continue;
        give_record_identity(e, custom_->crew[next]);
        give_record_skills(e, custom_->crew[next]);
        e.name_first.clear();
        e.name_nick.clear();
        e.name_last.clear();
        e.hoods_txt = true;
        // A new crew member has no claim to the previous hood's wage demand.
        // On a ready-made map custom_scene scales everyone's pay after this.
        e.wage = static_cast<std::uint16_t>(std::max(0, wage_quote(e, on_map ? 100 : wage_percent())));
        e.wage_demand = e.wage;
        ++next;
    }

    if (custom_->game.rules.get(Rule::HistoricalRivals) != 0 && !custom_->historical.empty()) {
        // Which of them play is this city's own: it follows from the names its gangs came with.
        std::size_t at = 0;
        for (std::size_t g = 1; g < gangs_.size(); ++g)
            for (const char c : gangs_[g].name) at = at * 31 + static_cast<unsigned char>(c);
        for (std::size_t g = 1; g < gangs_.size() && g < gang_slots(); ++g, ++at) {
            const std::size_t n = custom_->historical.size();
            const auto& rivals = custom_->game.rules.rivals;
            if (rivals[g].leader) continue;
            const auto taken = [&](std::size_t index) {
                if (custom_->game.leader == kFirstHistorical + index) return true;
                for (std::size_t i = 1; i < gangs_.size() && i < gang_slots(); ++i)
                    if (rivals[i].leader == static_cast<int>(index + 1)) return true;
                return false;
            };
            std::size_t tries = 0;
            while (tries < n && taken(at % n)) { ++tries; ++at; }
            if (tries == n) break;
            const HistoricalPerson& who = custom_->historical[at % n];
            if (apply_start_identity(g, who.first, who.nick, who.last, who.female, who.ethnic, who.face))
                news_boss_names_[g] = {who.first, who.nick, who.last};
        }
    }

    if (custom_->game.rules.get(Rule::TeamNames) != 0)
        for (Entity& e : all)
            if (e.kind == EntityKind::Person && e.raw_tag == 28 && e.team_name == forename_team(e))
                e.team_name = default_team_name(e);
}

void World::custom_scene() {
    if (!custom_ || !grid_) return;
    seat_cast(true);
    const CustomRules& r = custom_->game.rules;
    const auto changed = [&r](Rule id) { return !r.is_stock(id); };

    // The people. A new city's are rolled around the moved numbers, these were rolled long ago.
    const std::int32_t police = r.get(Rule::PoliceHostility), loyalty = r.get(Rule::Loyalty);
    const std::int32_t hate = r.get(Rule::CitizenHostility), dread = r.get(Rule::CitizenFear);
    for (Entity& e : entities_.all_mutable()) {
        if (e.kind != EntityKind::Person) continue;
        if (e.raw_tag == 16)
            move_feelings(e.attitude_hostility, e.attitude_fear, e.attitude_crime, hate, dread);
        else if (e.raw_tag >= 17 && e.raw_tag <= 20)
            move_feelings(e.attitude_hostility, e.attitude_fear, e.attitude_crime, police, 0);
        else if (e.raw_tag >= 26 && e.raw_tag <= 29)   // the boss himself, 31, has nobody to be loyal to
            move_by(e.loyalty, loyalty);
        if (changed(Rule::Wages) && e.gang >= 0 && e.raw_tag >= 26 && e.raw_tag <= 31) {
            const auto paid = [&](auto v) {
                return static_cast<decltype(v)>(std::min(32767, static_cast<int>(v) * r.get(Rule::Wages) / 100));
            };
            e.wage = paid(e.wage);
            e.wage_demand = paid(e.wage_demand);
        }
    }
    if (changed(Rule::OwnerHostility) || changed(Rule::OwnerFear))
        for (Cell& c : grid_->cells_mutable())
            if (keeper_is_class15(c))
                move_feelings(c.occ_hostility, c.occ_fear, c.occ_crime, r.get(Rule::OwnerHostility),
                              r.get(Rule::OwnerFear));

    // The police. Every week the department fills up to the number (its chief counts as one), so only a
    // smaller force has to be made here: men are taken evenly from the ones who wait at the stations, and
    // from the street only when those are not enough.
    if (changed(Rule::Police)) {
        std::vector<std::uint32_t> waiting, street;
        for (std::uint32_t i = 0; i < entities_.size(); ++i) {
            const Entity& e = entities_.all()[i];
            if (e.kind != EntityKind::Person || !e.alive || (e.raw_tag != 17 && e.raw_tag != 18)) continue;
            const auto duty = police_duty_.find(i);
            const bool waits = duty != police_duty_.end() && duty->second.role == kPoliceReserve;
            (waits ? waiting : street).push_back(i);
        }
        std::size_t out = waiting.size() + street.size();
        out -= std::min(out, static_cast<std::size_t>(std::max(0, r.get(Rule::Police) - 1)));
        for (const auto* men : {&waiting, &street}) {
            const std::size_t n = std::min(out, men->size());
            for (std::size_t k = 0; k < n; ++k) {
                const std::uint32_t i = (*men)[k * men->size() / n];
                destroy_person(i);
                police_duty_.erase(i);
            }
            out -= n;
        }
    }

    // The judges. Missing ones come every week (run_officials_top_up), too many have to go here.
    if (changed(Rule::Judges)) {
        std::int32_t left = r.get(Rule::Judges);
        for (std::uint32_t i = 0; i < entities_.size(); ++i) {
            const Entity& e = entities_.all()[i];
            if (e.kind == EntityKind::Person && e.alive && e.raw_tag == 21 && !e.retired_judge &&
                i + 1 != politics_.mayor_person_index1 && --left < 0)
                destroy_person(i);
        }
    }

    // The F.B.I. The map's agents come first; more are rolled as a new city's are, on a stream of their own.
    std::vector<FbiAgent>& agents = justice_.fbi().pool;
    for (FbiAgent& a : agents) move_feelings(a.hostility, a.fear, a.crime, police, 0);
    if (changed(Rule::Fbi) && !agents.empty()) {
        const auto want = static_cast<std::size_t>(r.get(Rule::Fbi));
        const FbiAgent desk = agents.front();   // they all wait at the same office
        if (agents.size() > want) agents.resize(want);
        Msvc1998Rng rng(0x46424947u);
        const auto next = [&rng] { return rng.next_u32(); };
        NameRoller names = names_roller_;
        PersonInitCtx ctx{rng};
        ctx.gangs = gang_slots();
        ctx.k = PersonInitConsts::from(constants_);
        ctx.looks = appearance_.ready() ? &appearance_ : nullptr;
        ctx.names = &names;
        while (agents.size() < want) {
            Entity e;
            e.kind = EntityKind::Person;
            e.raw_tag = 19;
            constable_init_516240_identity(e, ctx);
            FbiAgent a;
            a.first_name = e.first_name;
            a.second_name = e.second_name;
            a.ethnic = e.ethnic;
            a.face_bits = e.face_bits;
            a.sprite_row = e.sprite_row;
            a.anim_id = desk.anim_id;
            a.fine_col = desk.fine_col;
            a.fine_row = desk.fine_row;
            a.home_col = desk.home_col;
            a.home_row = desk.home_row;
            roll_fbi_agent(a, victory_.opponents_ai, constants_, next, next, gang_slots());
            agents.push_back(a);
        }
    }

    // The gangs.
    for (std::size_t g = 0; g < gangs_.size() && g < gang_slots(); ++g) {
        GangDef& gang = gangs_[g];
        const bool person = custom_players_ ? ((custom_players_ >> g) & 1) != 0 : gang.human;
        const Rule money = person ? Rule::Money : Rule::RivalMoney;
        if (changed(money)) {
            gang.cash = r.get(money);
            gang.ledger.ai_budget = gang.cash / 2;   // as for a new city's gangs (0x654C50)
        }
        if (changed(Rule::Dynamite) && armories_.size() >= (g + 1) * kArmorySlots)
            armories_[g * kArmorySlots + kArmoryBomb] = r.get(Rule::Dynamite);
    }
    if (changed(Rule::Goal)) {
        victory_.type = r.get(Rule::Goal);
        victory_.target_blocks = r.get(Rule::GoalBlocks);
        victory_.target_assets = r.get(Rule::GoalWealth);
        victory_.target_weeks = r.get(Rule::GoalWeeks);
    }
    custom_first_day();
}

// How the gangs stand toward each other when the game starts, on a new city and a ready-made map alike.
void World::custom_first_day() {
    const std::int32_t how = custom_value(Rule::FirstDay, 0);
    if (!custom_) return;
    const auto stance = static_cast<std::uint8_t>(how == 2 ? kStanceWar : kStancePeace);
    // The book values behind each stance and the aggression that goes with it (0x6DD950, 0x6DDE60).
    const std::uint8_t anchor = how == 2 ? 238 : 139, aggression = how == 2 ? 22 : 7;
    const std::size_t n = gangs_.size();
    for (std::size_t g = 0; how != 0 && g < n && g < gang_slots(); ++g) {
        GangDef& gang = gangs_[g];
        for (std::size_t other = 0; other < n && other < gang_slots(); ++other) {
            // His own slot is what the others drift back to in a quiet week: war stays war.
            gang.stance[other] = gang.pending_stance[other] = stance;
            if (other == g) continue;
            gang.hostility[other] = gang.hostility_snapshot[other] = anchor;
            gang.stance_aggr[other] = aggression;
            if (relations_.size() == n * n) relations_[g * n + other] = static_cast<std::int8_t>(2 - stance);
        }
    }
    // These are additions to the city's own store. Preserve the starting pistols,
    // the separate dynamite setting and all weapons already issued to people.
    for (std::size_t g = 0; g < n && g < gang_slots() && (g + 1) * kArmorySlots <= armories_.size(); ++g) {
        const bool player = custom_players_ ? ((custom_players_ >> g) & 1) != 0 : gangs_[g].human;
        const auto extra = [&](int slot, Rule ours, Rule theirs) {
            const int amount = custom_value(player ? ours : theirs, 0);
            if (!amount) return;
            auto& stock = armories_[g * kArmorySlots + static_cast<std::size_t>(slot)];
            stock = static_cast<std::int32_t>(std::min<std::int64_t>(INT32_MAX, std::int64_t{stock} + amount));
        };
        extra(kArmoryTwinPistols, Rule::TwinPistols, Rule::RivalTwinPistols);
        extra(kArmoryShotgun, Rule::Shotguns, Rule::RivalShotguns);
        extra(kArmoryRifle, Rule::Rifles, Rule::RivalRifles);
        extra(kArmoryTommy, Rule::TommyGuns, Rule::RivalTommyGuns);
    }
    // A single-player bonus uses fresh identities and the usual hire
    // path. Existing lieutenants, crew and the city's hire list stay intact.
    const int extra_hoods = custom_->game.rules.elite_hoods;
    if (!custom_players_ && !multiplayer() && extra_hoods > 0 && !gangs_.empty() &&
        gangs_[0].human && grid_ && rng_) {
        movement_.set_grid(&*grid_);
        civilians_.set_grid(&*grid_);
        for (int i = 0; i < std::min(5, extra_hoods); ++i) {
            Entity e;
            e.kind = EntityKind::Person;
            e.raw_tag = 29;
            e.type_index = 29;
            e.source_section = 0xFF;
            e.gang = -1;
            e.sprite_row = 3;
            e.sub_x = e.sub_y = 48;
            if (appearance_.ready()) {
                PersonInitCtx ctx = person_init_ctx();
                hood_init2_6F1BE0(e, ctx);
            } else {
                e.id = person_id_counter_++;
            }
            e.order_ended = true;
            e.intelligence = 255;
            std::array<std::uint8_t, 10> skills;
            skills.fill(63);
            e.set_hood_skills(skills);
            entities_.add(e);
            const auto idx = entities_.size() - 1;
            hire_register(idx, 0);
            gl_to_pool(0, static_cast<std::uint32_t>(idx + 1));
        }
        cheated_ = true;
    }
    if (custom_players_ || !custom_->game.rules.rival_changes()) return;
    // A single-player city puts the player first. Slot 1 is the first rival.
    for (std::size_t g = 1; g < n && g < gang_slots(); ++g) {
        auto& gang = gangs_[g];
        if (gang.human) continue;
        const auto& r = custom_->game.rules.rivals[g];
        if (r.cash >= 1000 && r.cash <= 100000) {
            gang.cash = r.cash;
            gang.ledger.ai_budget = gang.cash / 2;
        }
        if (r.profile >= 1 && r.profile <= 24)
            std::ranges::copy(kGangCtorProfiles[r.profile - 1], gang.profile.begin());
        if (r.leader > 0 && static_cast<std::size_t>(r.leader) <= custom_->historical.size()) {
            const auto& who = custom_->historical[static_cast<std::size_t>(r.leader - 1)];
            if (apply_start_identity(g, who.first, who.nick, who.last, who.female, who.ethnic, who.face))
                news_boss_names_[g] = {who.first, who.nick, who.last};
        }
        for (std::size_t j = 0; j < g; ++j) {
            if (r.stance[j] < 1 || r.stance[j] > 5) continue;
            const auto s = static_cast<std::uint8_t>(r.stance[j] - 1);
            const auto set = [&](std::size_t from, std::size_t to) {
                auto& a = gangs_[from];
                a.stance[to] = a.pending_stance[to] = s;
                a.stance_aggr[to] = static_cast<std::uint8_t>(2 + 5 * s);
                a.hostility[to] = a.hostility_snapshot[to] = static_cast<std::uint8_t>(106 + 33 * s);
                if (relations_.size() == n * n) relations_[from * n + to] = static_cast<std::int8_t>(2 - s);
            };
            set(g, j);
            set(j, g);
        }
        // Before the first rollover there is no previous week. Record the
        // player's actual opening stance, including map and First Day settings.
        if (r.betrayal > 0) stance_lagged_[0][g] = gangs_[0].stance[g];
    }
}

int World::people_tenths() const {
    static constexpr int kShare[4] = {0, 1, 5, 9};   // Never, as usual, often, mostly
    return kShare[std::clamp(custom_value(Rule::RivalsKill, 1), 0, 3)];
}

}  // namespace goc::core
