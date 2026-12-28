#include "EpubReaderChapterSelectionActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/TouchListNav.h"

namespace {
// Right-hand strip of a row that belongs to the +/- marker, on rows that have one.
constexpr int MARKER_ZONE_W = uiFontScaled(48);
}  // namespace

int EpubReaderChapterSelectionActivity::getTotalItems() const {
  return treeActive ? tree.visibleCount() : epub->getTocItemsCount();
}

int EpubReaderChapterSelectionActivity::markerZoneX() const {
  // Mirrors render()'s contentX + contentWidth: only landscape CCW has a gutter on the right.
  const bool gutterRight = renderer.getOrientation() == GfxRenderer::Orientation::LandscapeCounterClockwise;
  return renderer.getScreenWidth() - (gutterRight ? 30 : 0) - MARKER_ZONE_W;
}

void EpubReaderChapterSelectionActivity::drawFoldMarker(const int tocIndex, const int rowY, const bool selected) const {
  constexpr int ARM = uiFontScaled(6);
  constexpr int STROKE = 2;
  const int cx = markerZoneX() + MARKER_ZONE_W / 2;
  const int cy = rowY + ROW_H / 2;
  renderer.fillRect(cx - ARM, cy - STROKE / 2, ARM * 2, STROKE, !selected);
  if (!tree.isOpen(tocIndex)) renderer.fillRect(cx - STROKE / 2, cy - ARM, STROKE, ARM * 2, !selected);
}

void EpubReaderChapterSelectionActivity::setBranchOpen(const int tocIndex, const bool open) {
  {
    RenderLock lock(*this);  // render() walks the rows this rebuilds
    if (!tree.setBranchOpen(tocIndex, open)) return;
    selectorIndex = tree.rowOf(tocIndex);
  }
  requestUpdate();
}

void EpubReaderChapterSelectionActivity::collapseSelected() {
  const int tocIndex = tocIndexForRow(selectorIndex);
  if (tree.isOpen(tocIndex)) {
    setBranchOpen(tocIndex, false);
    return;
  }
  const int parent = tree.parentOf(tocIndex);
  if (parent < 0) return;
  selectorIndex = tree.rowOf(parent);
  requestUpdate();
}

void EpubReaderChapterSelectionActivity::expandSelected() {
  const int tocIndex = tocIndexForRow(selectorIndex);
  if (!tree.hasChildren(tocIndex)) return;
  if (!tree.isOpen(tocIndex)) {
    setBranchOpen(tocIndex, true);
    return;
  }
  selectorIndex++;  // an open entry's first sub-entry is the next row
  requestUpdate();
}

// Top edge of the first row's highlight band. Mirrors render()'s
// fillRect(..., 60 + contentY + row * 30 - 2, ..., 30): the band starts 2px
// above the text baseline row. Keep in sync with render() or taps land on the
// wrong row.
int EpubReaderChapterSelectionActivity::listTopY() const {
  const bool isPortraitInverted = renderer.getOrientation() == GfxRenderer::Orientation::PortraitInverted;
  const int hintGutterHeight = isPortraitInverted ? 50 : 0;
  return 60 + hintGutterHeight - 2;
}

// The band the rows live in: below the title, above the hint row. Its bottom
// strip carries the page count, the same as on every other scrollable screen
// (BaseTheme::pageIndicatorRect).
Rect EpubReaderChapterSelectionActivity::listAreaRect() const {
  const bool isPortraitInverted = renderer.getOrientation() == GfxRenderer::Orientation::PortraitInverted;
  const int hintGutterHeight = isPortraitInverted ? 50 : 0;
  const int startY = 60 + hintGutterHeight;
  // Whichever is taller: the classic one-row hint strip, or what this board's
  // hints really occupy (the touch action bar is taller than a row).
  const int bottomReserve = std::max(ROW_H, UITheme::getHintReserve(renderer, 30, 50).bottom);
  return Rect{0, startY, renderer.getScreenWidth(), renderer.getScreenHeight() - startY - bottomReserve};
}

int EpubReaderChapterSelectionActivity::getPageItems() const {
  // Clamp to at least one item to avoid division by zero and empty paging.
  return std::max(1, GUI.contentHeightWithoutIndicator(listAreaRect()) / ROW_H);
}

void EpubReaderChapterSelectionActivity::onEnter() {
  Activity::onEnter();
  heldGuard.arm(mappedInput);

  if (!epub) {
    return;
  }

  const int currentTocIndex = std::max(0, epub->getTocIndexForSpineIndex(currentSpineIndex));
  selectorIndex = currentTocIndex;
  treeActive = false;
  if (tree.allocate(epub->getTocItemsCount())) {
    if (epub->readTocLevels(tree.levels())) {
      tree.start(getPageItems(), currentTocIndex);
      treeActive = true;
      selectorIndex = tree.rowOf(currentTocIndex);
    }
  } else if (epub->getTocItemsCount() > 0) {
    LOG_ERR("CHAP", "No memory to fold %d chapters", epub->getTocItemsCount());
  }

  // Trigger first update
  requestUpdate();
}

void EpubReaderChapterSelectionActivity::onExit() { Activity::onExit(); }

// The Confirm short-press body, also fired by a Full Touch tap on the selected row.
void EpubReaderChapterSelectionActivity::activateSelectedChapter() {
  const int tocIndex = tocIndexForRow(selectorIndex);
  const auto newSpineIndex = epub->getSpineIndexForTocIndex(tocIndex);
  if (newSpineIndex == -1) {
    ActivityResult result;
    result.isCancelled = true;
    setResult(std::move(result));
    finish();
  } else {
    setResult(ChapterResult{newSpineIndex, tocIndex});
    finish();
  }
}

void EpubReaderChapterSelectionActivity::loop() {
  if (heldGuard.consume(mappedInput)) return;

  const int pageItems = getPageItems();
  const int totalItems = getTotalItems();

#if FREEINK_CAP_TOUCH
  // Full Touch: first tap on a row moves the cursor there; a second tap on the
  // already-selected row opens the chapter. Rows are page-relative, so the
  // tapped item is the current page start plus the row.
  if (CrossPointSettings::FULL_TOUCH_UI) {
    int lx, ly;
    const TouchListNav::Contact contact = TouchListNav::touchContact(mappedInput, lx, ly);
    if (contact != TouchListNav::Contact::None) {
      const int top = listTopY();
      const int row = (ly - top) / ROW_H;
      if (ly >= top && row >= 0 && row < pageItems) {
        const int pageStartIndex = selectorIndex / pageItems * pageItems;
        const int itemIndex = pageStartIndex + row;
        if (itemIndex < totalItems) {
          const int tocIndex = tocIndexForRow(itemIndex);
          if (contact == TouchListNav::Contact::Tap && canFold() && lx >= markerZoneX() && tree.hasChildren(tocIndex)) {
            setBranchOpen(tocIndex, !tree.isOpen(tocIndex));
            return;
          }
          const bool activate = TouchListNav::tapActivates(mappedInput, contact, itemIndex, selectorIndex);
          const bool moved = itemIndex != selectorIndex;
          selectorIndex = itemIndex;
          if (activate) {
            activateSelectedChapter();
          } else if (moved) {
            requestUpdate();
          }
          return;
        }
      }
      // Dead space (title bar, below the last row): no action.
    }
  }
#endif

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateSelectedChapter();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    ActivityResult result;
    result.isCancelled = true;
    setResult(std::move(result));
    finish();
  }

  // A nested list gives the front pair to folding and steps with the side pair alone.
  using Button = MappedInputManager::Button;
  const auto next = [this, totalItems] {
    selectorIndex = ButtonNavigator::nextIndex(selectorIndex, totalItems);
    requestUpdate();
  };
  const auto previous = [this, totalItems] {
    selectorIndex = ButtonNavigator::previousIndex(selectorIndex, totalItems);
    requestUpdate();
  };
  if (canFold()) {
    if (mappedInput.wasReleased(Button::Left)) {
      collapseSelected();
      return;
    }
    if (mappedInput.wasReleased(Button::Right)) {
      expandSelected();
      return;
    }
    buttonNavigator.onRelease({Button::Down}, next);
    buttonNavigator.onRelease({Button::Up}, previous);
  } else {
    buttonNavigator.onNextRelease(next);
    buttonNavigator.onPreviousRelease(previous);
  }

  // Full Touch: a vertical swipe turns a page, matching the held side key.
  if (TouchListNav::pageSwipe(mappedInput, totalItems, pageItems, selectorIndex)) {
    requestUpdate();
    return;
  }

  const auto nextPage = [this, totalItems, pageItems] {
    selectorIndex = ButtonNavigator::nextPageIndex(selectorIndex, totalItems, pageItems);
    requestUpdate();
  };
  const auto previousPage = [this, totalItems, pageItems] {
    selectorIndex = ButtonNavigator::previousPageIndex(selectorIndex, totalItems, pageItems);
    requestUpdate();
  };
  if (canFold()) {
    buttonNavigator.onContinuous({Button::Down}, nextPage);
    buttonNavigator.onContinuous({Button::Up}, previousPage);
  } else {
    buttonNavigator.onNextContinuous(nextPage);
    buttonNavigator.onPreviousContinuous(previousPage);
  }
}

void EpubReaderChapterSelectionActivity::render(RenderLock&&) {
  renderer.clearScreen();

  const auto pageWidth = renderer.getScreenWidth();
  const auto orientation = renderer.getOrientation();
  // Landscape orientation: reserve a horizontal gutter for button hints.
  const bool isLandscapeCw = orientation == GfxRenderer::Orientation::LandscapeClockwise;
  const bool isLandscapeCcw = orientation == GfxRenderer::Orientation::LandscapeCounterClockwise;
  // Inverted portrait: reserve vertical space for hints at the top.
  const bool isPortraitInverted = orientation == GfxRenderer::Orientation::PortraitInverted;
  const int hintGutterWidth = (isLandscapeCw || isLandscapeCcw) ? 30 : 0;
  // Landscape CW places hints on the left edge; CCW keeps them on the right.
  const int contentX = isLandscapeCw ? hintGutterWidth : 0;
  const int contentWidth = pageWidth - hintGutterWidth;
  const int hintGutterHeight = isPortraitInverted ? 50 : 0;
  const int contentY = hintGutterHeight;
  const int pageItems = getPageItems();
  const int totalItems = getTotalItems();

  // Manual centering to honor content gutters.
  const int titleX =
      contentX + (contentWidth - renderer.getTextWidth(UI_12_FONT_ID, tr(STR_SELECT_CHAPTER), EpdFontFamily::BOLD)) / 2;
  renderer.drawText(UI_12_FONT_ID, titleX, 15 + contentY, tr(STR_SELECT_CHAPTER), true, EpdFontFamily::BOLD);

  const auto pageStartIndex = selectorIndex / pageItems * pageItems;
  // Row bands start at listTopY() (shared with the tap hit-testing in loop()).
  const int listTop = listTopY();
  // Highlight only the content area, not the hint gutters.
  renderer.fillRect(contentX, listTop + (selectorIndex % pageItems) * ROW_H, contentWidth - 1, ROW_H);

  for (int i = 0; i < pageItems; i++) {
    int itemIndex = pageStartIndex + i;
    if (itemIndex >= totalItems) break;
    const int displayY = listTop + (ROW_H - renderer.getLineHeight(UI_10_FONT_ID)) / 2 + i * ROW_H;
    const bool isSelected = (itemIndex == selectorIndex);

    const int tocIndex = tocIndexForRow(itemIndex);
    auto item = epub->getTocItem(tocIndex);
    const bool hasMarker = canFold() && tree.hasChildren(tocIndex);

    // Indent per TOC level while keeping content within the gutter-safe region.
    const int indentSize = contentX + 20 + (item.level - 1) * 15;
    const std::string chapterName = renderer.truncatedText(
        UI_10_FONT_ID, item.title.c_str(), contentWidth - (hasMarker ? MARKER_ZONE_W : 40) - indentSize);

    renderer.drawText(UI_10_FONT_ID, indentSize, displayY, chapterName.c_str(), !isSelected);
    if (hasMarker) drawFoldMarker(tocIndex, listTop + i * ROW_H, isSelected);
  }

  // Page count, in the strip every scrollable screen reserves for it. A TOC is
  // the longest list on the device -- the one place a silent scroll bar costs
  // the most.
  GUI.drawPageIndicator(renderer, listAreaRect(), selectorIndex / pageItems + 1,
                        (totalItems + pageItems - 1) / pageItems);

  const auto labels = canFold()
                          ? mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_COLLAPSE), tr(STR_EXPAND), false)
                          : mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  if (SETTINGS.darkMode) renderer.invertScreen();
  renderer.displayBuffer();
}
