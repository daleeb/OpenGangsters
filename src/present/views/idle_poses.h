// B48: the poses of the people who stand, for the street view. In the original each of them stands on a Stop goal
// that picks a new pose whenever the last one has run out (core/entity/idle_pose.h); the plain stand is one
// picture, so he keeps moving. CHOICE: here the picks belong to the view, not to the simulation. They mean
// nothing to the game, and rolled there they would shift every other roll of the week: old saves, matches between
// versions and recorded games would go another way. The look follows the same rule; the rolls are the view's own.
// Passers-by and the men in a fight have theirs in the simulation (CivilianDirector, OrderSystem's bouts).
#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>

#include "assets/people/people.h"
#include "core/entity/entity.h"
#include "core/entity/idle_pose.h"
#include "data/xtx/actions_table.h"

namespace goc::present {

class IdlePoses {
public:
    struct Shown {
        std::uint8_t anim_id = 0, frame = 0;
    };

    // `updates` = the person updates so far (every other tick), `speed` = the frames of one (city+0x16D8).
    void set_clock(const goc::data::ActionsTable* actions, std::uint64_t updates, int speed) {
        actions_ = actions;
        now_ = updates;
        speed_ = speed > 0 ? speed : 1;
    }

    // Whose standing the simulation leaves to the view: the police and the F.B.I., hoods and lieutenants, spies.
    static bool stands(const goc::core::Entity& e) {
        const bool who = (e.raw_tag >= 17 && e.raw_tag <= 20) || e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31 ||
                         e.raw_tag == 36;
        return who && e.alive && !e.custody && !e.aboard && e.anim_set != 8 &&
               e.action == static_cast<std::uint8_t>(goc::data::PersonAction::Stand);
    }

    // The pose of person `index`, or false when he does something else.
    bool pose(const goc::core::Entity& e, std::size_t index, const goc::assets::PeopleBank& people, Shown& out) {
        if (!actions_ || !stands(e)) {
            men_.erase(index);
            return false;
        }
        Man& m = men_[index];
        const auto kSeen = static_cast<std::uint64_t>(64);
        if (!m.known || m.set != e.anim_set || now_ < m.at || now_ - m.at > kSeen) {
            // Just stopped, or not looked at for a while: the plain stand until the next update.
            m = Man{};
            m.known = true;
            m.set = e.anim_set;
            m.pose = {e.anim_set, 2};
            m.at = now_;
            m.roll = static_cast<std::uint32_t>(now_) * 2654435761u ^ (e.id + 1u) * 2246822519u;
        }
        for (; m.at < now_; ++m.at) {
            if (m.frame == 0)
                (void)goc::core::idle_pick(m.pose, e.sprite_row & 3, (e.walk_bits & goc::core::Entity::kWalkKerb) != 0,
                                           e.id, [&m] { return m.next(); });
            m.frame += speed_;
            if (m.frame >= frames(e, m.pose, people)) m.frame = 0;
        }
        out.anim_id = actions_->anim_for(m.pose.anim_set, m.pose.action);
        out.frame = static_cast<std::uint8_t>(m.frame);
        return people.valid_anim(out.anim_id);
    }

private:
    struct Man {
        goc::core::IdlePose pose;
        std::uint64_t at = 0;
        std::uint32_t roll = 0;
        int frame = 0;
        std::uint8_t set = 0;
        bool known = false;
        std::uint32_t next() {
            roll = roll * 1664525u + 1013904223u;
            return roll >> 16;
        }
    };

    int frames(const goc::core::Entity& e, const goc::core::IdlePose& p, const goc::assets::PeopleBank& people) const {
        const std::uint8_t id = actions_->anim_for(p.anim_set, p.action);
        if (!people.valid_anim(id)) return 1;
        const auto& anim = people.anim(id);
        if (anim.empty()) return 1;
        const auto& fac = anim[e.facing < anim.size() ? e.facing : 0];
        return fac.frames.empty() ? 1 : static_cast<int>(fac.frames.size());
    }

    const goc::data::ActionsTable* actions_ = nullptr;
    std::uint64_t now_ = 0;
    int speed_ = 1;
    std::unordered_map<std::size_t, Man> men_;
};

}  // namespace goc::present
