// B143: an older mod often leaves its own tables in the game's Data folder (a plain Economics.txt wins over the
// packed Economics.xtx, 0x701470). One that is the table its name says is read as the original reads it, with
// the mod's numbers. One that cannot be read stopped the game; now the copy beside it is used, and the
// log and the menu say so. The original has no such help (it raises a message box, or reads garbage).
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "data/xtx/data_file.h"

namespace goc::data {

// How well `text` serves as the table called `leaf` ("economics.txt", any case, .txt or .xtx).
enum class TableState {
    Unknown,   // not one of the game's tables: nothing to say
    Broken,    // cannot be read at all
    Short,     // reads, but has fewer rows than the game asks for, or economics' businesses in another order
    Good,
};
TableState table_state(std::string_view leaf, const std::string& text);

// `f` is what 0x701470 picked for `rel` under `root`. When that is no usable table, the first of the other ways to
// read it takes its place, if that is a good one: the same file as plain or packed text (a mod may have saved it
// either way, or as Unicode), then the .txt / .xtx beside it. DataFile::instead_of names the file that was left.
void use_readable_copy(const std::filesystem::path& root, std::string_view rel, std::string_view shown_dir, DataFile& f);

// The files left aside so far, each once: what was asked for, and what is read in its place.
struct LeftTable {
    std::string file, used;
    bool broken = false;   // else it reads, but is no whole table
};
std::vector<LeftTable> left_tables();
// Reads every table once, so that left_tables() is complete before a game starts. The names of those that are
// plain text: the original comes with packed ones only, so they are a mod's.
std::vector<std::string> check_tables(const std::filesystem::path& root);

}  // namespace goc::data
