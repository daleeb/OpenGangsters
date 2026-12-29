#include "data/xtx/data_file.h"

#include <algorithm>
#include <cctype>
#include <exception>
#include <fstream>
#include <map>
#include <mutex>
#include <system_error>
#include <vector>

#include "data/xtx/table_copies.h"
#include "data/xtx/xtx.h"

namespace goc::data {
namespace fs = std::filesystem;

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// strcmpi(name + len - 4, ext) (0x701586 / 0x70161A); false for a name of
// 4 chars or fewer, which 0x701470 never re-spells (@0x701563 / 0x7015F9).
bool ends_with_nocase(const std::string& name, const char* ext) {
    if (name.size() <= 4) return false;
    return lower(name.substr(name.size() - 4)) == ext;
}

struct ReadOne {
    DataFile::Status status = DataFile::Status::Missing;
    std::vector<std::uint8_t> bytes;
};

ReadOne read_one(const fs::path& root, const std::string& rel) {
    ReadOne r;
    const fs::path p = resolve_nocase(root, rel);
    if (p.empty()) return r;
    std::error_code ec;
    if (fs::is_directory(p, ec)) return r;
    std::ifstream f(p, std::ios::binary);
    const std::uintmax_t size = fs::file_size(p, ec);
    if (!f || ec) {
        r.status = DataFile::Status::OpenFailed;
        return r;
    }
    // GetFileSize + ReadFile of exactly that many bytes (0x701502-0x70154F).
    r.bytes.resize(static_cast<std::size_t>(size));
    if (size > 0)
        f.read(reinterpret_cast<char*>(r.bytes.data()), static_cast<std::streamsize>(size));
    if (static_cast<std::uintmax_t>(f.gcount()) != size) {
        r.status = DataFile::Status::ShortRead;
        r.bytes.clear();
        return r;
    }
    r.status = DataFile::Status::Ok;
    return r;
}

std::string shown(std::string_view shown_dir, const std::string& name) {
    std::string s;
    if (!shown_dir.empty()) {
        s.assign(shown_dir);
        s.push_back('\\');
    }
    s += name;
    std::replace(s.begin(), s.end(), '/', '\\');
    return s;
}

}  // namespace

fs::path resolve_nocase(const fs::path& root, std::string_view rel) {
    std::string norm(rel);
    std::replace(norm.begin(), norm.end(), '\\', '/');
    fs::path cur = root;
    std::size_t start = 0;
    while (start < norm.size()) {
        const std::size_t slash = norm.find('/', start);
        const std::string seg =
            norm.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        start = (slash == std::string::npos) ? norm.size() : slash + 1;
        if (seg.empty() || seg == ".") continue;
        std::error_code ec;
        const fs::path direct = cur / seg;
        if (fs::exists(direct, ec)) {
            cur = direct;
            continue;
        }
        const std::string want = lower(seg);
        bool found = false;
        for (fs::directory_iterator it(cur, ec), end; it != end && !ec; it.increment(ec)) {
            std::string leaf;
            try {
                leaf = it->path().filename().string();
            } catch (const std::exception&) {
                continue;   // a name the narrow code page cannot hold (as Vfs::resolve)
            }
            if (lower(std::move(leaf)) == want) {
                cur = it->path();
                found = true;
                break;
            }
        }
        if (!found) return {};
    }
    return cur;
}

std::optional<std::vector<std::uint8_t>> read_whole_file(const fs::path& root, const std::string& rel) {
    ReadOne r = read_one(root, rel);
    if (r.status != DataFile::Status::Ok) return std::nullopt;
    return std::move(r.bytes);
}

const char* data_status_text(DataFile::Status s) {
    switch (s) {
        case DataFile::Status::Ok: return "read";
        case DataFile::Status::Missing: return "not found";
        case DataFile::Status::OpenFailed: return "could not be opened";
        case DataFile::Status::ShortRead: return "short read";
    }
    return "?";
}

std::string DataFile::why() const {
    if (ok() || attempts.empty()) return {};
    std::string s = attempts.front().name + " could not be read:";
    for (std::size_t i = 0; i < attempts.size(); ++i) {
        s += i == 0 ? " " : "; ";
        s += attempts[i].name;
        s += ' ';
        s += data_status_text(attempts[i].result);
    }
    return s;
}

namespace {
// The one 0x701470 body. `name` is rewritten in place on the second-try path
// (@0x70163E-0x70166F / 0x701723-0x701754) and the rewrite is kept whatever the
// second open returns (nothing writes it back).
DataFile run_rule(const fs::path& root, std::string& name, std::string_view shown_dir) {
    DataFile out;
    auto attempt = [&](const std::string& rel, bool decode) -> bool {
        ReadOne r = read_one(root, rel);
        out.attempts.push_back({shown(shown_dir, rel), r.status});
        out.status = r.status;
        if (r.status != DataFile::Status::Ok) return false;
        if (decode) r.bytes = xtx_decode(r.bytes);
        out.text.assign(r.bytes.begin(), r.bytes.end());
        out.opened = out.attempts.back().name;
        out.decoded = decode;
        return true;
    };
    // 1. The name as given; decoded only when it ends ".xtx" (@0x701586).
    if (attempt(name, ends_with_nocase(name, ".xtx"))) return out;
    // A short read of a file that opened fails outright (@0x70154F -> 0x7015D6).
    if (out.status == DataFile::Status::ShortRead) return out;
    if (name.size() <= 4) return out;   // @0x7015F9
    if (ends_with_nocase(name, ".txt")) {
        // 2. ".txt" -> ".xtx", decoded (@0x70163E-0x70166F, 0x7016ED / 0x701709).
        name.replace(name.size() - 3, 3, "xtx");
        attempt(name, true);
    } else {
        // 3. anything else -> "txt", plain (@0x701723-0x701754).
        name.replace(name.size() - 3, 3, "txt");
        attempt(name, false);
    }
    return out;
}

struct NameRegistry {
    std::mutex m;
    std::map<std::uint32_t, RetailName> names;
    std::map<std::uint32_t, std::string> first;
};
NameRegistry& registry() {
    static NameRegistry r;
    return r;
}
}  // namespace

RetailName& retail_name(std::uint32_t addr, const char* initial) {
    NameRegistry& r = registry();
    std::lock_guard<std::mutex> lock(r.m);
    auto it = r.names.find(addr);
    if (it == r.names.end()) {
        it = r.names.emplace(addr, RetailName{addr, initial}).first;
        r.first.emplace(addr, initial);
    }
    return it->second;
}

void reset_retail_names() {
    NameRegistry& r = registry();
    std::lock_guard<std::mutex> lock(r.m);
    for (auto& [addr, n] : r.names) n.spelling = r.first[addr];
}

DataFile read_data_file(const fs::path& root, std::string_view name_in,
                        std::string_view shown_dir) {
    std::string name(name_in);   // a stack buffer: the rewrite dies with the call
    DataFile out = run_rule(root, name, shown_dir);
    use_readable_copy(root, name_in, shown_dir, out);
    return out;
}

DataFile read_data_file(const fs::path& root, RetailName& name, std::string_view shown_dir) {
    const std::string asked = name.spelling;
    DataFile out = run_rule(root, name.spelling, shown_dir);
    use_readable_copy(root, asked, shown_dir, out);
    return out;
}

DataFile read_data_file_in_dir(const fs::path& data_dir, RetailName& name) {
    const std::size_t sep = name.spelling.find_first_of("\\/");
    const std::string prefix = sep == std::string::npos ? "" : name.spelling.substr(0, sep + 1);
    const std::string asked = name.spelling.substr(prefix.size());
    std::string rel = asked;
    const std::string_view shown_dir =
        prefix.empty() ? std::string_view{} : std::string_view(prefix).substr(0, prefix.size() - 1);
    DataFile out = run_rule(data_dir, rel, shown_dir);
    use_readable_copy(data_dir, asked, shown_dir, out);
    name.spelling = prefix + rel;
    return out;
}

DataFile read_data_file(const fs::path& path) {
    std::string leaf;
    std::string dir;
    try {
        leaf = path.filename().string();
        dir = path.parent_path().filename().string();
    } catch (const std::exception&) {
        return {};
    }
    return read_data_file(path.parent_path(), leaf, dir);
}

void DataLoadError::add(const std::string& shown_file, const std::string& detail) {
    if (file.empty()) file = shown_file;
    details.push_back(detail);
}

}  // namespace goc::data
