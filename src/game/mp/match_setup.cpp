// The custom game of a match (match_setup.h).
#include "game/mp/match_setup.h"

#include <algorithm>
#include <utility>

namespace goc::game::mp {

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return out;
}

bool sound_files(const std::vector<core::ModFile>& files) {
    if (files.size() > kMaxModFiles) return false;
    std::size_t total = 0;
    std::vector<std::string> names;
    for (const core::ModFile& f : files) {
        total += f.text.size();
        if (!plain_file_name(f.name) || f.text.size() > kMaxModFileBytes || total > kMaxModBytes) return false;
        names.push_back(lower(f.name));
    }
    std::ranges::sort(names);
    return std::ranges::adjacent_find(names) == names.end();
}

}  // namespace

bool plain_file_name(std::string_view name) {
    if (name.empty() || name.size() > kMaxModName || name.front() == '.' || name.front() == ' ' ||
        name.back() == '.' || name.back() == ' ' || name.find("..") != std::string_view::npos)
        return false;
    return std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' ||
               c == '_' || c == '-';
    });
}

std::vector<std::uint8_t> pack_mod(const std::vector<core::ModFile>& files) {
    Writer w;
    w.put(static_cast<std::uint16_t>(files.size()));
    for (const core::ModFile& f : files) w.str(f.name).str(f.text);
    return std::move(w.out);
}

bool unpack_mod(std::span<const std::uint8_t> block, std::vector<core::ModFile>& out) {
    Reader r{block};
    std::vector<core::ModFile> files(r.count(kMaxModFiles));
    for (core::ModFile& f : files) {   // bytes, not str(): a table's lines and tabs stay
        const auto name = r.bytes(kMaxModName);
        f.name.assign(name.begin(), name.end());
        const auto text = r.bytes(kMaxModFileBytes);
        f.text.assign(text.begin(), text.end());
    }
    if (!r.done() || !sound_files(files)) return false;
    out = std::move(files);
    return true;
}

std::uint64_t mod_stamp(const std::vector<core::ModFile>& files) {
    if (files.empty()) return 0;
    std::uint64_t h = 1469598103934665603ull;
    for (const std::uint8_t c : pack_mod(files)) h = (h ^ c) * 1099511628211ull;
    return h ? h : 1;
}

std::optional<core::CustomGame> MatchRules::custom_game() const {
    if (!custom()) return std::nullopt;
    auto rules = core::CustomRules::parse(settings);
    if (!rules) return std::nullopt;
    return core::CustomGame{std::move(*rules), files};
}

void MatchRules::set_custom(const std::optional<core::CustomGame>& game, const std::string& mod_name) {
    settings.clear();
    mod.clear();
    files.clear();
    files_wanted = 0;
    if (!game || !game->changed()) return;
    settings = game->rules.text();
    files = game->files;
    if (files.empty()) return;
    for (const char c : mod_name)
        if (static_cast<unsigned char>(c) >= 32 && c != 127 && mod.size() < kMaxModName) mod += c;
}

bool MatchRules::custom_valid() const {
    if (settings.size() > kMaxSettingsBytes || mod.size() > kMaxModName) return false;
    const auto control = [](char c) { return static_cast<unsigned char>(c) < 32 || c == 127; };
    if (std::ranges::any_of(mod, control)) return false;
    // The lobby lists them: lines of text and nothing else.
    if (std::ranges::any_of(settings, [&](char c) { return c != '\n' && control(c); })) return false;
    if (!settings.empty()) {
        // Only the form the game writes: the same text is the same game.
        const auto rules = core::CustomRules::parse(settings);
        if (!rules || rules->text() != settings) return false;
        // Match the lobby's single-player exclusions even for received settings.
        if (rules->rival_changes() != 0 || rules->elite_hoods != 0) return false;
    }
    return sound_files(files);
}

int custom_gangs(const MatchRules& rules) {
    const auto set = rules.new_city() && rules.custom() ? core::CustomRules::parse(rules.settings) : std::nullopt;
    return set ? set->get(core::Rule::Gangs) : static_cast<int>(kMaxSeats);
}

std::vector<std::string> custom_lines(const MatchRules& rules) {
    std::vector<std::string> out;
    const auto parsed = core::CustomRules::parse(rules.settings);
    if (!parsed) return out;
    // A ready-made map keeps its own streets, shops and gangs.
    const char* idle = rules.new_city() ? "" : " (new city only)";
    for (const core::RuleDef& d : core::rule_defs())
        if (!parsed->is_stock(d.id))
            out.push_back(std::string(d.label) + ": " + core::rule_value_text(d, parsed->get(d.id)) +
                          (core::rule_needs_new_city(d.id) ? idle : ""));
    for (const auto& [kind, percent] : parsed->amounts())
        out.push_back(kind + ": " + std::to_string(percent) + "%" + idle);
    return out;
}

std::string listed_city(const MatchRules& rules) {
    if (!rules.custom()) return rules.city_name;
    constexpr std::size_t kMost = 80;   // the lobby's table takes no more
    return rules.city_name.substr(0, kMost - kCustomMark.size()) + std::string(kCustomMark);
}

std::string fit_city(const std::string& city, const std::function<bool(const std::string&)>& fits) {
    if (fits(city)) return city;
    const bool marked = city.ends_with(kCustomMark);
    std::string base = marked ? city.substr(0, city.size() - kCustomMark.size()) : city;
    const std::string tail = marked ? "..." + std::string(kCustomMark) : "...";
    while (!base.empty() && !fits(base + tail)) base.pop_back();
    return base + tail;
}

}  // namespace goc::game::mp
