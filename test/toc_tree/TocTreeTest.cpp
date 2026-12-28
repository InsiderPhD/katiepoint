// Host test for src/util/TocTree.h (folding of nested chapter lists).
#include <cstdio>
#include <vector>

#include "src/util/TocTree.h"

static int failures = 0;
#define CHECK(cond)                                              \
  do {                                                           \
    if (!(cond)) {                                               \
      std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                \
    }                                                            \
  } while (0)

static void fill(TocTree& tree, const std::vector<int>& levels, const int pageRows, const int current) {
  CHECK(tree.allocate(static_cast<int>(levels.size())));
  for (size_t i = 0; i < levels.size(); i++) tree.levels()[i] = static_cast<uint8_t>(levels[i]);
  tree.start(pageRows, current);
}

static std::vector<int> visible(const TocTree& tree) {
  std::vector<int> out;
  for (int r = 0; r < tree.visibleCount(); r++) out.push_back(tree.entryAt(r));
  return out;
}

int main() {
  {  // Flat: every entry is a row, nothing to fold.
    TocTree t;
    fill(t, {1, 1, 1, 1}, 2, 3);
    CHECK(!t.isNested());
    CHECK((visible(t) == std::vector<int>{0, 1, 2, 3}));
    CHECK(!t.setBranchOpen(0, false));
    CHECK(t.rowOf(3) == 3);
  }
  {  // Longer than a page: folded, except the branch being read.
    TocTree t;
    fill(t, {1, 2, 2, 1, 2, 3, 3, 2, 1, 2}, 5, 5);
    CHECK(t.isNested());
    CHECK((visible(t) == std::vector<int>{0, 3, 4, 5, 6, 7, 8}));
    CHECK(t.rowOf(5) == 3);
    CHECK(t.rowOf(9) == 6);  // folded away: its parent's row
    CHECK(t.parentOf(5) == 4);
    CHECK(t.parentOf(7) == 3);
    CHECK(t.parentOf(8) == -1);
    CHECK(t.setBranchOpen(3, false));
    CHECK((visible(t) == std::vector<int>{0, 3, 8}));
    CHECK(!t.setBranchOpen(3, false));
    CHECK(t.setBranchOpen(3, true));  // an inner branch keeps its own state
    CHECK((visible(t) == std::vector<int>{0, 3, 4, 5, 6, 7, 8}));
    CHECK(!t.setBranchOpen(5, true));  // no sub-entries
  }
  {  // Fits a page: opens fully expanded.
    TocTree t;
    fill(t, {1, 2, 3, 1}, 10, 3);
    CHECK((visible(t) == std::vector<int>{0, 1, 2, 3}));
    CHECK(t.setBranchOpen(0, false));
    CHECK((visible(t) == std::vector<int>{0, 3}));
  }
  {  // One root over everything, opened from the root: its branch shows.
    TocTree t;
    fill(t, {1, 2, 2, 2, 2, 2}, 3, 0);
    CHECK(t.visibleCount() == 6);
  }
  {  // Irregular levels: a deep first entry and a skipped level.
    TocTree t;
    fill(t, {3, 1, 4, 2, 1}, 2, -1);
    CHECK((visible(t) == std::vector<int>{0, 1, 4}));
    CHECK(t.setBranchOpen(1, true));
    CHECK((visible(t) == std::vector<int>{0, 1, 2, 3, 4}));
  }
  {  // Bible-sized: 66 books, about 1,190 chapters.
    std::vector<int> levels;
    for (int b = 0; b < 66; b++) {
      levels.push_back(1);
      for (int c = 0; c < 18; c++) levels.push_back(2);
    }
    TocTree t;
    fill(t, levels, 18, 19 * 10 + 5);
    CHECK(t.visibleCount() == 66 + 18);
    CHECK(t.entryAt(t.rowOf(19 * 10 + 5)) == 19 * 10 + 5);
  }
  {  // Empty.
    TocTree t;
    CHECK(!t.allocate(0));
    CHECK(!t.isNested());
    CHECK(t.visibleCount() == 0);
  }
  if (failures == 0) std::printf("toc_tree: all passed\n");
  return failures == 0 ? 0 : 1;
}
