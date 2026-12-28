#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The to-be-read list: books the user means to read, in reading order, kept in
// /.crosspoint/tbr.tsv as "path<TAB>title<TAB>author<TAB>flag\n" per book.
//
// Book menus add and remove; the Saved screen shows and reorders it; the
// end-of-book screen offers its first book. Nothing stays in RAM: each call
// reads the file (at most MAX_ENTRIES lines) and frees it again.
//
// Main task only (paths() aside, which the Library calls under the render lock): "finished" comes from READING_STATS
// and RECENT_BOOKS.
namespace TbrStore {

// About 10 KB of strings while the list screen is open.
constexpr size_t MAX_ENTRIES = 50;

struct Entry {
  std::string path;
  std::string title;
  std::string author;
  bool reread = false;  // already finished when added, so being finished does not drop it
};

enum class State : uint8_t { NotListed, Listed, Full };

// What a book menu can offer for `path`. Full: not listed, and no room.
State stateOf(const std::string& path);

// Add the book at the end, or take it off if it is there. False when the list is full or the
// card refused the write.
bool toggle(const std::string& path, const std::string& title, const std::string& author);

enum class AddResult : uint8_t { Added, Listed, Finished, Full, Failed };
// Add the book at the end, unless it is listed or finished already. Failed: the list could not
// be read or saved.
AddResult add(const std::string& path, const std::string& title, const std::string& author);
// No-op (true) when the book is not listed.
bool remove(const std::string& path);
// A book file was renamed or moved.
void movePath(const std::string& oldPath, const std::string& newPath);

// The list without books finished since they were added or gone from the card; those are
// dropped from the file too. False when the file is there but cannot be read.
bool load(std::vector<Entry>& out);
bool save(const std::vector<Entry>& entries);

// Makes the list these books, in this order. Books already on it keep what is stored about them;
// the rest are looked up in the Library index. Missing files and repeats are left out.
bool setPaths(const std::vector<std::string>& paths);

// The unfinished books' paths in list order, for sorting. Never writes.
std::vector<std::string> paths();

// The first books on the list other than `currentPath`, at most `limit`.
std::vector<Entry> upNext(const std::string& currentPath, size_t limit);

}  // namespace TbrStore
