#pragma once
#include <Epub.h>

#include <memory>

#include "../Activity.h"
#include "components/themes/BaseTheme.h"
#include "util/ButtonNavigator.h"
#include "util/HeldButtonGuard.h"
#include "util/TocTree.h"

struct Rect;

class EpubReaderChapterSelectionActivity final : public Activity {
  std::shared_ptr<Epub> epub;
  std::string epubPath;
  ButtonNavigator buttonNavigator;
  // Opened by a reader shortcut that may still be held (Select Chapter on a
  // long press): its release must not pick or move a row.
  HeldButtonGuard heldGuard;
  int currentSpineIndex = 0;
  // Index into the rows on screen, not the TOC: see tocIndexForRow().
  int selectorIndex = 0;
  // Levels and open branches. Inactive when it could not be allocated or read; the
  // list is then the plain one, every entry a row.
  TocTree tree;
  bool treeActive = false;

  // Number of items that fit on a page, derived from logical screen height.
  // This adapts automatically when switching between portrait and landscape.
  int getPageItems() const;
  // Band the rows are laid out in; its bottom strip holds the page count.
  Rect listAreaRect() const;

  // Rows in the list: the TOC entries not folded away.
  int getTotalItems() const;
  int tocIndexForRow(int row) const { return treeActive ? tree.entryAt(row) : row; }
  // Rows carry a +/- marker and the front Left/Right buttons fold and unfold.
  bool canFold() const { return treeActive && tree.isNested(); }
  // Left edge of the +/- marker's tap target, which runs to the content's right edge.
  int markerZoneX() const;
  void drawFoldMarker(int tocIndex, int rowY, bool selected) const;
  // Opens or folds an entry's branch and keeps the cursor on that entry.
  void setBranchOpen(int tocIndex, bool open);
  // Left: fold the entry, or go to its parent. Right: open it, or go to its first sub-entry.
  void collapseSelected();
  void expandSelected();

  // Row pitch; row i spans [listTopY() + i*ROW_H, + ROW_H). Shared by render()
  // and the Full Touch tap hit-testing in loop().
  static constexpr int ROW_H = uiFontScaled(34);  // was 30: a larger tap target
  int listTopY() const;

  // The Confirm action for the selected chapter, also fired by a Full Touch tap
  // on the already-selected row.
  void activateSelectedChapter();

 public:
  explicit EpubReaderChapterSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                              const std::shared_ptr<Epub>& epub, const std::string& epubPath,
                                              const int currentSpineIndex)
      : Activity("EpubReaderChapterSelection", renderer, mappedInput),
        epub(epub),
        epubPath(epubPath),
        currentSpineIndex(currentSpineIndex) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isReaderActivity() const override { return true; }
  bool handlesDirectTouch() const override { return true; }
};
