// S0: a per-actor stream-draw trace (test / investigation only, no sim move).
//
// Retail's heavy tick (0x663EF0) runs one vt+0x4C per man, so one man's draws are one contiguous
// run of the shared rand() stream; the recode runs one pass per system, so they are split across
// passes. This wrapper records every draw of the wrapped stream together with the actor and the
// system pass that made it (DrawScope, set by the per-actor entry points OrderSystem::step_slot,
// MovementSystem::step_agent, CivilianDirector::update_one), so a later stage of the per-actor
// restructure can prove it moved only the draws it meant to (first divergence = first entry that
// differs). It forwards every call unchanged: the stream, its saved state and the sim are
// byte-identical with the trace on or off.
#pragma once

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "core/rng/rng.h"

namespace goc::core {

enum class DrawSys : std::uint8_t {
    None = 0,    // outside every per-actor entry point (the pumps, the fire, the weekly)
    Exec,        // OrderSystem::step_slot
    Walk,        // MovementSystem::step_agent
    Civilian,    // CivilianDirector::update_one
    Spy,         // SpyPatrol::tick_one
    Reporter,    // ReporterPatrol::step_walker
    HoodWander,  // World::hood_wander_one
    TailAct,     // CivilianDirector::tail_act_one
    StreetLook,  // World::street_look_one
    PoliceLook,  // World::police_look_one
};

struct DrawContext {
    std::uint32_t actor = 0;   // entity index + 1; 0 = none
    DrawSys sys = DrawSys::None;
    static DrawContext& current() {
        static thread_local DrawContext c;
        return c;
    }
};

// RAII: marks the draws made inside as one actor's, restores the outer context on exit.
class DrawScope {
public:
    DrawScope(std::size_t entity_index, DrawSys sys) : saved_(DrawContext::current()) {
        DrawContext::current() = {static_cast<std::uint32_t>(entity_index) + 1u, sys};
    }
    ~DrawScope() { DrawContext::current() = saved_; }
    DrawScope(const DrawScope&) = delete;
    DrawScope& operator=(const DrawScope&) = delete;

private:
    DrawContext saved_;
};

struct DrawEntry {
    std::uint32_t actor;
    DrawSys sys;
    std::uint32_t value;
    bool operator==(const DrawEntry& o) const {
        return actor == o.actor && sys == o.sys && value == o.value;
    }
};

enum class PlayStream { Native, GeneratedMsvc, ImportedMsvc };

class TracingRng final : public IRng {
public:
    explicit TracingRng(std::unique_ptr<IRng> inner, bool enabled = true)
        : inner_(std::move(inner)), enabled_(enabled) {}
    // Keep this object's address stable. The order context retains it
    // across an original-save overlay and a subsequent GOCS restore.
    bool uses_msvc() const override { return inner_->uses_msvc(); }
    bool imported_play() const override { return imported_; }
    void select_stream(PlayStream stream) {
        // Update provenance even when an import and a generated city use
        // identical generators. The stored state word is restored separately.
        imported_ = stream == PlayStream::ImportedMsvc;
        const bool use = stream != PlayStream::Native;
        if (use == uses_msvc()) return;
        if (use) inner_ = std::make_unique<Msvc1998Rng>();
        else inner_ = std::make_unique<DefaultRng>(1u);
    }
    bool enabled() const { return enabled_; }
    void enable(bool on) {
        if (on != enabled_) clear();
        enabled_ = on;
    }
    std::uint32_t next_u32() override {
        const std::uint32_t v = inner_->next_u32();
        if (!enabled_) return v;
        const DrawContext& c = DrawContext::current();
        entries_.push_back({c.actor, c.sys, v});
        return v;
    }
    void seed(std::uint32_t s) override { inner_->seed(s); }
    bool capture_state(std::uint64_t& out) const override { return inner_->capture_state(out); }
    bool restore_state(std::uint64_t s) override { return inner_->restore_state(s); }

    const std::vector<DrawEntry>& entries() const { return entries_; }
    void clear() { entries_.clear(); }

private:
    std::unique_ptr<IRng> inner_;
    bool enabled_;
    bool imported_ = false;
    std::vector<DrawEntry> entries_;
};

}  // namespace goc::core
