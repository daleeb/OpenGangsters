#pragma once

#include "core/orders/order_system.h"
#include "core/move/movement.h"

namespace goc::core {

// 0x582060. The first body represents the detail itself. Each
// eligible +94 member gets the head's original goal-6 children. The
// caller cuts the head only after the last member refreshes his pose.
inline void copy_detail_pursuit(const std::vector<std::uint32_t>& bodies,
                                const Order& hunt,
                                const std::vector<MovementSystem::WorldGoal>& goals,
                                const EntityStore& entities, OrderSystem& orders,
                                MovementSystem& movement, const MovementSystem::RouteArms* arms,
                                IRng& rng) {
    if (bodies.size() < 2 || !bodies.front() || bodies.front() > entities.size()) return;
    const auto& all = entities.all();
    const bool run = movement.running(bodies.front() - 1);
    for (std::size_t k = 1; k < bodies.size(); ++k) {
        const auto id = bodies[k];
        if (!id || id > all.size() || id == bodies.front()) continue;
        const std::size_t i = id - 1;
        const Entity& m = all[i];
        if (m.detached || !m.alive || m.burning || m.custody || m.falling) continue;
        Order* old = orders.current_mutable(i);
        constexpr auto pursuit = kOrderFbiDetail | kOrderSquadCopy | kOrderSquadPursuit;
        if (!old || old->kind != OrderKind::KillPerson || (old->flags & pursuit) != pursuit) {
            // reuse a pursuit if present, otherwise install it.
            // A parked copy is replaced, never stacked under the new one.
            Order copy = hunt;
            copy.flags &= ~static_cast<std::uint32_t>(kOrderSquadGoals | kOrderPoliceShoot);
            copy.flags |= kOrderAutoIssued | pursuit;
            copy.set_phase(0);
            orders.suspend_install(i, copy, OrderSystem::SuspendRule::AsIs);
        } else {
            old->target_index1 = hunt.target_index1;
            old->target_id = hunt.target_id;
        }
        movement.ensure_agent(i);
        movement.set_controlled(i, true);
        movement.cancel_goto(i);
        movement.copy_goals(i, m, rng, arms, goals, run);
        (void)rng.next_u32();  // 0x4279C0 -> 0x5D7110 L86, goal 6 remains
    }
}

}  // namespace goc::core
