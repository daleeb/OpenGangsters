// The one data-table open every Data\*.txt loader goes through — a
// port of retail's 0x701470 (sole caller thunk 0x403067; every table loader
// calls it with the ".txt" name, e.g. "Data\\economics.txt" @0x45105F).
//
// 0x701470, exactly:
//   1. Open the name AS GIVEN (CreateFileA @0x7014EE). If it opens, read all
//      of it (GetFileSize + ReadFile; a short read fails, @0x70154F); if the
//      name ends ".xtx" (strcmpi of the last 4 chars @0x701586) decode it
//      (every whole dword XOR 0xFADEDEAF @0x7015AF, every tail byte NOT
//      @0x7015CB), otherwise keep it plain. No other try is made.
//   2. It does not open and the name ends ".txt" (@0x70161A): the last three
//      chars become "xtx" (@0x70163E-0x70166F), open, read, decode
//      (@0x7016ED / 0x701709).
//   3. It does not open and the name ends anything else: the last three chars
//      become "txt" (@0x701723-0x701754), open, read plain.
//   4. Fail (return 0) when neither opens or a read comes up short. A name of
//      4 chars or fewer gets no second try (@0x701563 / 0x7015F9).
// So a plain modded Data\X.txt WINS over the shipped X.xtx; the .xtx is the
// fallback.
//
// Reductions (named): retail rewrites the caller's name buffer in place (the
// "Data\\..." literals live in writable data, so after one .xtx fallback that
// literal reads ".xtx" for the rest of the run); this port never mutates the
// name, so each open starts from the ".txt" spelling again. The two differ only
// if a .txt appears while the game runs. Names are matched without regard to
// case component by component (Windows' own rule; Linux needs it, as the VFS
// does), and either path separator is accepted.
#pragma once

#include <filesystem>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace goc::data {

struct DataFile {
    enum class Status {
        Ok,         // read in full (text holds the plain / decoded bytes)
        Missing,    // no try opened
        OpenFailed, // a file of that name exists but could not be opened
        ShortRead,  // it opened, but fewer bytes came back than its size
    };
    struct Attempt {
        std::string name;  // the name tried, as shown ("Data\economics.xtx")
        Status result = Status::Missing;
    };

    Status status = Status::Missing;
    std::string text;
    std::string opened;      // the name that was read (shown spelling)
    bool decoded = false;    // true when the XTX transform was applied
    std::string instead_of;  // B143: the file the original would read, left because it is no usable table
    std::vector<Attempt> attempts;

    bool ok() const { return status == Status::Ok; }
    // "Data\economics.txt could not be read: not found (tried Data\economics.txt,
    // Data\economics.xtx)". Empty when ok().
    std::string why() const;
};

// One retail name literal (a buffer in .data) and its current spelling. The
// registry is process-lifetime and never reset by a new game or a load (retail's
// literals are not); `reset_retail_names()` is for tests only.
struct RetailName {
    std::uint32_t retail_addr = 0;   // address of the literal in gangsters.exe
    std::string spelling;            // the bytes the buffer holds now
};
// The literal at `addr`, created from `initial` on first use.
RetailName& retail_name(std::uint32_t addr, const char* initial);
void reset_retail_names();           // tests: restore every literal to its first spelling

// `name` is relative to `root` ("Data\\economics.txt" / "Tutorials/Tutorial1.txt").
// `shown_dir`, when set, is put in front of the name in every shown name
// (a loader handed the Data folder itself passes "Data").
DataFile read_data_file(const std::filesystem::path& root, std::string_view name,
                        std::string_view shown_dir = {});

// 0x701470 on a persistent literal: runs the rule on name.spelling and keeps the
// in-place rewrite (step 3 / 4) in name.spelling whatever the second try returns.
DataFile read_data_file(const std::filesystem::path& root, RetailName& name,
                        std::string_view shown_dir = {});

// The loaders handed the Data folder itself: `name.spelling` still carries retail's
// "Data\\" prefix; the file is looked up under `data_dir` and the prefix is the
// shown directory. The rewrite lands in name.spelling as in the overload above.
DataFile read_data_file_in_dir(const std::filesystem::path& data_dir, RetailName& name);

// A binary file opened through 0x403067 (palettes, sprite banks,
// locations.dat, Names.dat ...). The first open is the name as given (never
// decoded: none ends ".xtx"); when it misses the name is rewritten "...txt" and
// that file is read plain. `bytes` holds the raw file.
inline DataFile read_data_bytes(const std::filesystem::path& root, RetailName& name,
                                std::string_view shown_dir = {}) {
    return read_data_file(root, name, shown_dir);
}

// The same, for a full path (the loaders that take one: CartTable::load ...).
DataFile read_data_file(const std::filesystem::path& path);

// Resolve `rel` under `root` matching each component without regard to case
// (an exact match first). Empty when not found.
std::filesystem::path resolve_nocase(const std::filesystem::path& root, std::string_view rel);

const char* data_status_text(DataFile::Status s);

// The bytes of a file under `root`, as they are.
std::optional<std::vector<std::uint8_t>> read_whole_file(const std::filesystem::path& root, const std::string& rel);

// Why a table load failed, for the log and the menu banner.
struct DataLoadError {
    std::string file;                  // shown name of the first table that failed
    std::string retail_text;           // retail's own message, when retail shows one
    std::vector<std::string> details;  // one line per failure, in load order

    bool empty() const { return file.empty() && details.empty(); }
    void add(const std::string& shown_file, const std::string& detail);
};

}  // namespace goc::data
