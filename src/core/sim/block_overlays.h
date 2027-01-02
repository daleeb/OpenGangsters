// The City Plan's per-block display bytes and the lot
// record rules behind them.
//
//   block+0x73  security  0x555F30 (thunk 0x405132): the ceiling average of
//               the local gang's own / racket-held inner lots' vt+0xE4
//               (0x524720), or 0xFF when none counts.
//   block+0x72  hostility 0x555C10 (thunk 0x403E40): the ceiling average of
//               0x5A4400(vt+0xA8 record, local) over the inner lots the
//               local gang knows (vt+0x90 0x5256A0), 0 when none.
//   0x558C70    (thunk 0x407F3B) the hostility arm's gate: any inner lot of
//               type 1..10 known to the local gang.
//   0x4EB070 the create-time refresh: every block, security then
//               hostility.
// Both bytes are runtime-only (the block ctor 0x545890 zeroes them and
// the serializer 0x54F460 never writes them): CityGrid keeps them as display
// caches, never saved or digested.
#pragma once

#include <cstddef>
#include <array>
#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/sim/gang.h"

namespace goc::core {

// vt+0xE4 0x524720 on a master cell: 0..15 men standing on it.
// lot_security (0x524720) lives in core/sim/lot_security.h (one body).

// What the mayor and the police chief think of each gang, at the master cells of City Hall and the police
// headquarters. The occupier of those two (cell+0x2C) is the office (city+9212, ctor 0x4C2E20; city+9200, ctor
// 0x56BCD0), not the man: its base ctor 0x5F1960 keeps one list pointer at both +0x18 and +0x1C, where 0x5A4400 reads
// hostility and fear, so the view shows the same colour for ever. World::civic_moods fills this with the option only.
struct CivicMoods {
    struct Head {
        int col = -1, row = -1;
        PerGang<std::uint8_t> hostility{}, fear{};
    };
    std::array<Head, 2> heads;
};

// 0x5A4400 on the vt+0xA8 record of a master cell toward gang g: -1 = no
// record. Order (cell_owner_of): the runner person, the gang command of a
// gang-run lot (cmd+0x18+g, +0x1C = 0), the keeper (occ_hostility / occ_fear).
int lot_record_hostility(const Cell& master, int g,
                         const std::vector<Entity>* entities,
                         const std::vector<GangDef>* gangs,
                         const CivicMoods* civic = nullptr);

// vt+0x5C || vt+0x64 of the local command: run by it, or racket-held by it.
bool lot_owned_or_held_by(const Cell& master, int local);

// 0x555F30: the value stored at block+0x73 (0xFF = none).
std::uint8_t block_security_value(const CityGrid& grid, std::size_t blk, int local,
                                  const std::vector<Entity>* entities);
// 0x555C10: the value stored at block+0x72.
std::uint8_t block_hostility_value(const CityGrid& grid, std::size_t blk, int local,
                                   const std::vector<Entity>* entities,
                                   const std::vector<GangDef>* gangs,
                                   const CivicMoods* civic = nullptr);
// 0x558C70.
bool block_any_known_lot(const CityGrid& grid, std::size_t blk, int local);

// Recompute and store one block's byte (the display cache is mutable).
void refresh_block_security(const CityGrid& grid, std::size_t blk, int local,
                            const std::vector<Entity>* entities);
void refresh_block_hostility(const CityGrid& grid, std::size_t blk, int local,
                             const std::vector<Entity>* entities,
                             const std::vector<GangDef>* gangs,
                             const CivicMoods* civic = nullptr);
// 0x4EB070.
void refresh_all_block_overlays(const CityGrid& grid, int local,
                                const std::vector<Entity>* entities,
                                const std::vector<GangDef>* gangs,
                                const CivicMoods* civic = nullptr);

}  // namespace goc::core
