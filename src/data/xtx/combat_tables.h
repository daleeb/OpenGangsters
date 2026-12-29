// Combat balance tables:
//   Data/Hit Table.xtx    — 9 weapon rows x 8 range columns, base hit %.
//   Data/Damage Table.xtx — 8 weapon rows x 56 values; idx = 8*range + rand(0..7),
//                           value = wound class (1 winded .. 4 dead; 3/4 kill).
//   Data/Crime.xtx        — 61 rows keyed by order type (suspicion/sentence/
//                           investigation/risk/AI priority + strings).
// File grammar: '#' comment lines; Hit/Damage = count line then per row a length
// line + that many ints (loader sub_5A8200); Crime = TSV rows (parser sub_4A5290).
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "data/xtx/data_file.h"

namespace goc::data {

class HitDamageTables {
public:
    static std::optional<HitDamageTables> parse(const std::string& hit_text,
                                                const std::string& damage_text);
    // Loads "Hit Table.txt" and "Damage Table.txt" from data_dir through
    // read_data_file (0x5A8200 @0x5A8238 / 0x5A8300; 0x701470's .txt-first rule).
    static std::optional<HitDamageTables> load_from_dir(const std::filesystem::path& data_dir,
                                                        DataLoadError* err = nullptr);

    // Base hit % (sub_5A80A0 semantics): 0 when row < 0 or range out of bounds.
    int hit(int row, int range_cells) const;
    // Damage wound class (sub_5A8140 semantics): row[8*range + roll7]; 0 = none.
    int damage(int row, int range_cells, int roll7) const;

    std::size_t hit_rows() const { return hit_.size(); }
    std::size_t damage_rows() const { return dmg_.size(); }

    // For a custom game's own copy.
    std::vector<std::vector<int>>& edit_hit() { return hit_; }
    std::vector<std::vector<int>>& edit_damage() { return dmg_; }

private:
    std::vector<std::vector<int>> hit_;  // 9 x 8
    std::vector<std::vector<int>> dmg_;  // 8 x 56
};

struct CrimeRow {
    int order_time = 0;      // 12000 = all week
    int manpower = 0;
    int max_manpower = 0;
    int suspicion = 0;       // crime event weight (+0x0C)
    int sentence = 0;        // court sentencing weight (+0x0D)
    int investigation = 0;   // grace countdown (+0x0F)
    int risk_public = 0;
    int risk_private = 0;
    int ai_priority = 0;     // lower = scarier ("Don't Mess!")
    std::string crime;       // "kill", "extort", ... ("0" = none)
    std::string newspaper;   // "murder", ... ("0" = none)
};

class CrimeTable {
public:
    static std::optional<CrimeTable> parse(const std::string& text);
    // "crime.txt" through read_data_file (0x650EE0 @0x6523AC).
    static std::optional<CrimeTable> load_from_dir(const std::filesystem::path& data_dir,
                                                   DataLoadError* err = nullptr);

    std::size_t size() const { return rows_.size(); }
    const CrimeRow& operator[](std::size_t order_type) const { return rows_[order_type]; }
    CrimeRow& row(std::size_t order_type) { return rows_[order_type]; }   // A custom game's own copy

    // The whole week in the units of order_time (city+0x86E8). The original has one length; a custom game's
    // own table may have another, and its whole-week rows then hold that.
    static constexpr int kWeek = 12000;
    int week() const { return week_; }
    void set_week(int t) { week_ = t; }

private:
    std::vector<CrimeRow> rows_;  // 61 rows; index == order type id
    int week_ = kWeek;
};

}  // namespace goc::data
