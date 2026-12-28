#pragma once

#include <Epub.h>

#include <cstdint>
#include <memory>
#include <string>

#include "TbrStore.h"
#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"
#include "util/ButtonNavigator.h"
#include "util/HeldButtonGuard.h"
#include "util/NextInSeries.h"

/**
 * What the reader shows when an EPUB is finished: the cover, how long the book took, the
 * Hardcover rating, and where to go next. Pushed over the reader, which stays loaded underneath.
 *
 * It comes up twice: once when the book is marked finished (READING_COMPLETED_PERCENT), with a
 * row to go on reading, and after the last page. The Read Next rows and Home leave the book; Back and
 * Continue Reading return a cancelled result, and the reader decides which page that means.
 */
class EndOfBookActivity final : public Activity {
 public:
  enum class Shown : uint8_t { MarkedFinished, AfterLastPage };

  EndOfBookActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::shared_ptr<Epub> epub, Shown shown)
      : Activity("EndOfBook", renderer, mappedInput), epub(std::move(epub)), shown(shown) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isReaderActivity() const override { return true; }
  bool handlesDirectTouch() const override { return true; }

 private:
  enum class Row : uint8_t { Continue, ReadNext, SaveNext, FindNext, ReadTbr, Rate, Home };
  static constexpr int MAX_ROWS = 7;

  std::shared_ptr<Epub> epub;
  const Shown shown;
  ButtonNavigator buttonNavigator;
  // The page turn that brought this up may still be held.
  HeldButtonGuard heldGuard;

  Row rows[MAX_ROWS] = {};
  int rowCount = 0;
  int selectedIndex = 0;
  NextInSeries::Book next;  // empty path: nothing to offer
  TbrStore::Entry tbrNext;  // the same
  bool nextSaved = false;   // SaveNext put it on the reading list; pressing again takes it off
  uint8_t rating = 0;       // 1-5 stars, 0 = not rated
  std::string coverPath;
  bool coverPending = false;  // no thumbnail yet: made after the first paint
  // Built once in onEnter(): render() must not read the stats store from the render task.
  std::string seriesLine;
  std::string seriesName;     // for FindNext
  float seriesNumber = 0.0f;  // the same
  bool findFailed = false;    // FindNext could not start: not enough memory
  std::string readingTime;
  std::string daysRead;
  std::string startedOn;
  std::string finishedOn;

  void buildStats();
  void addRow(Row row) { rows[rowCount++] = row; }
  std::string rowTitle(int index) const;
  std::string rowSubtitle(int index) const;
  void activateSelected();
  void rate();
  void toggleSaveNext();
  bool canFindNext() const;
  void findNext();
  void backToBook();

  // The book's details and the rows: stacked in portrait, side by side in landscape.
  struct Layout {
    Rect header;
    Rect details;
    Rect list;
  };
  Layout layout() const;
  void drawDetails(const Rect& rect) const;
};
