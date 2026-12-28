#pragma once

#include <cstdint>

// The page to go back to after a jump (chapter list, search, bookmark, clipping, percent,
// page number, chapter skip), kept apart from the footnote stack. One place, in RAM, for as
// long as the book is open. Pure state, host-tested (test/run_jump_return_test.sh).
class JumpReturn {
 public:
  struct Place {
    int spineIndex = -1;
    int page = 0;
    // The chapter's page count when `page` was recorded, 0 = not known. A different count now
    // means another layout, and visibleTextOffset places the page instead.
    int pageCount = 0;
    uint32_t visibleTextOffset = UINT32_MAX;  // UINT32_MAX = not known

    bool valid() const { return spineIndex >= 0; }
  };

  // Turning this many pages after a jump means the reader has settled there: the hint goes,
  // Back is Back again, and the next jump starts from here. The place itself is kept.
  static constexpr uint8_t SETTLED_TURNS = 3;

  // A jump away from `from`. A jump made before settling (search again, skip three chapters)
  // keeps the first place. `offer` puts up the hint and gives Back to it.
  void noteJump(const Place& from, const bool offer) {
    const bool browsing = origin.valid() && turns < SETTLED_TURNS;
    if (!browsing) {
      if (!from.valid()) return;
      origin = from;
      offered = false;
    }
    offered = offered || offer;
    turns = 0;
  }

  void notePageTurn() {
    if (turns < SETTLED_TURNS) turns++;
    if (turns >= SETTLED_TURNS) offered = false;
  }

  // The reader chose to stay: the same as having turned that many pages.
  void settle() {
    offered = false;
    turns = SETTLED_TURNS;
  }

  // There is a place to go back to (menu row, button action).
  bool available() const { return origin.valid(); }
  // The hint is up and Back returns.
  bool offersReturn() const { return offered; }

  // Takes the place to return to and remembers `here` in its stead, so returning twice goes
  // there and back.
  Place swap(const Place& here) {
    const Place to = origin;
    origin = here;
    settle();
    return to;
  }

 private:
  Place origin;
  uint8_t turns = SETTLED_TURNS;
  bool offered = false;
};
