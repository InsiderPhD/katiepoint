// Host test for src/activities/reader/JumpReturn.h (back to the page before a jump).
#include <cstdio>

#include "src/activities/reader/JumpReturn.h"

static int failures = 0;
#define CHECK(cond)                                              \
  do {                                                           \
    if (!(cond)) {                                               \
      std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                \
    }                                                            \
  } while (0)

static JumpReturn::Place at(const int spine, const int page) { return {spine, page, 20, UINT32_MAX}; }

int main() {
  {  // One jump and back, and back again.
    JumpReturn j;
    CHECK(!j.available() && !j.offersReturn());
    j.noteJump(at(3, 7), true);
    CHECK(j.available() && j.offersReturn());
    const auto to = j.swap(at(9, 1));
    CHECK(to.spineIndex == 3 && to.page == 7);
    CHECK(j.available() && !j.offersReturn());
    CHECK(j.swap(at(3, 7)).spineIndex == 9);
  }
  {  // Jumps made while looking around keep the first place.
    JumpReturn j;
    j.noteJump(at(3, 7), true);
    j.notePageTurn();
    j.noteJump(at(9, 2), true);
    j.notePageTurn();
    j.notePageTurn();
    CHECK(j.offersReturn());
    j.noteJump(at(12, 0), true);
    CHECK(j.swap(at(1, 1)).spineIndex == 3);
  }
  {  // Settled: the hint goes, the place stays, the next jump starts here.
    JumpReturn j;
    j.noteJump(at(3, 7), true);
    for (int i = 0; i < JumpReturn::SETTLED_TURNS; i++) j.notePageTurn();
    CHECK(j.available() && !j.offersReturn());
    j.noteJump(at(9, 5), true);
    CHECK(j.offersReturn());
    CHECK(j.swap(at(1, 1)).spineIndex == 9);
  }
  {  // Stay Here: as settled, at once.
    JumpReturn j;
    j.noteJump(at(3, 7), true);
    j.settle();
    CHECK(j.available() && !j.offersReturn());
    j.noteJump(at(9, 5), true);
    CHECK(j.swap(at(1, 1)).spineIndex == 9);
  }
  {  // A chapter skip is remembered without taking Back over.
    JumpReturn j;
    j.noteJump(at(3, 7), false);
    CHECK(j.available() && !j.offersReturn());
    j.noteJump(at(4, 0), false);
    CHECK(j.swap(at(5, 0)).spineIndex == 3);
  }
  {  // A skip during a look-up does not take the offer away.
    JumpReturn j;
    j.noteJump(at(3, 7), true);
    j.noteJump(at(9, 0), false);
    CHECK(j.offersReturn());
  }
  {  // After a return the next jump starts from the restored page.
    JumpReturn j;
    j.noteJump(at(3, 7), true);
    j.swap(at(9, 1));
    j.noteJump(at(3, 7), true);
    CHECK(j.swap(at(10, 0)).spineIndex == 3);
  }
  {  // No page on screen to come back to.
    JumpReturn j;
    j.noteJump({}, true);
    CHECK(!j.available() && !j.offersReturn());
  }
  if (failures == 0) std::printf("jump_return: all passed\n");
  return failures == 0 ? 0 : 1;
}
