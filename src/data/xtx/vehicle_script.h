// S1: the vehicle mover's static data (retail 0x6A5150 VehicleScript.vs loader, the
// dword_8FCD70 tan table of 0x6AF560, the seven 11-byte traffic type records of section 14).
// Pure data and parsers; nothing here drives a car yet (the mover core is S3).
//
// VehicleScript.vs (reader 0x6A5150 -> 0x4015C3 -> 0x6A4AC0 -> 0x402293 -> 0x6A4620):
//   u16 scriptCount                                   (0x6A5150 via 0x407A0E, 2 bytes)
//   per script: 59 bytes read and discarded (4,4,1,1, 11 x 4, 5 x 1; 0x6A4AC0 @),
//               u16 stepCount, char name[50],
//               stepCount x step { u16 n (+4), u8 turn (+0), u16 len (+2),
//                                  n x sub-step { u8 op, u8 arg, u16 trigger } }   (0x6A4620)
// The stock file (2,003 bytes) is consumed exactly: 14 scripts, 71 steps.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace goc::data {

// One 4-byte sub-step (0x613DC0 reads op / arg / trigger).
struct VehicleScriptSub {
    std::uint8_t op = 0;
    std::uint8_t arg = 0;
    std::uint16_t trigger = 0;  // read as i16 by 0x613DC0; stock values are small and positive
};

// One 12-byte step: the heading turn byte, the segment length and its sub-steps.
struct VehicleScriptStep {
    std::uint8_t turn = 0;  // +0
    std::uint16_t len = 0;  // +2
    std::vector<VehicleScriptSub> subs;  // +8 array of +4 count
};

struct VehicleScript {
    std::string name;
    std::vector<VehicleScriptStep> steps;
};

// Script ids by position in the stock file.
enum VehicleScriptId : int {
    kScriptTurnRightSlow = 0,
    kScriptTurnLeftSlow = 1,
    kScriptPark = 2,
    kScriptPullOut = 3,
    kScriptUTurn = 4,
    kScriptDriveAround = 5,
    kScriptSkidRight1 = 6,
    kScriptSkidLeft1 = 7,
    kScriptPullIn2 = 8,
    kScriptPullOut2 = 9,
    kScriptChangeToLeftLane = 10,
    kScriptChangeToRightLane = 11,
    kScriptPullOutFromParked = 12,
    kScriptPullInFromParked = 13,
};

struct VehicleScriptTable {
    std::vector<VehicleScript> scripts;

    // 0x6A5150 over the whole file bytes. nullopt on a short read (retail's reader ANDs every
    // read's success; a failure leaves the manager partly filled and the load reports false).
    static std::optional<VehicleScriptTable> parse(const std::vector<std::uint8_t>& bytes);
    // Opens `Graphics\VehicleScript.vs` under `game_root` (component-wise case-insensitive).
    static std::optional<VehicleScriptTable> load(const std::filesystem::path& game_root);

    const VehicleScript* script(int id) const {
        return id >= 0 && static_cast<std::size_t>(id) < scripts.size() ? &scripts[static_cast<std::size_t>(id)]
                                                                       : nullptr;
    }
};

// dword_8FCD70[0..32] = (int)(tan(q * 3.1415926536 * 0.0078125) * 65536.0), truncated by __ftol
// (0x6AF560 @0x6AF667-0x6AF69E; the second loop of the routine). [32] = 0x10000 (45 degrees).
const std::array<std::int32_t, 33>& vehicle_tan16();

// The seven 11-byte traffic type records (section 14's u8[77], city+9446; byte-identical in all
// 19 pristine files). Field names follow the mover's reads (0x611300 / 0x613680).
struct TrafficTypeRecord {
    std::array<std::uint8_t, 11> b{};
    std::uint8_t speed_class() const { return b[0]; }
    std::uint8_t speed_unmounted() const { return b[4]; }  // 0x611300 L263: byte 4 (byte 5 when +0x54 & 1)
    std::uint8_t speed_mounted() const { return b[5]; }
    std::uint8_t heading_shift() const { return b[7]; }  // 0x613680 L24: heading << typeRec[7]
    std::uint8_t seat_units() const { return b[10]; }  // 0x610F50: 12 * typeRec[10] door-timer bytes
};
constexpr std::size_t kTrafficTypeRecords = 7;
constexpr std::size_t kTrafficTypeRecordBytes = 11;

// The stock bank (md5 05ab0b92...): used when no section-14 bank is at hand.
const std::array<TrafficTypeRecord, kTrafficTypeRecords>& stock_traffic_type_records();
// Splits a section-14 u8[77] block into the seven records.
std::array<TrafficTypeRecord, kTrafficTypeRecords> traffic_type_records_from(
    const std::array<std::uint8_t, kTrafficTypeRecords * kTrafficTypeRecordBytes>& block);

}  // namespace goc::data
