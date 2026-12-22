// The retail outcome -> end-reel table (0x72C570, cases 2..15)
// and its follow-up reel (L172: "<name>0.smk", played by 0x72C910 when the reel
// stops with the left button up). The install ships no "<name>0.smk"; the follow-up open
// fails and state 12 ends, so the caller must treat a missing follow-up as a silent no-op.
#pragma once

#include <string>

#include "core/sim/gang.h"

namespace goc::game {

// Outcome byte -> the CUT/*.smk cutscene reel. Empty = no reel
// (None / Aborted).
inline const char* outcome_reel(core::Outcome o) {
    switch (o) {
        case core::Outcome::WinEliminate: return "Video/CUT/eliminate competition.smk";
        case core::Outcome::WinMayor: return "Video/CUT/become mayor.smk";
        case core::Outcome::WinStraight: return "Video/CUT/Go straight.smk";
        case core::Outcome::WinMoney: return "Video/CUT/win money.smk";
        case core::Outcome::WinTerritory: return "Video/CUT/win territory.smk";
        case core::Outcome::WinPower: return "Video/CUT/win power.smk";
        case core::Outcome::LoseKilled: return "Video/CUT/killed.smk";
        case core::Outcome::LoseBankrupt: return "Video/CUT/Bankrupt.smk";
        case core::Outcome::LosePrison: return "Video/CUT/prison.smk";
        case core::Outcome::LoseChair: return "Video/CUT/chair.smk";
        case core::Outcome::LoseElection: return "Video/CUT/lose election.smk";
        case core::Outcome::LoseMoney: return "Video/CUT/lose money.smk";
        case core::Outcome::LoseTerritory: return "Video/CUT/lose territory.smk";
        case core::Outcome::LosePower: return "Video/CUT/lose power.smk";
        default: return "";
    }
}

// The queued follow-up: the reel's stem + "0.smk"; empty when there is no reel.
inline std::string outcome_followup_reel(core::Outcome o) {
    std::string r = outcome_reel(o);
    if (r.empty()) return r;
    return r.substr(0, r.size() - 4) + "0.smk";
}

}  // namespace goc::game
