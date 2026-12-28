#include "EndOfBookActivity.h"

#include <Bitmap.h>
#include <BookFusionTokenStore.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <HardcoverSyncClient.h>
#include <HardcoverTokenStore.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "ReadingStatsStore.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "activities/home/LibraryActivity.h"
#include "activities/settings/BookFusionBrowserActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/HardcoverRatingPicker.h"
#include "util/ReadingStatsAnalytics.h"
#include "util/TimeUtils.h"
#include "util/TouchListNav.h"

namespace {
constexpr int MARGIN = 20;
constexpr int GAP = 16;
constexpr int LINE_GAP = 6;
constexpr int COVER_BOX_W = LibraryActivity::COVER_HEIGHT * 2 / 3;
}  // namespace

void EndOfBookActivity::onEnter() {
  Activity::onEnter();
  heldGuard.arm(mappedInput);

  buildStats();
  seriesLine = epub->getSeriesName();
  std::string number = epub->getSeriesIndex();
  if (seriesLine.empty()) {
    // Opened before EPUB 3 collections were read as series: the Library index knows it.
    NextInSeries::Details own;
    if (NextInSeries::details(epub->getPath(), own)) {
      seriesLine = std::move(own.series);
      number = std::move(own.number);
    }
  }
  seriesName = seriesLine;
  seriesNumber = number.empty() ? -1.0f : strtof(number.c_str(), nullptr);
  if (!seriesLine.empty() && !number.empty()) seriesLine += " #" + number;

  // The Library grid's thumbnail: most books have it already.
  coverPath = epub->getThumbBmpPath(LibraryActivity::COVER_HEIGHT);
  coverPending = !Storage.exists(coverPath.c_str());

  rowCount = 0;
  selectedIndex = 0;
  if (shown == Shown::MarkedFinished) addRow(Row::Continue);
  TbrStore::remove(epub->getPath());  // read, so off the list
  if (NextInSeries::find(epub->getPath(), next)) {
    addRow(Row::ReadNext);
    if (TbrStore::stateOf(next.path) == TbrStore::State::NotListed) addRow(Row::SaveNext);
  }
  if (canFindNext()) addRow(Row::FindNext);
  if (auto upNext = TbrStore::upNext(epub->getPath(), 1); !upNext.empty()) tbrNext = std::move(upNext.front());
  // One row when the list and the series agree.
  if (!tbrNext.path.empty() && tbrNext.path != next.path) addRow(Row::ReadTbr);
  // Ratings live on Hardcover, so the row needs an account.
  if (HC_TOKEN_STORE.hasToken()) {
    rating = HardcoverSyncClient::currentRating(epub->getPath().c_str());
    addRow(Row::Rate);
  }
  addRow(Row::Home);
  requestUpdate();
}

// Offered when the card does not have the very next book: nothing after this one, or a gap (1, then
// 3). On demand, because it takes WiFi and leaves the reader.
bool EndOfBookActivity::canFindNext() const {
  if (!BF_TOKEN_STORE.hasToken() || seriesName.empty() || seriesNumber < 0.0f) return false;
  return next.path.empty() || strtof(next.number.c_str(), nullptr) > std::floor(seriesNumber) + 1.0f;
}

void EndOfBookActivity::findNext() {
  // Heap: about 17 KB (a page of search results and the download URL) while the book is still
  // open; it closes as soon as this screen is replaced.
  auto browser = makeUniqueNoThrow<BookFusionBrowserActivity>(
      renderer, mappedInput, BookFusionBrowserActivity::SeriesNext{epub->getPath(), seriesName, seriesNumber});
  if (!browser) {
    LOG_ERR("END", "OOM: BookFusion browser");
    {
      RenderLock lock(*this);
      findFailed = true;
    }
    requestUpdate();
    return;
  }
  activityManager.replaceActivity(std::move(browser));
}

void EndOfBookActivity::buildStats() {
  if (!SETTINGS.trackReadingStats) return;
  const ReadingBookStats* stats = READING_STATS.findBook(epub->getPath());
  if (!stats) return;
  if (stats->totalReadingMs > 0) readingTime = ReadingStatsAnalytics::formatDurationHm(stats->totalReadingMs);
  if (!stats->readingDays.empty()) daysRead = std::to_string(stats->readingDays.size());
  if (TimeUtils::isClockValid(stats->firstReadAt)) startedOn = TimeUtils::formatShortDate(stats->firstReadAt);
  if (TimeUtils::isClockValid(stats->completedAt)) finishedOn = TimeUtils::formatShortDate(stats->completedAt);
}

std::string EndOfBookActivity::rowTitle(const int index) const {
  switch (rows[index]) {
    case Row::Continue:
      return tr(STR_CONTINUE_READING);
    case Row::ReadNext:
      return tr(STR_READ_NEXT_IN_SERIES);
    case Row::SaveNext:
      return nextSaved ? tr(STR_ON_YOUR_TBR) : tr(STR_ADD_NEXT_TO_TBR);
    case Row::FindNext:
      return tr(STR_BF_FIND_NEXT);
    case Row::ReadTbr:
      return tr(STR_READ_NEXT_TBR);
    case Row::Rate:
      return tr(STR_RATE_ON_HARDCOVER);
    case Row::Home:
      return tr(STR_HOME);
  }
  return "";
}

std::string EndOfBookActivity::rowSubtitle(const int index) const {
  switch (rows[index]) {
    case Row::ReadNext:
    case Row::SaveNext:
      return next.number.empty() ? next.title : "#" + next.number + ": " + next.title;
    case Row::FindNext:
      return findFailed ? tr(STR_DICT_LOW_MEMORY) : seriesName;
    case Row::ReadTbr:
      return tbrNext.title;
    case Row::Rate:
      return HardcoverRatingPicker::ratingLabel(rating);
    case Row::Continue:
    case Row::Home:
      return "";
  }
  return "";
}

void EndOfBookActivity::rate() {
  startActivityForResult(HardcoverRatingPicker::make(renderer, mappedInput, rating),
                         [this](const ActivityResult& result) {
                           heldGuard.arm(mappedInput);  // the picker acts on a press, this screen on releases
                           if (const uint8_t stars = HardcoverRatingPicker::ratingFromResult(result)) {
                             // Kept in the book's sidecar; the next Hardcover push sends it.
                             HardcoverSyncClient::queueRating(epub->getPath().c_str(), stars);
                             rating = stars;
                           }
                           requestUpdate();
                         });
}

void EndOfBookActivity::toggleSaveNext() {
  if (!TbrStore::toggle(next.path, next.title, "")) {
    LOG_ERR("END", "Reading list not saved");
    return;
  }
  {
    RenderLock lock(*this);
    nextSaved = !nextSaved;
  }
  requestUpdate();
}

void EndOfBookActivity::activateSelected() {
  switch (rows[selectedIndex]) {
    case Row::Continue:
      backToBook();
      return;
    case Row::ReadNext:
      activityManager.goToReader(next.path);
      return;
    case Row::SaveNext:
      toggleSaveNext();
      return;
    case Row::FindNext:
      findNext();
      return;
    case Row::ReadTbr:
      activityManager.goToReader(tbrNext.path);
      return;
    case Row::Rate:
      rate();
      return;
    case Row::Home:
      activityManager.goHome();
      return;
  }
}

void EndOfBookActivity::backToBook() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

void EndOfBookActivity::loop() {
  if (coverPending && !RenderLock::peek()) {
    coverPending = false;
    if (epub->generateThumbBmp(LibraryActivity::COVER_HEIGHT)) requestUpdate();
    return;
  }
  if (heldGuard.consume(mappedInput)) return;

  int tappedIndex;
  switch (
      TouchListNav::tapRow(mappedInput, layout().list, rowCount, selectedIndex, /*hasSubtitle=*/true, tappedIndex)) {
    case TouchListNav::TapResult::SelectionMoved:
      selectedIndex = tappedIndex;
      requestUpdate();
      return;
    case TouchListNav::TapResult::Activated:
      selectedIndex = tappedIndex;
      activateSelected();
      return;
    case TouchListNav::TapResult::None:
      break;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    backToBook();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateSelected();
    return;
  }

  buttonNavigator.onNextRelease([this] {
    selectedIndex = ButtonNavigator::nextIndex(selectedIndex, rowCount);
    requestUpdate();
  });
  buttonNavigator.onPreviousRelease([this] {
    selectedIndex = ButtonNavigator::previousIndex(selectedIndex, rowCount);
    requestUpdate();
  });
}

EndOfBookActivity::Layout EndOfBookActivity::layout() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto reserve = UITheme::getHintReserve(renderer, 30, 50);
  const int left = reserve.left;
  const int width = renderer.getScreenWidth() - reserve.left - reserve.right;
  const int headerY = std::max(metrics.topPadding, reserve.top);
  const int top = headerY + metrics.headerHeight + metrics.verticalSpacing;
  const int bottom = renderer.getScreenHeight() - reserve.bottom - metrics.verticalSpacing;

  Layout out;
  out.header = Rect{left, headerY, width, metrics.headerHeight};
  if (renderer.getScreenWidth() > renderer.getScreenHeight()) {
    const int half = width / 2;
    out.details = Rect{left, top, half, bottom - top};
    out.list = Rect{left + half, top, width - half, bottom - top};
  } else {
    // As tall as the cover, or as the text beside it when the UI font is larger.
    const int textLines =
        5 * (renderer.getLineHeight(UI_10_FONT_ID) + LINE_GAP) + 3 * renderer.getLineHeight(UI_12_FONT_ID);
    const int detailsH = std::max(LibraryActivity::COVER_HEIGHT, textLines) + 2 * GAP;
    out.details = Rect{left, top, width, detailsH};
    out.list = Rect{left, top + detailsH, width, bottom - top - detailsH};
  }
  return out;
}

void EndOfBookActivity::drawDetails(const Rect& rect) const {
  // Cover, at its own shape inside a 2:3 box. Without one the text takes the whole width.
  int textX = rect.x + MARGIN;
  FsFile file;
  if (!coverPending && Storage.openFileForRead("END", coverPath, file)) {
    Bitmap bitmap(file);
    if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() > 0 && bitmap.getHeight() > 0) {
      const int coverH = std::min(static_cast<int>(LibraryActivity::COVER_HEIGHT), rect.height - 2 * GAP);
      const int w = std::min(COVER_BOX_W, coverH * bitmap.getWidth() / bitmap.getHeight());
      const int h = std::min(coverH, w * bitmap.getHeight() / bitmap.getWidth());
      renderer.drawBitmap(bitmap, textX, rect.y + GAP, w, h);
      renderer.drawRect(textX, rect.y + GAP, w, h);
      textX += w + GAP;
    }
    file.close();
  }

  const int textW = rect.x + rect.width - MARGIN - textX;
  const int smallH = renderer.getLineHeight(UI_10_FONT_ID);
  int y = rect.y + GAP;
  for (const auto& line :
       renderer.wrappedText(UI_12_FONT_ID, epub->getTitle().c_str(), textW, 3, EpdFontFamily::BOLD)) {
    renderer.drawText(UI_12_FONT_ID, textX, y, line.c_str(), true, EpdFontFamily::BOLD);
    y += renderer.getLineHeight(UI_12_FONT_ID);
  }
  y += LINE_GAP;
  const auto line = [&](const std::string& text) {
    if (text.empty()) return;
    renderer.drawText(UI_10_FONT_ID, textX, y, renderer.truncatedText(UI_10_FONT_ID, text.c_str(), textW).c_str());
    y += smallH + LINE_GAP;
  };
  const auto stat = [&](const char* label, const std::string& value) {
    if (!value.empty()) line(std::string(label) + ": " + value);
  };
  line(epub->getAuthor());
  line(seriesLine);
  y += LINE_GAP;
  stat(tr(STR_READING_TIME), readingTime);
  stat(tr(STR_DAYS_READ), daysRead);
  stat(tr(STR_STATS_STARTED), startedOn);
  stat(tr(STR_STATS_FINISHED), finishedOn);
}

void EndOfBookActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const Layout at = layout();
  GUI.drawHeader(renderer, at.header, shown == Shown::MarkedFinished ? tr(STR_BOOK_FINISHED) : tr(STR_END_OF_BOOK));
  drawDetails(at.details);
  GUI.drawList(
      renderer, at.list, rowCount, selectedIndex, [this](const int index) { return rowTitle(index); },
      [this](const int index) { return rowSubtitle(index); });

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  if (SETTINGS.darkMode) renderer.invertScreen();
  renderer.displayBuffer();
}
