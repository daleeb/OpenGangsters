#include "game/ui/window_stack.h"

#include <algorithm>

namespace goc::game::ui {

namespace {

constexpr std::size_t idx(WindowId id) { return static_cast<std::size_t>(id); }

}  // namespace

void WindowStack::bind(WindowId id, Window& w) {
    wins_[idx(id)] = &w;
    // A multi-instance window has no default entry: its entries come from its instances.
    if (w.multi_instance())
        z_.erase(std::remove_if(z_.begin(), z_.end(),
                                [id](const ZEntry& e) { return e.id == id; }),
                 z_.end());
}

void WindowStack::reset_order() {
    z_.clear();
    for (const WindowId id : kInitialZ) {
        const Window* w = wins_[idx(id)];
        if (w && w->multi_instance()) continue;
        z_.push_back(ZEntry{id, 0, 0});
    }
    was_up_.fill(false);
    seen_stamp_.fill(0);
}

std::size_t WindowStack::band_start() const {
    std::size_t i = 0;
    while (i < z_.size() && is_tooltip(z_[i].id)) ++i;
    return i;
}

// 0x62CC00 0x62E830 L94: (re)link before head->next = the front of the floating band.
void WindowStack::bring_to_front(WindowId id, std::uint32_t key, std::uint64_t seen) const {
    if (is_pinned(id)) return;
    auto at = std::find_if(z_.begin(), z_.end(),
                           [&](const ZEntry& e) { return e.id == id && e.key == key; });
    if (at != z_.end()) z_.erase(at);
    z_.insert(z_.begin() + static_cast<std::ptrdiff_t>(band_start()), ZEntry{id, key, seen});
}

void WindowStack::raise(WindowId id, std::uint32_t key) {
    if (is_pinned(id)) return;
    auto at = std::find_if(z_.begin(), z_.end(),
                           [&](const ZEntry& e) { return e.id == id && e.key == key; });
    if (at == z_.end()) return;
    bring_to_front(id, key, at->seen);
}

void WindowStack::sync() const {
    struct Pending {
        WindowId id;
        std::uint32_t key;
        std::uint64_t stamp;
    };
    std::vector<Pending> pending;
    std::vector<ZInstance> inst;
    for (std::size_t i = 0; i < kWindowCount; ++i) {
        const Window* w = wins_[i];
        if (!w) continue;
        const WindowId id = static_cast<WindowId>(i);
        if (w->multi_instance()) {
            inst.clear();
            w->z_instances(inst);
            z_.erase(std::remove_if(z_.begin(), z_.end(),
                                    [&](const ZEntry& e) {
                                        if (e.id != id) return false;
                                        return std::none_of(inst.begin(), inst.end(),
                                                            [&](const ZInstance& zi) {
                                                                return zi.key == e.key;
                                                            });
                                    }),
                     z_.end());
            for (const ZInstance& zi : inst) {
                const auto at = std::find_if(z_.begin(), z_.end(), [&](const ZEntry& e) {
                    return e.id == id && e.key == zi.key;
                });
                if (at == z_.end() || zi.stamp > at->seen) pending.push_back({id, zi.key, zi.stamp});
            }
            continue;
        }
        const bool up = w->is_up();
        const std::uint64_t st = w->open_stamp();
        if (up && !was_up_[i]) {
            pending.push_back({id, 0, next_open_stamp()});
        } else if (up && st > seen_stamp_[i]) {
            pending.push_back({id, 0, st});
        }
        was_up_[i] = up;
        seen_stamp_[i] = std::max(seen_stamp_[i], st);
    }
    // Ascending stamp: the last created ends front-most (each create links at the front).
    std::stable_sort(pending.begin(), pending.end(),
                     [](const Pending& a, const Pending& b) { return a.stamp < b.stamp; });
    for (const Pending& p : pending) bring_to_front(p.id, p.key, p.stamp);
}

const Window* WindowStack::grabber() const {
    for (const Window* w : wins_)
        if (w && w->grabs()) return w;
    return nullptr;
}

void WindowStack::layout(const FrameContext& fc) {
    for (Window* w : wins_)
        if (w) w->layout(fc);
    sync();
}

std::vector<WindowId> WindowStack::z_order() const {
    std::vector<WindowId> out;
    out.reserve(z_.size());
    for (const ZEntry& e : z_) out.push_back(e.id);
    return out;
}

std::optional<WindowId> WindowStack::click(FrameContext& fc, float x, float y) {
    sync();
    // 0x62D850 L126: under a grab only the grabbing window is asked; the clock keeps its own
    // path.
    const Window* grab = grabber();
    const std::vector<ZEntry> walk = z_;
    for (const ZEntry& e : walk) {
        Window* w = get(e.id);
        if (!w) continue;
        if (grab && w != grab && e.id != WindowId::Clock) continue;
        const bool took = w->multi_instance() ? w->click_instance(fc, e.key, x, y)
                                              : w->click(fc, x, y);
        if (!took) continue;
        if (!is_pinned(e.id)) {
            const std::uint64_t st = next_open_stamp();
            bring_to_front(e.id, e.key, st);
            if (w->multi_instance()) w->on_raised(e.key, st);
        }
        return e.id;
    }
    return std::nullopt;
}

std::optional<WindowId> WindowStack::press_right(const FrameContext& fc, float x, float y) {
    sync();
    const Window* grab = grabber();
    const std::vector<ZEntry> walk = z_;
    for (const ZEntry& e : walk) {
        Window* w = get(e.id);
        if (!w || is_pinned(e.id)) continue;
        if (grab && w != grab) continue;
        const int c = w->multi_instance() ? w->hit_instance(fc, e.key, x, y) : w->hit(fc, x, y);
        if (c < 0) continue;
        const std::uint64_t st = next_open_stamp();
        bring_to_front(e.id, e.key, st);
        if (w->multi_instance()) w->on_raised(e.key, st);
        return e.id;
    }
    return std::nullopt;
}

int WindowStack::cursor(const FrameContext& fc, float x, float y) const {
    sync();
    const Window* grab = grabber();
    int want = kClientCursor;
    for (const ZEntry& e : z_) {
        if (want != kClientCursor) break;
        const Window* w = get(e.id);
        if (!w) continue;
        if (grab && w != grab && e.id != WindowId::Clock) continue;
        const int c = w->multi_instance() ? w->hit_instance(fc, e.key, x, y) : w->hit(fc, x, y);
        if (c >= 0) want = c;
    }
    return want;
}

std::optional<WindowId> WindowStack::topmost(const FrameContext& fc, float x,
                                             float y, std::uint32_t* key) const {
    // Merge 55: z_ holds the per-instance entries (a watch window answers per key).
    for (const ZEntry& e : z_) {
        const Window* w = get(e.id);
        if (!w) continue;
        const int c = w->multi_instance() ? w->hit_instance(fc, e.key, x, y) : w->hit(fc, x, y);
        if (c >= 0) {
            if (key) *key = e.key;
            return e.id;
        }
    }
    return std::nullopt;
}

void WindowStack::draw(FrameContext& fc) {
    sync();
    const std::vector<ZEntry> walk = z_;
    for (auto it = walk.rbegin(); it != walk.rend(); ++it) {
        Window* w = get(it->id);
        if (!w) continue;
        if (w->multi_instance()) w->draw_instance(fc, it->key);
        else w->draw(fc);
    }
}

}  // namespace goc::game::ui
