// Data\Constants.txt service — the 138 sequential tuning values the original
// loads into .data globals at every game-screen init (loader 0x72AED0; full
// file-order -> global -> consumer map).
// Values are kept positionally (index == file order); the named accessors
// cover the wired consumers and fall back to the stock value when the file is
// absent (tests without an install, partial mods).
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "data/xtx/data_file.h"

namespace goc::data {

class GameConstants {
public:
    // File-order indices (names per the stock file's comments / the deep-RE
    // global map). Only the indices with wired consumers are enumerated;
    // everything else stays reachable through at().
    enum Index : std::size_t {
        kCiviliansInCity = 0,      // dword_902770 (2000)
        kJudges = 1,               // dword_9028E4 (12)
        kAttorneys = 2,            // dword_902764 (12)
        kInitialHoods = 3,         // (5, dead)
        kStartingExplosives = 4,   // (3)
        kStartingBusinesses = 5,   // (1, dead)
        kStartingVehicles = 6,     // (1)
        kStartingMoney = 7,        // (6000)
        kPoliceInCity = 8,         // dword_902804 (400)
        kFbiInCity = 9,            // dword_902760 (100)
        kIllFearRange = 14,        // dword_902858 (128): 0x460640 L45
        kIllFearBase = 15,         // dword_902720 (0)
        kAttorneyFearRange = 26,   // dword_902744 (128): 0x4FBDC0 f.38
        kAttorneyFearBase = 27,    // dword_9027D4 (0)
        kIllHostilityRange = 40,   // dword_902850 (256): 0x460640 L43
        kIllHostilityBase = 41,    // dword_9027C4 (0)
        kAttorneyHostilityRange = 52,  // dword_902870 (128): 0x4FBDC0 f.36
        kAttorneyHostilityBase = 53,    // dword_90285C (128)
        kAttorneySquealBase = 79,      // dword_9027F0 (200): 0x4FBEC0
        kOwnerFearRange = 10,      // (100)
        kOwnerFearBase = 11,       // (-20)
        kCivilianFearRange = 12,   // (100)
        kCivilianFearBase = 13,    // (-20)
        kHoodFearRange = 16,       // dword_902778 (128)
        kHoodFearBase = 17,        // dword_9026F4 (0)
        kMayorFearRange = 30,      // dword_902810 (128)
        kMayorFearBase = 31,       // dword_902740 (0)
        kOwnerHostilityRange = 36,   // (130)
        kOwnerHostilityBase = 37,    // (20)
        kCivilianHostilityRange = 38,  // (130)
        kCivilianHostilityBase = 39,   // (20)
        kHoodHostilityRange = 42,      // dword_902830 (256)
        kHoodHostilityBase = 43,       // dword_902B44 (0)
        kPoliceHostilityRange = 44,    // POLICE_HOSTILITY_RANGE (256): constables and agents
        kPoliceHostilityBase = 45,     // POLICE_HOSTILITY_BASE (0)
        kJudgeFearRange = 28,          // dword_902AB4 (128): 0x4870E0
        kJudgeFearBase = 29,           // dword_902ABC (0)
        kJudgeHostilityRange = 54,     // dword_9028C0 (128): 0x4870E0
        kJudgeHostilityBase = 55,      // dword_902868 (128)
        kJudgeSquealBase = 81,         // dword_90280C: the judge's +0x20 channel base (0x4871C0)
        kMayorHostilityRange = 56,     // dword_9027A0 (128)
        kMayorHostilityBase = 57,      // dword_902844 (128)
        kOwnerSquealBase = 63,         // byte_90277C (125): the keeper's +0x20 baseline term (0x5A4520 L11)
        kIllegalSquealBase = 67,       // ILLEGALPERSON_SQUEAL_BASE (100): 0x462A80
        kHoodSquealBase = 69,          // HOOD_SQUEAL_BASE (100): 0x6F9720
        kPoliceSquealBase = 71,        // POLICE_SQUEAL_BASE (200): the constable vt+0x78
        kFbiSquealBase = 75,           // FBI_SQUEAL_BASE (250): the agent vt+0x78
        kReligiousSquealBase = 87,     // RELIGIOUS_LEADER_SQUEAL_BASE (200): 0x4692D0 f.24
        kMayorSquealBase = 83,         // dword_902A98: the mayor's +0x20 crime channel base (0x4C31F0)
        kLoyaltyRange = 88,        // (192)
        kLoyaltyBase = 89,         // (64)
        kOwnerCaseBribeBase = 90,  // (500)
        kOwnerCaseBribeMult = 91,  // (500)
        kOwnerBribeBase = 92,      // (200)
        kOwnerBribeMult = 93,      // (300)
        kSnitchBribeBase = 94,     // (500)
        kSnitchBribeMult = 95,     // (4)
        kAttorneyCaseBribeBase = 96,   // (5000)
        kAttorneyCaseBribeMult = 97,   // (3000)
        kAttorneyBribeBase = 98,       // (2000)
        kAttorneyBribeMult = 99,       // (2000)
        kJudgeCaseBribeBase = 100,     // (10000)
        kJudgeCaseBribeMult = 101,     // (20000)
        kJudgeBribeBase = 102,         // (4000)
        kJudgeBribeMult = 103,         // (8000)
        kMayorBribeBase = 104,         // (10000)
        kMayorBribeMult = 105,         // (10000)
        kPeopleCaseBribeBase = 106,    // (1000)
        kPeopleCaseBribeMult = 107,    // (1000)
        kPeopleBribeBase = 108,        // (300)
        kPeopleBribeMult = 109,        // (300)
        kPoliceCaseBribeBase = 110,    // (2000)
        kPoliceCaseBribeMult = 111,    // (3000)
        kPoliceBribeBase = 112,        // (500)
        kPoliceBribeMult = 113,        // (500)
        kElectionMinBlocks = 120,  // dword_902894 (100) — entry gate
        kElectionCostDivisor = 121,  // dword_902814 (4) — weekly cost = LVsum/this
        kCourtSquealAdd = 122,     // (0) investigator squeal-test addition
        kCourtLoyaltyAdd = 123,    // (100)
        kCaseAgainstMult = 124,    // (1) verdict weighing
        kCaseForMult = 125,        // (1)
        kSplitLoyalty = 126,       // (192) weekly defection: loyalty vs this
        kSplitHostility = 127,     // (64)  hostility - fear vs this
        kMayorPolicePatrolDivisor = 134,  // dword_902B38 (1320)
        kRecruitIntelligenceAdd = 135,    // (40)
        kRecruitSizeAddAvg = 136,         // (36)
        kRecruitSizeAddHigh = 137,        // (45)
        kCount = 138,
    };

    // Parse decoded Constants text: 138 sequential int tokens (comments skip).
    static std::optional<GameConstants> parse(const std::string& text);
    // Load Data\Constants.txt through read_data_file (0x72AED0 @0x72AEF3; plain
    // .txt first, the .xtx decoded as the fallback - 0x701470, no content sniff).
    static std::optional<GameConstants> load_from_dir(const std::filesystem::path& data_dir,
                                                      DataLoadError* err = nullptr);

    std::size_t size() const { return values_.size(); }
    // Value at file-order index i; `fallback` when the file was short (the
    // original's failed-read contract writes 0 — callers pass the stock value).
    std::int32_t at(std::size_t i, std::int32_t fallback = 0) const {
        return i < values_.size() ? values_[i] : fallback;
    }
    // For a custom game's own copy. A value the file did not have stays the callers' stock value.
    void set(std::size_t i, std::int32_t v) {
        if (i < values_.size()) values_[i] = v;
    }

private:
    std::vector<std::int32_t> values_;
};

// Stock-value helper: `c ? c->at(idx, stock) : stock` (nullptr = no file).
inline std::int32_t constant_or(const GameConstants* c, std::size_t idx,
                                std::int32_t stock) {
    return c ? c->at(idx, stock) : stock;
}

}  // namespace goc::data
