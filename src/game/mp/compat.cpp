#include "game/mp/compat.h"

#include "core/sim/save_state.h"
#include "data/xtx/data_file.h"
#include "game/app_assets.h"
#include "game/update_check.h"
#include "platform/vfs/vfs.h"

namespace goc::game::mp {

namespace {

// What AppAssets and the city generator feed the simulation. Text tables are compared after
// decoding, so a plain .txt and the packed .xtx of the same table agree.
constexpr const char* kSimFiles[] = {
    "Data\\Business Suspicion.txt", "Data\\CART.txt", "Data\\Character Generation.txt",
    "Data\\Constants.txt", "Data\\crime.txt", "Data\\Damage Table.txt", "Data\\economics.txt",
    "Data\\Empty Land Cost.txt", "Data\\Export Ratio.txt", "Data\\Hit Table.txt", "Data\\Hoods.txt",
    "Data\\illegal economics.txt", "Data\\Illegal Profit.txt", "Data\\Income Groups.txt",
    "Data\\Land Value Reductions.txt", "Data\\Market Share.txt", "Data\\ProfitTableFactors.txt",
    "Data\\RunningCosts.txt", "Data\\Street.hor", "Data\\Street.ver", "Data\\Names\\Names.dat",
    "graphics\\actions.txt", "graphics\\Map Graphics\\locations.dat",
    "graphics\\VehicleAndStreetFurnitureSprites.dat", "graphics\\Damage.dat", "Graphics\\VehicleScript.vs",
    "Graphics\\Menu\\Heads.dat", "Graphics\\Interface\\640\\Heads.dat"};
constexpr std::size_t kMostFiles = 64;

}  // namespace

std::uint64_t data_file_hash(const platform::Vfs& vfs, const std::string& name) {
    const data::DataFile f = data::read_data_file(vfs.root(), name);
    if (!f.ok()) return 0;
    std::uint64_t h = 1469598103934665603ull;
    for (const char c : f.text) {
        h ^= static_cast<std::uint8_t>(c);
        h *= 1099511628211ull;
    }
    return h ? h : 1;
}

std::string city_file(const std::string& city) {
    if (city.rfind("new:", 0) == 0) return {};
    if (city.rfind("mp:", 0) == 0) return "Multiplayer Scenarios\\" + city.substr(3) + ".dat";
    return "Scenarios\\" + city + ".dat";
}

Compat local_compat(const platform::Vfs& vfs) {
    Compat c;
    c.build = update_check::built_in_version();
    c.rules = core::current_save_version();
    for (const char* name : kSimFiles) c.files.push_back({name, data_file_hash(vfs, name)});
    // B115: a match uses the people file of the host's language (Session::inject_tables), so both count.
    for (const bool german : {false, true}) {
        const std::string people = people_bank_file(german, true).name;
        c.files.push_back({people, data_file_hash(vfs, people)});
    }
    return c;
}

std::string compat_problem(const Compat& host, const Compat& guest) {
    if (host.protocol != guest.protocol || host.build != guest.build || host.rules != guest.rules) {
        if (host.build != guest.build)
            return "The host plays version " + host.build + " and you have " + guest.build +
                   ". Both need the same version.";
        return "You and the host have different builds of version " + host.build +
               ". Both need the same one.";
    }
    for (const Compat::File& f : host.files) {
        const Compat::File* mine = nullptr;
        for (const Compat::File& g : guest.files)
            if (g.name == f.name) mine = &g;
        if (!mine || mine->hash != f.hash)
            return "Your game files differ from the host's: " + f.name + ".";
    }
    if (guest.files.size() != host.files.size()) return "Your game files differ from the host's.";
    return {};
}

void put(Writer& w, const Compat& c) {
    w.put(c.protocol).str(c.build).put(c.rules).put(static_cast<std::uint16_t>(c.files.size()));
    for (const Compat::File& f : c.files) w.str(f.name).put(f.hash);
}

void get(Reader& r, Compat& c) {
    c.protocol = r.get<std::uint16_t>();
    c.build = r.str(32);
    c.rules = r.get<std::uint32_t>();
    c.files.resize(r.count(kMostFiles));
    for (Compat::File& f : c.files) {
        f.name = r.str(80);
        f.hash = r.get<std::uint64_t>();
    }
}

}  // namespace goc::game::mp
