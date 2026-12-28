#pragma once

#include <Memory.h>

#include <algorithm>
#include <cstdint>
#include <memory>

// Which rows of a nested table of contents are on screen: each entry's level, whether its
// branch is open, and the resulting list of visible rows. No I/O and no drawing, so it is
// host-tested (test/run_toc_tree_test.sh).
//
// Heap: 3 bytes per entry, once per visit to the chapter list (3.8 KB for a 1,260-entry Bible,
// under 200 bytes for most books). It cannot be a fixed array: the count is the book's. When
// the allocation fails the tree stays inactive and rows map 1:1 to entries, which is the plain
// indented list.
class TocTree {
 public:
  // Allocates for `count` entries. Fill levels() (1-based depth, in book order), then call
  // start(). False = OOM, inactive.
  bool allocate(const int count) {
    entries = 0;
    rowCount = 0;
    nested = false;
    if (count <= 0 || count > UINT16_MAX) return false;
    nodes = makeUniqueNoThrow<uint8_t[]>(count);
    rows = makeUniqueNoThrow<uint16_t[]>(count);
    if (!nodes || !rows) {
      nodes.reset();
      rows.reset();
      return false;
    }
    entries = count;
    return true;
  }
  uint8_t* levels() { return nodes.get(); }

  // Chooses the opening state. A list that fits `pageRows` starts fully open; a longer one
  // starts folded, except for the branches leading to `current` and `current`'s own.
  void start(const int pageRows, const int current) {
    if (entries == 0) return;
    for (int i = 0; i < entries; i++) nodes[i] = std::min<uint8_t>(nodes[i], LEVEL_MASK);
    for (int i = 0; i < entries && !nested; i++) nested = hasChildren(i);
    const bool allOpen = entries <= pageRows;
    for (int i = 0; i < entries; i++) setOpen(i, allOpen && hasChildren(i));
    if (current >= 0 && current < entries) {
      for (int i = current; i >= 0; i = parentOf(i)) setOpen(i, hasChildren(i));
    }
    rebuildRows();
  }

  // At least one entry has sub-entries, so there is something to fold.
  bool isNested() const { return nested; }
  int visibleCount() const { return rowCount; }
  int entryAt(const int row) const { return row >= 0 && row < rowCount ? rows[row] : 0; }

  // Row showing `entry`, or its nearest visible ancestor when it is folded away.
  int rowOf(const int entry) const {
    const uint16_t* const begin = rows.get();
    const uint16_t* const end = begin + rowCount;
    for (int i = entry; i >= 0; i = parentOf(i)) {
      const uint16_t* const it = std::lower_bound(begin, end, static_cast<uint16_t>(i));
      if (it != end && *it == i) return static_cast<int>(it - begin);
    }
    return 0;
  }

  bool hasChildren(const int entry) const {
    return entry >= 0 && entry + 1 < entries && level(entry + 1) > level(entry);
  }
  bool isOpen(const int entry) const { return entry >= 0 && entry < entries && (nodes[entry] & OPEN_BIT) != 0; }

  // The nearest entry before this one on a shallower level, -1 for a top-level entry.
  int parentOf(const int entry) const {
    if (entry <= 0 || entry >= entries) return -1;
    for (int i = entry - 1; i >= 0; i--) {
      if (level(i) < level(entry)) return i;
    }
    return -1;
  }

  // Opens or folds one branch. False when nothing changed (no sub-entries, or already so).
  bool setBranchOpen(const int entry, const bool open) {
    if (!hasChildren(entry) || isOpen(entry) == open) return false;
    setOpen(entry, open);
    rebuildRows();
    return true;
  }

 private:
  static constexpr uint8_t OPEN_BIT = 0x80;
  static constexpr uint8_t LEVEL_MASK = 0x7F;

  std::unique_ptr<uint8_t[]> nodes;  // level in the low 7 bits, OPEN_BIT
  std::unique_ptr<uint16_t[]> rows;  // visible entries in book order, rowCount of them
  int entries = 0;
  int rowCount = 0;
  bool nested = false;

  uint8_t level(const int entry) const { return nodes[entry] & LEVEL_MASK; }
  void setOpen(const int entry, const bool open) {
    nodes[entry] = static_cast<uint8_t>(level(entry) | (open ? OPEN_BIT : 0));
  }

  void rebuildRows() {
    rowCount = 0;
    int hiddenBelow = -1;  // level of the folded entry whose sub-entries are being skipped
    for (int i = 0; i < entries; i++) {
      if (hiddenBelow >= 0 && level(i) > hiddenBelow) continue;
      hiddenBelow = hasChildren(i) && !isOpen(i) ? level(i) : -1;
      rows[rowCount++] = static_cast<uint16_t>(i);
    }
  }
};
