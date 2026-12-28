#include "BookFusionBrowserActivity.h"

#include <Bitmap.h>
#include <Epub.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <HardcoverTitleMatch.h>
#include <I18n.h>
#include <Logging.h>
#include <WiFi.h>
#include <esp_task_wdt.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#include "BookFusionTokenStore.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "activities/ActivityManager.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/reader/TlsFramebufferBorrow.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/BookFusionDownload.h"
#include "network/HttpDownloader.h"
#include "util/BookFinished.h"
#include "util/TouchListNav.h"

namespace {
struct Category {
  StrId nameId;
  const char* list;
  const char* sort;
  UIIcon icon;
};

constexpr Category CATEGORIES[] = {
    {StrId::STR_BF_CURRENTLY_READING, "currently_reading", "last_read_at-desc", UIIcon::Book},
    {StrId::STR_BF_FAVORITES, "favorites", nullptr, UIIcon::Star},
    {StrId::STR_BF_PLAN_TO_READ, "planned_to_read", nullptr, UIIcon::Arrow},
    {StrId::STR_BF_COMPLETED, "completed", nullptr, UIIcon::Check},
    {StrId::STR_BF_ALL_BOOKS, nullptr, nullptr, UIIcon::Files},
};
constexpr int CATEGORY_PLAN_TO_READ = 2;
constexpr int NUM_CATEGORIES = sizeof(CATEGORIES) / sizeof(CATEGORIES[0]);

// Unified category-menu layout: [Search, categories..., Series, shelves...]. Search sits
// at the top because it's the only row that isn't a fixed list — everything
// below it is browsable by paging, this one needs typing, so it gets the
// landing position.
constexpr int MENU_SEARCH_INDEX = 0;
constexpr int MENU_CATEGORY_BASE = MENU_SEARCH_INDEX + 1;
constexpr int MENU_SERIES_INDEX = MENU_CATEGORY_BASE + NUM_CATEGORIES;
constexpr int MENU_SHELF_BASE = MENU_SERIES_INDEX + 1;

// "All Books" — no list filter, default sort. A free-text search runs against
// this category so the query is the only filter, matching the plugin, which
// opens search results with an empty filter table (bf_browser.lua
// showBookSearchDialog -> openBookList(_("Search: ") .. query, {}, query)).
constexpr int CATEGORY_ALL_BOOKS = NUM_CATEGORIES - 1;

// Longest query we'll let the user type. The buffer is fixed (searchQuery[64])
// and the keyboard enforces the cap itself, so nothing downstream truncates.
constexpr size_t MAX_SEARCH_QUERY_LEN = 63;

// The "N / M" strip both lists sit above is the theme's now
// (BaseTheme::pageIndicatorRect): drawList reserves it out of the rect it is
// handed and paints the count, so neither render() nor the page maths in
// loop() reserves anything of its own for it.

// Series names as EPUB files and BookFusion write them: "The Expanse" and "Expanse" are one.
void seriesKey(const char* name, char* out, const size_t outLen) {
  if (strncasecmp(name, "the ", 4) == 0) name += 4;
  hardcover::titleKey(name, out, outLen, /*cutAtSubtitle=*/false);
}

// These lists page on the server, so their counter is worded here: the exact count when the
// Total-Count header came with it, else a "+" for more to come.
void pageLabel(char* out, const size_t outLen, const int page, const int perPage, const int total, const bool more) {
  if (total > 0) {
    snprintf(out, outLen, "%d / %d", page, (total + perPage - 1) / perPage);
  } else {
    snprintf(out, outLen, more ? "%d / %d+" : "%d / %d", page, page);
  }
}

}  // namespace

void BookFusionBrowserActivity::onEnter() {
  Activity::onEnter();

  if (!BF_TOKEN_STORE.hasToken()) {
    state = ERROR;
    strlcpy(errorMsg, tr(STR_BF_NO_TOKEN_MSG), sizeof(errorMsg));
    requestUpdate();
    return;
  }

  // Connect WiFi and fetch the user's bookshelves up front so the category
  // menu shows the full [categories + shelves] list on the first render —
  // the user doesn't have to enter a category and back out to make shelves
  // appear. The wait is absorbed into the initial "Loading..." screen
  // they'd see anyway when picking any category.
  pendingWifiAction = fromReader() ? WIFI_FOR_NEXT : WIFI_FOR_MENU;
  if (WiFi.status() == WL_CONNECTED) {
    onWifiSelectionComplete(true);
    return;
  }

  state = WIFI_SELECTION;
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) { onWifiSelectionComplete(!result.isCancelled); });
}

void BookFusionBrowserActivity::handleCategorySelection() {
  // Route selection to the search prompt, a functional category, or a user
  // shelf. The unified-menu layout (see render()) is [Search, categories,
  // shelves] — the icon changes (magnifier / category / folder) are themselves
  // the visual delimiters, so no separator rows are needed.
  if (selectedCategory == MENU_SEARCH_INDEX) {
    promptForSearch();
    return;
  }

  // Picking any category or shelf drops the previous search: the two are
  // alternative entry points, not filters that stack. searchQuery itself is
  // kept so re-opening Search still prefills the last term.
  currentSeries = BookFusionSeries{};
  if (selectedCategory == MENU_SERIES_INDEX) {
    openSeriesList();
    return;
  }
  if (selectedCategory < MENU_SERIES_INDEX) {
    currentCategory = selectedCategory - MENU_CATEGORY_BASE;
    currentBookshelfId = 0;
    currentBookshelfName[0] = '\0';
  } else if (bookshelvesLoaded) {
    const int shelfIdx = selectedCategory - MENU_SHELF_BASE;
    currentBookshelfId = bookshelves.shelves[shelfIdx].id;
    strlcpy(currentBookshelfName, bookshelves.shelves[shelfIdx].name, sizeof(currentBookshelfName));
    currentCategory = -1;  // unused while a shelf filter is active
  } else {
    return;
  }
  // Not a search browse — header comes from the category/shelf and the query
  // stops filtering (searchQuery itself survives, for the next prefill).
  searchActive = false;
  searchHeader[0] = '\0';
  beginBrowse();
}

void BookFusionBrowserActivity::promptForSearch() {
  // Prefilled with the previous term so refining a search is an edit, not a
  // retype. The keyboard is pushed on top of this activity, so WiFi (and the
  // already-fetched shelf list) survive the detour.
  startActivityForResult(std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_BF_SEARCH_BOOKS),
                                                                 searchQuery, MAX_SEARCH_QUERY_LEN, InputType::Text),
                         [this](const ActivityResult& result) {
                           if (result.isCancelled) return;
                           const auto& kb = std::get<KeyboardResult>(result.data);
                           strlcpy(searchQuery, kb.text.c_str(), sizeof(searchQuery));
                           if (searchQuery[0] == '\0') {
                             // Cleared the box and confirmed — treat it as "cancel the search"
                             // and stay in the menu rather than fetching an unfiltered page the
                             // All Books row already offers.
                             searchActive = false;
                             searchHeader[0] = '\0';
                             return;
                           }
                           // A search is a whole-library query: drop any shelf filter and browse
                           // the unfiltered "All Books" list so the term is the only filter.
                           currentCategory = CATEGORY_ALL_BOOKS;
                           currentSeries = BookFusionSeries{};
                           currentBookshelfId = 0;
                           currentBookshelfName[0] = '\0';
                           searchActive = true;
                           snprintf(searchHeader, sizeof(searchHeader), tr(STR_BF_SEARCH_HEADER), searchQuery);
                           beginBrowse();
                         });
}

void BookFusionBrowserActivity::beginBrowse() {
  currentPage = 1;

  if (WiFi.status() == WL_CONNECTED) {
    loadPage(1);
    return;
  }

  // WiFi dropped between activity entry and category pick — re-prompt and
  // resume into the page fetch, not the menu, after reconnecting.
  pendingWifiAction = WIFI_FOR_PAGE;
  state = WIFI_SELECTION;
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) { onWifiSelectionComplete(!result.isCancelled); });
}

void BookFusionBrowserActivity::openSeriesList() {
  if (WiFi.status() == WL_CONNECTED) {
    loadSeriesPage(1);
    return;
  }
  pendingWifiAction = WIFI_FOR_SERIES;
  state = WIFI_SELECTION;
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) { onWifiSelectionComplete(!result.isCancelled); });
}

void BookFusionBrowserActivity::loadSeriesPage(const int page) {
  {
    RenderLock lock(*this);
    state = LOADING;
    selectedSeries = 0;
  }
  requestUpdate(true);

  auto err = BookFusionSyncClient::NETWORK_ERROR;
  {
    // As in fetchPage(): "Loading..." stays up, nothing renders during the call.
    TlsFramebufferBorrow borrow(renderer);
    err = BookFusionSyncClient::searchSeries(page, seriesPage);
  }
  {
    RenderLock lock(*this);
    if (err != BookFusionSyncClient::OK || seriesPage.count == 0) {
      state = ERROR;
      strlcpy(errorMsg, err != BookFusionSyncClient::OK ? BookFusionSyncClient::errorString(err) : tr(STR_BF_NO_SERIES),
              sizeof(errorMsg));
    } else {
      state = SERIES_LIST;
      seriesPageNumber = page;
    }
  }
  requestUpdate();
}

void BookFusionBrowserActivity::findSeriesNext() {
  {
    RenderLock lock(*this);
    state = LOADING;
  }
  requestUpdate(true);

  const auto fail = [this](const char* message) {
    {
      RenderLock lock(*this);
      state = ERROR;
      if (message != errorMsg) strlcpy(errorMsg, message, sizeof(errorMsg));
    }
    requestUpdate();
  };

  // The series, by name: the file does not carry BookFusion's id for it.
  auto err = BookFusionSyncClient::NETWORK_ERROR;
  {
    TlsFramebufferBorrow borrow(renderer);
    err = BookFusionSyncClient::searchSeries(1, seriesPage, finishedBook.series.c_str());
  }
  if (err != BookFusionSyncClient::OK) {
    fail(BookFusionSyncClient::errorString(err));
    return;
  }
  char wanted[96];
  char key[96];
  seriesKey(finishedBook.series.c_str(), wanted, sizeof(wanted));
  currentSeries = BookFusionSeries{};
  for (int i = 0; i < seriesPage.count && currentSeries.id == 0; i++) {
    seriesKey(seriesPage.series[i].title, key, sizeof(key));
    if (wanted[0] != '\0' && strcmp(key, wanted) == 0) currentSeries = seriesPage.series[i];
  }
  if (currentSeries.id == 0) {
    LOG_INF("BFB", "No BookFusion series called \"%s\"", finishedBook.series.c_str());
    fail(tr(STR_BF_NO_NEXT));
    return;
  }
  currentCategory = CATEGORY_ALL_BOOKS;  // no list filter on top of the series

  // The lowest number after this book's that can be read here and has not been. The server does
  // not sort by number, so every page is looked at; the bound is far past any real series.
  constexpr int MAX_PAGES = 20;
  uint32_t nextId = 0;
  float nextNumber = 0.0f;
  int nextPage = 0;
  int page = 1;
  for (;; page++) {
    esp_task_wdt_reset();
    if (!fetchPage(page)) {
      fail(errorMsg);
      return;
    }
    for (int i = 0; i < searchResult.count; i++) {
      const BookFusionBook& book = searchResult.books[i];
      if (book.seriesIndex <= finishedBook.number || (nextId != 0 && book.seriesIndex >= nextNumber)) continue;
      if (!BookFusionDownload::formatIsSupported(book)) continue;
      bool present = false;
      const std::string path = BookFusionDownload::localFilename(book, present);
      if (BookFinished::isFinished(BookFusionDownload::readerPath(path))) continue;
      nextId = book.id;
      nextNumber = book.seriesIndex;
      nextPage = page;
    }
    if (!searchResult.hasMore || searchResult.count == 0 || page >= MAX_PAGES) break;
  }
  if (nextId == 0) {
    fail(tr(STR_BF_NO_NEXT));
    return;
  }
  if (nextPage != page && !fetchPage(nextPage)) {
    fail(errorMsg);
    return;
  }
  {
    RenderLock lock(*this);
    state = BROWSING;
    currentPage = nextPage;
    selectedIndex = 0;
    for (int i = 0; i < searchResult.count; i++) {
      if (searchResult.books[i].id == nextId) selectedIndex = i;
    }
  }
  requestUpdate();
}

void BookFusionBrowserActivity::openBook(const std::string& path) {
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    restarting = true;
    if (APP_STATE.openEpubPath != path) {
      APP_STATE.openEpubPath = path;
      APP_STATE.saveToFile();
    }
    BookFusionSyncClient::closeConnection();
    WiFi.disconnect(false);
    delay(30);
    silentRestartToReader();
  }
  activityManager.goToReader(path);  // WiFi never came up, or the restart gave way to sleep
}

void BookFusionBrowserActivity::onExit() {
  Activity::onExit();
  if (fromReader() && !restarting && WiFi.getMode() != WIFI_MODE_NULL) {
    // Home by the held Back key. Opened from the File Transfer menu, that screen does this.
    WiFi.disconnect(false);
    delay(30);
    silentRestart();
  }
  WiFi.mode(WIFI_OFF);
}

void BookFusionBrowserActivity::onWifiSelectionComplete(bool success) {
  if (!success && fromReader()) {
    openBook(finishedBook.bookPath);
    return;
  }
  if (!success) {
    state = ERROR;
    strlcpy(errorMsg, tr(STR_WIFI_CONN_FAILED), sizeof(errorMsg));
    requestUpdate();
    return;
  }
  switch (pendingWifiAction) {
    case WIFI_FOR_MENU:
      loadShelvesAndShowMenu();
      return;
    case WIFI_FOR_PAGE:
      loadPage(1);
      return;
    case WIFI_FOR_SERIES:
      loadSeriesPage(1);
      return;
    case WIFI_FOR_NEXT:
      findSeriesNext();
      return;
  }
}

void BookFusionBrowserActivity::loadShelvesAndShowMenu() {
  {
    RenderLock lock(*this);
    state = LOADING;
  }
  requestUpdate(true);

  // Errors are silent — the menu still shows the 5 functional categories
  // even if the shelf list fails to load (e.g. server outage). The flag flips
  // either way so we don't retry-storm.
  if (!bookshelvesLoaded) {
    {
      // Borrow the framebuffer for the TLS session. "Loading…" is already on
      // screen and nothing renders during the call, so holding the render lock
      // here is safe. See TlsFramebufferBorrow.
      TlsFramebufferBorrow borrow(renderer);
      BookFusionSyncClient::searchBookshelves(bookshelves);
    }
    bookshelvesLoaded = true;
  }

  {
    RenderLock lock(*this);
    state = CATEGORY_SELECTION;
  }
  requestUpdate();
}

void BookFusionBrowserActivity::loadPage(int page) {
  {
    RenderLock lock(*this);
    state = LOADING;
    selectedIndex = 0;
  }
  requestUpdate(true);

  const bool ok = fetchPage(page);
  if (!ok || searchResult.count == 0) {
    {
      RenderLock lock(*this);
      state = ERROR;
      if (ok) strlcpy(errorMsg, searchActive ? tr(STR_BF_NO_SEARCH_RESULTS) : tr(STR_BF_NO_BOOKS), sizeof(errorMsg));
    }
    requestUpdate();
    return;
  }

  {
    RenderLock lock(*this);
    state = BROWSING;
    currentPage = page;
  }
  requestUpdate();
}

bool BookFusionBrowserActivity::fetchPage(const int page) {
  // Pick the right list/sort depending on whether we're filtering by shelf or category.
  // Shelf mode bypasses the categorised lists ("currently_reading" etc.) and instead
  // sends `bookshelf_id` so the server returns books from that shelf only.
  const char* listParam = (currentBookshelfId != 0) ? nullptr : CATEGORIES[currentCategory].list;
  const char* sortParam = (currentBookshelfId != 0) ? nullptr : CATEGORIES[currentCategory].sort;
  // Resent on every page so server-side pagination stays inside the result set.
  const char* queryParam = searchActive ? searchQuery : nullptr;
  auto err = BookFusionSyncClient::NETWORK_ERROR;
  {
    // Borrow the framebuffer for the TLS session. "Loading…" is already
    // on screen; nothing renders during the call.
    TlsFramebufferBorrow borrow(renderer);
    err = BookFusionSyncClient::searchBooks(page, searchResult, listParam, sortParam, currentBookshelfId, queryParam,
                                            currentSeries.id != 0 ? &currentSeries : nullptr);
  }

  if (err != BookFusionSyncClient::OK) {
    strlcpy(errorMsg, BookFusionSyncClient::errorString(err), sizeof(errorMsg));
    return false;
  }

  if (currentSeries.id != 0) {
    // By number within the page: the server has no such order. Books without one go last.
    const auto place = [](const BookFusionBook& book) { return book.seriesIndex < 0.0f ? 1e9f : book.seriesIndex; };
    std::sort(searchResult.books, searchResult.books + searchResult.count,
              [&](const BookFusionBook& a, const BookFusionBook& b) { return place(a) < place(b); });
  }
  for (int i = 0; i < searchResult.count; ++i) {
    BookFusionDownload::localFilename(searchResult.books[i], downloadedFlags[i]);
  }
  return true;
}

void BookFusionBrowserActivity::startDownload(int bookIndex) {
  const auto& book = searchResult.books[bookIndex];

  // BookFusion shelves can contain audio books alongside EPUBs and PDFs. The
  // browse list renders the unsupported rows with a strike-through; pressing
  // Confirm on one of them lands here. Bail with a clear message rather than
  // burning bandwidth on a file the device can't open.
  if (!BookFusionDownload::formatIsSupported(book)) {
    {
      RenderLock lock(*this);
      state = ERROR;
      strlcpy(errorMsg, tr(STR_BF_FORMAT_UNSUPPORTED), sizeof(errorMsg));
    }
    requestUpdate();
    return;
  }

  const bool wasOnCard = downloadedFlags[bookIndex];
  std::string filename;
  const Transfer outcome = transferBook(bookIndex, /*partOfRun=*/false, filename);
  if (outcome != Transfer::Done) {
    {
      RenderLock lock(*this);
      state = ERROR;
      if (outcome == Transfer::Unavailable) strlcpy(errorMsg, tr(STR_BF_BOOK_UNAVAILABLE), sizeof(errorMsg));
    }
    requestUpdate();
    return;
  }

  // Not for a copy downloaded again: that book may have been taken off the list on purpose.
  // Everything else gets a button instead, a finished book included: adding that one is a reread.
  if (browsingPlanToRead() && !wasOnCard) {
    noteTbr(TbrStore::add(filename, book.title, book.authors));
  } else {
    switch (TbrStore::stateOf(filename)) {
      case TbrStore::State::NotListed:
        tbrNote = nullptr;
        tbrOffer = true;
        break;
      case TbrStore::State::Listed:
        noteTbr(TbrStore::AddResult::Listed);
        break;
      case TbrStore::State::Full:
        noteTbr(TbrStore::AddResult::Full);
        break;
    }
  }
  downloadedPath = std::move(filename);
  downloadedIndex = bookIndex;

  {
    RenderLock lock(*this);
    state = DOWNLOAD_COMPLETE;
  }
  requestUpdate(true);
}

void BookFusionBrowserActivity::noteTbr(const TbrStore::AddResult result) {
  tbrOffer = false;
  switch (result) {
    case TbrStore::AddResult::Added:
      tbrNote = tr(STR_TBR_ADDED);
      break;
    case TbrStore::AddResult::Listed:
      tbrNote = tr(STR_ON_YOUR_TBR);
      break;
    case TbrStore::AddResult::Full:
      tbrNote = tr(STR_TBR_FULL);
      break;
    case TbrStore::AddResult::Failed:
      tbrNote = tr(STR_TBR_SAVE_FAILED);
      tbrOffer = true;  // to try again
      break;
    case TbrStore::AddResult::Finished:
      tbrNote = nullptr;
      tbrOffer = true;
      break;
  }
}

BookFusionBrowserActivity::Transfer BookFusionBrowserActivity::transferBook(const int bookIndex, const bool partOfRun,
                                                                            std::string& filename) {
  const auto& book = searchResult.books[bookIndex];
  stopRequested = false;

  {
    RenderLock lock(*this);
    state = DOWNLOADING;
    downloadScreenPainted = false;      // Force a full repaint for this book's layout
    downloadTotal = book.downloadSize;  // Drives the "Filesize: … (approx. …)" line
    strlcpy(downloadTitle, book.title, sizeof(downloadTitle));
    strlcpy(downloadAuthor, book.authors[0] != '\0' ? book.authors : tr(STR_UNKNOWN_AUTHOR), sizeof(downloadAuthor));
    if (book.seriesTitle[0] == '\0' || book.seriesIndex < 0.0f) {
      strlcpy(downloadSeries, book.seriesTitle, sizeof(downloadSeries));
    } else {
      snprintf(downloadSeries, sizeof(downloadSeries), "%s #%g", book.seriesTitle,
               static_cast<double>(book.seriesIndex));
    }
    downloadedCoverPath[0] = '\0';  // Cleared until pre-gen succeeds below
    strlcpy(downloadStatus, tr(STR_CONNECTING), sizeof(downloadStatus));
  }
  // Non-blocking: the render task draws the "Connecting…" frame in parallel
  // with the cover fetch below. Blocking here (requestUpdateAndWait) would
  // serialise a full ~1 s e-ink refresh in front of every other step.
  requestUpdate(true);

  // Destination: per the BookFusion folder / file name settings (sanitized), built from the search result
  // with no network call. Downloading a book again replaces the copy already on
  // the card wherever it has been renamed or moved to, rather than adding a
  // second one under the original name.
  bool alreadyOnCard = false;
  filename = BookFusionDownload::localFilename(book, alreadyOnCard);
  // The transfer lands in a .part scratch file and is renamed on success. The
  // library browsers filter by extension, so a half-downloaded book never
  // shows up as an openable (and broken) EPUB, and a later attempt — this
  // session's retry or the user selecting the book again days later — resumes
  // it with an HTTP Range request instead of starting over.
  const std::string partPath = filename + ".part";
  const bool resumingPartial = Storage.exists(partPath.c_str());
  LOG_DBG("BFB", "Downloading book_id=%lu -> %s%s%s", static_cast<unsigned long>(book.id), filename.c_str(),
          alreadyOnCard ? " (replacing)" : "", resumingPartial ? " (resuming partial)" : "");

  // Every borrow and lease in the pipeline overwrites the framebuffer, so the
  // next paint after one must be a full one, not the dynamic-band shortcut.
  BookFusionDownload::Hooks hooks;
  hooks.ctx = this;
  hooks.renderer = &renderer;
  hooks.framebufferScrambled = [](void* ctx) {
    static_cast<BookFusionBrowserActivity*>(ctx)->downloadScreenPainted = false;
  };
  hooks.transferStarting = [](void* ctx, const bool resuming) {
    auto* self = static_cast<BookFusionBrowserActivity*>(ctx);
    {
      RenderLock lock(*self);
      strlcpy(self->downloadStatus, resuming ? tr(STR_DOWNLOAD_RESUMING) : tr(STR_DOWNLOAD_WAIT),
              sizeof(self->downloadStatus));
    }
    // Paint the static info card (title / author / filesize+estimate) NOW and
    // wait for it: the e-ink holds it with no RAM, and the screen stays frozen
    // on it for the whole transfer. No progress bar — the framebuffer is lent
    // to TLS for the transfer, so nothing can render until it finishes. That
    // trade buys the CDN session the framebuffer arena for its handshake and
    // ~17KB record buffers instead of squeezing them into the browser's ~25KB
    // largest block, which is what dropped transfers mid-book.
    self->requestUpdateAndWait();
  };
  hooks.retrying = [](void* ctx) {
    auto* self = static_cast<BookFusionBrowserActivity*>(ctx);
    RenderLock lock(*self);
    strlcpy(self->downloadStatus, tr(STR_DOWNLOAD_RETRYING), sizeof(self->downloadStatus));
    self->requestUpdate(true);
  };
  if (partOfRun) {
    hooks.progress = [](void* ctx, size_t, size_t) { static_cast<BookFusionBrowserActivity*>(ctx)->pollForStop(); };
    hooks.cancelFlag = &stopRequested;
    hooks.addToRecents = false;
  }

  // Pre-fetch the cover before the pre-signed-URL round trip. `book.coverUrl`
  // is already in memory from the search response. The cover is tiny (~30 KB)
  // relative to the EPUB; landing it on disk first lets the Downloading card
  // show it above the title. Transient CDN failures get retried; the queued
  // "Connecting…" frame just paints after a lease releases.
  // A PDF's cover and metadata go to the EPUB it converts to (readerPath).
  Epub epub(BookFusionDownload::readerPath(filename), "/.crosspoint");
  epub.clearCache();
  epub.setupCacheDir();
  const int coverHeight = UITheme::getInstance().getMetrics().homeCoverHeight;
  bool apiCoverOk = BookFusionDownload::prefetchCover(book, epub, coverHeight, downloadedCoverPath,
                                                      sizeof(downloadedCoverPath), hooks);

  const auto transfer =
      BookFusionDownload::downloadBook(book, partPath, filename, downloadUrl, sizeof(downloadUrl), hooks);
  if (transfer.urlError != BookFusionSyncClient::OK) {
    if (transfer.urlError == BookFusionSyncClient::NOT_FOUND) {
      return Transfer::Unavailable;
    }
    strlcpy(errorMsg, BookFusionSyncClient::errorString(transfer.urlError), sizeof(errorMsg));
    return Transfer::Failed;
  }
  if (transfer.dlResult == HttpDownloader::ABORTED) return Transfer::Stopped;
  if (transfer.dlResult != HttpDownloader::OK) {
    BookFusionDownload::describeFailure(transfer.dlResult, HttpDownloader::lastHttpStatus(),
                                        Storage.exists(partPath.c_str()), errorMsg, sizeof(errorMsg));
    return transfer.dlResult == HttpDownloader::FILE_ERROR ? Transfer::CardFailed : Transfer::Failed;
  }

  // EPUB transfer done — the remaining work (metadata parse, sidecar write,
  // optional cover fallback, progress sync) is silent on the network and SD
  // bus but can take 1-2 s on a big book. Flip the status so the user knows
  // we're still doing something useful.
  strlcpy(downloadStatus, tr(STR_SAVING), sizeof(downloadStatus));
  requestUpdate(true);

  BookFusionDownload::finishDownload(book, filename, epub, coverHeight, apiCoverOk, downloadedCoverPath,
                                     sizeof(downloadedCoverPath), hooks);

  downloadedFlags[bookIndex] = true;
  return Transfer::Done;
}

bool BookFusionBrowserActivity::browsingPlanToRead() const {
  return currentCategory == CATEGORY_PLAN_TO_READ && currentBookshelfId == 0 && currentSeries.id == 0 && !searchActive;
}

// --- All to TBR ---

void BookFusionBrowserActivity::startTbrRun() {
  // Drops finished and deleted books from the list first, which can make room. Freed again before
  // the first request.
  std::vector<TbrStore::Entry> entries;
  const bool readable = TbrStore::load(entries);
  {
    RenderLock lock(*this);
    tbrRun = TbrRun{};
    tbrRun.total = searchResult.totalCount;
    if (readable) {
      state = TBR_CHECKING;
    } else {
      state = ERROR;
      strlcpy(errorMsg, tr(STR_TBR_SAVE_FAILED), sizeof(errorMsg));
    }
  }
  requestUpdate();
}

// Books on the card join the list as their page comes in, so a stop or a lost connection keeps
// what was found so far.
void BookFusionBrowserActivity::checkTbrPage() {
  if (stopPressed()) {
    showTbrSummary();
    return;
  }
  requestUpdateAndWait();
  if (!fetchPage(tbrRun.page)) {
    tbrRun.failed = true;
    showTbrSummary();
    return;
  }
  tbrRun.total = searchResult.totalCount;
  for (int i = 0; i < searchResult.count && !tbrRun.listFull && !tbrRun.failed; i++) {
    const BookFusionBook& book = searchResult.books[i];
    tbrRun.checked++;
    bool present = false;
    std::string path = BookFusionDownload::localFilename(book, present);
    // A PDF opened before is on the list, and in the statistics, as the EPUB made from it.
    if (const std::string converted = BookFusionDownload::readerPath(path);
        present && Storage.exists(converted.c_str())) {
      path = converted;
    }
    if (!present) {
      if (!BookFusionDownload::formatIsSupported(book)) {
        tbrRun.unsupported++;
      } else if (BookFinished::isFinished(BookFusionDownload::readerPath(path))) {
        tbrRun.finished++;
      } else {
        tbrRun.missing++;
        tbrRun.missingBytes += book.downloadSize;
        if (BookFusionDownload::formatIsEpub(book) && BookFusionDownload::isLarge(book)) tbrRun.large++;
      }
      continue;
    }
    switch (TbrStore::add(path, book.title, book.authors)) {
      case TbrStore::AddResult::Added:
        tbrRun.added++;
        break;
      case TbrStore::AddResult::Listed:
        tbrRun.listed++;
        break;
      case TbrStore::AddResult::Finished:
        tbrRun.finished++;
        break;
      case TbrStore::AddResult::Full:
        tbrRun.listFull = true;
        break;
      case TbrStore::AddResult::Failed:
        tbrRun.failed = true;
        strlcpy(errorMsg, tr(STR_TBR_SAVE_FAILED), sizeof(errorMsg));
        break;
    }
  }
  if (tbrRun.listFull || tbrRun.failed) {
    showTbrSummary();
  } else if (searchResult.hasMore && searchResult.count > 0) {
    tbrRun.page++;
  } else {
    tbrRun.checkDone = true;
    showTbrSummary();
  }
}

bool BookFusionBrowserActivity::canDownloadForTbr() const {
  return tbrRun.checkDone && tbrRun.missing > 0 && tbrRun.room > 0;
}

void BookFusionBrowserActivity::startTbrDownloads() {
  RenderLock lock(*this);
  // A second pass asks for the refused ones again.
  tbrRun.missing += tbrRun.unavailable;
  tbrRun.unavailable = 0;
  tbrRun.page = 1;
  tbrRun.index = 0;
  tbrRun.pageLoaded = false;
  tbrRun.toDownload = std::min<uint16_t>(tbrRun.missing, tbrRun.room);
  tbrRun.tried = 0;
  tbrRun.failuresInARow = 0;
  tbrRun.failed = false;
  tbrRun.downloading = true;
  state = TBR_NEXT_PAGE;
}

// The list is read again page by page instead of keeping the ids: searchResult holds one page,
// and the books already fetched are skipped because they are on the card now.
void BookFusionBrowserActivity::downloadNextForTbr() {
  if (stopPressed()) {
    showTbrSummary();
    return;
  }
  if (!tbrRun.pageLoaded) {
    {
      RenderLock lock(*this);
      state = TBR_NEXT_PAGE;
    }
    requestUpdateAndWait();
    if (!fetchPage(tbrRun.page)) {
      tbrRun.failed = true;
      showTbrSummary();
      return;
    }
    tbrRun.pageLoaded = true;
    tbrRun.index = 0;
  }
  for (; tbrRun.index < searchResult.count; tbrRun.index++) {
    if (downloadedFlags[tbrRun.index]) continue;
    const BookFusionBook& book = searchResult.books[tbrRun.index];
    if (!BookFusionDownload::formatIsSupported(book)) continue;
    bool present = false;
    const std::string path = BookFusionDownload::localFilename(book, present);
    if (!BookFinished::isFinished(BookFusionDownload::readerPath(path))) break;
  }
  if (tbrRun.index >= searchResult.count) {
    if (!searchResult.hasMore || searchResult.count == 0) {
      showTbrSummary();
      return;
    }
    tbrRun.page++;
    tbrRun.pageLoaded = false;
    return;
  }

  const int index = tbrRun.index++;
  const BookFusionBook& book = searchResult.books[index];
  tbrRun.tried++;
  std::string filename;
  const Transfer outcome = transferBook(index, /*partOfRun=*/true, filename);
  // Guarded: the list can change on BookFusion between the check and the download.
  const auto noLongerMissing = [this] {
    if (tbrRun.missing > 0) tbrRun.missing--;
  };
  bool giveUp = false;
  switch (outcome) {
    case Transfer::Done:
      tbrRun.failuresInARow = 0;
      noLongerMissing();
      tbrRun.missingBytes -= std::min<uint64_t>(tbrRun.missingBytes, book.downloadSize);
      if (BookFusionDownload::formatIsEpub(book) && BookFusionDownload::isLarge(book) && tbrRun.large > 0) {
        tbrRun.large--;
      }
      switch (TbrStore::add(filename, book.title, book.authors)) {
        case TbrStore::AddResult::Added:
          tbrRun.added++;
          tbrRun.room--;
          break;
        case TbrStore::AddResult::Listed:
          tbrRun.listed++;
          break;
        case TbrStore::AddResult::Finished:  // BookFusion's own progress says so
          tbrRun.finished++;
          break;
        case TbrStore::AddResult::Full:
          tbrRun.room = 0;
          break;
        case TbrStore::AddResult::Failed:
          tbrRun.failed = true;
          giveUp = true;
          strlcpy(errorMsg, tr(STR_TBR_SAVE_FAILED), sizeof(errorMsg));
          break;
      }
      break;
    case Transfer::Unavailable:
      tbrRun.failuresInARow = 0;
      noLongerMissing();
      tbrRun.unavailable++;
      break;
    case Transfer::Failed:
      tbrRun.failed = true;
      giveUp = ++tbrRun.failuresInARow >= 2;
      break;
    case Transfer::CardFailed:
      tbrRun.failed = true;
      giveUp = true;
      break;
    case Transfer::Stopped:
      ignoreBackRelease = true;
      showTbrSummary();
      return;
  }
  if (tbrRun.room == 0) tbrRun.listFull = true;
  if (giveUp || tbrRun.listFull) showTbrSummary();
}

void BookFusionBrowserActivity::showTbrSummary() {
  std::vector<TbrStore::Entry> entries;
  TbrStore::load(entries);
  {
    RenderLock lock(*this);
    tbrRun.room = static_cast<uint8_t>(TbrStore::MAX_ENTRIES - std::min(entries.size(), TbrStore::MAX_ENTRIES));
    if (tbrRun.room == 0) tbrRun.listFull = true;
    tbrRun.downloading = false;
    state = TBR_SUMMARY;
  }
  requestUpdate();
}

// Between the blocking steps of a run. A press inside one is only seen while Back is still down.
bool BookFusionBrowserActivity::stopPressed() {
  if (!mappedInput.isPressed(MappedInputManager::Button::Back) &&
      !mappedInput.wasPressed(MappedInputManager::Button::Back) &&
      !mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    return false;
  }
  ignoreBackRelease = true;
  return true;
}

void BookFusionBrowserActivity::pollForStop() {
  // Runs inside the transfer with the render lock held: poll, set a flag,
  // nothing else. Throttled: each poll reaches the GT911 over I2C on the X4 Pro.
  const unsigned long now = millis();
  if (now - lastStopPollMs < 250) return;
  lastStopPollMs = now;
  mappedInput.update();
  if (mappedInput.isPressed(MappedInputManager::Button::Back) ||
      mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    LOG_INF("BFB", "Stop requested");
    stopRequested = true;
  }
}

void BookFusionBrowserActivity::renderTbrRun() {
  const int maxWidth = renderer.getScreenWidth() - 40;
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID) + 10;
  int y = renderer.getScreenHeight() / 2 - (state == TBR_SUMMARY ? 4 : 1) * lineHeight;
  char line[96];
  const auto text = [&](const char* message, const bool bold = false) {
    const auto style = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    for (const auto& part : renderer.wrappedText(UI_10_FONT_ID, message, maxWidth, 5, style)) {
      renderer.drawCenteredText(UI_10_FONT_ID, y, part.c_str(), true, style);
      y += lineHeight;
    }
  };
  // One line per count that is not zero.
  const auto count = [&](const char* format, const unsigned value) {
    if (value == 0) return;
    snprintf(line, sizeof(line), format, value);
    text(line);
  };

  if (state != TBR_SUMMARY) {
    text(tr(STR_BF_TBR_CHECKING), true);
    if (state == TBR_CHECKING && tbrRun.total > 0) {
      snprintf(line, sizeof(line), tr(STR_BF_TBR_CHECKED_FORMAT), tbrRun.checked, tbrRun.total);
      text(line);
    }
    const auto labels = mappedInput.mapLabels(tr(STR_SEARCH_STOP), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    return;
  }

  snprintf(line, sizeof(line), tr(STR_TBR_ADDED_FORMAT), static_cast<unsigned>(tbrRun.added));
  text(line, true);
  count(tr(STR_TBR_SYNC_LISTED_FORMAT), tbrRun.listed);
  count(tr(STR_TBR_SYNC_FINISHED_FORMAT), tbrRun.finished);
  count(tr(STR_BF_TBR_REFUSED_FORMAT), tbrRun.unsupported + tbrRun.unavailable);
  count(tr(STR_TBR_SYNC_MISSING_FORMAT), tbrRun.missing);
  // With less room than books, the size would be of more than Download fetches.
  if (canDownloadForTbr() && tbrRun.missing <= tbrRun.room) {
    count(tr(STR_BF_TBR_SIZE_FORMAT), static_cast<unsigned>((tbrRun.missingBytes + (1u << 20) - 1) >> 20));
  }
  if (canDownloadForTbr()) count(tr(STR_BF_TBR_LARGE_FORMAT), tbrRun.large);
  if (tbrRun.listFull) text(tr(STR_TBR_FULL));
  if (tbrRun.failed) {
    y += lineHeight / 2;
    text(errorMsg);
  }
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), canDownloadForTbr() ? tr(STR_DOWNLOAD) : "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void BookFusionBrowserActivity::loop() {
  // First: between two books of a run the last one's DOWNLOADING card is still up.
  if (tbrRun.downloading) {
    downloadNextForTbr();
    return;
  }

  if (state == WIFI_SELECTION || state == LOADING || state == DOWNLOADING) {
    return;
  }

  if (state == CATEGORY_SELECTION) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      finish();
      return;
    }

    const bool showShelves = bookshelvesLoaded && bookshelves.count > 0;
    const int total = MENU_SHELF_BASE + (showShelves ? bookshelves.count : 0);
    // Visual page size — same calculation drawList uses internally — so a
    // long-press jump matches one screen of items exactly.
    const int pageItems = UITheme::getNumberOfItemsPerPage(renderer, true, false, true, false);

    // Full Touch: tap a row to select it, tap it again to open it. Same rect
    // and hasSubtitle the drawList call below uses, so the hit-test cannot
    // page differently from the menu it is testing against.
    int tappedCategory;
    switch (TouchListNav::tapRow(mappedInput, listRect(), total, selectedCategory,
                                 /*hasSubtitle=*/false, tappedCategory)) {
      case TouchListNav::TapResult::SelectionMoved:
        selectedCategory = tappedCategory;
        requestUpdate();
        return;
      case TouchListNav::TapResult::Activated:
        selectedCategory = tappedCategory;
        handleCategorySelection();
        return;
      case TouchListNav::TapResult::None:
        break;
    }

    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      handleCategorySelection();
      return;
    }
    buttonNavigator.onNextRelease([this, total] {
      selectedCategory = ButtonNavigator::nextIndex(selectedCategory, total);
      requestUpdate();
    });
    buttonNavigator.onPreviousRelease([this, total] {
      selectedCategory = ButtonNavigator::previousIndex(selectedCategory, total);
      requestUpdate();
    });
    // Full Touch: a vertical swipe turns a page, matching the held side key.
    if (TouchListNav::pageSwipe(mappedInput, total, pageItems, selectedCategory)) {
      requestUpdate();
      return;
    }
    buttonNavigator.onNextContinuous([this, total, pageItems] {
      selectedCategory = ButtonNavigator::nextPageIndex(selectedCategory, total, pageItems);
      requestUpdate();
    });
    buttonNavigator.onPreviousContinuous([this, total, pageItems] {
      selectedCategory = ButtonNavigator::previousPageIndex(selectedCategory, total, pageItems);
      requestUpdate();
    });
    return;
  }

  if (state == TBR_CHECKING) {
    checkTbrPage();
    return;
  }

  if (state == TBR_SUMMARY) {
    if (ignoreBackRelease) {
      ignoreBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      loadPage(1);  // searchResult holds whichever page the run ended on
    } else if (canDownloadForTbr() && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      startTbrDownloads();
    }
    return;
  }

  if (state == ERROR) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      if (fromReader()) {
        openBook(finishedBook.bookPath);
      } else if (BF_TOKEN_STORE.hasToken()) {
        {
          RenderLock lock(*this);
          state = CATEGORY_SELECTION;
        }
        requestUpdate();
      } else {
        finish();
      }
    }
    return;
  }

  if (state == DOWNLOAD_COMPLETE) {
    if (fromReader() && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      openBook(downloadedPath);
      return;
    }
    if (tbrOffer && mappedInput.wasReleased(MappedInputManager::Button::Right)) {
      const auto& book = searchResult.books[downloadedIndex];
      // Not add(): that one leaves out books already finished.
      const bool saved = TbrStore::toggle(downloadedPath, book.title, book.authors);
      {
        RenderLock lock(*this);
        noteTbr(saved ? TbrStore::AddResult::Added : TbrStore::AddResult::Failed);
      }
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      {
        RenderLock lock(*this);
        state = BROWSING;
      }
      requestUpdate();
    }
    return;
  }

  if (state == CONFIRM_LARGE_DOWNLOAD) {
    // Confirm proceeds with the download; Back cancels and returns to the list.
    // wasPressed (not wasReleased) so the press that opened this screen — already
    // consumed in BROWSING — can't immediately confirm on its own release.
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      const int idx = pendingDownloadIndex;
      pendingDownloadIndex = -1;
      if (idx >= 0 && idx < searchResult.count) {
        startDownload(idx);
      } else {
        RenderLock lock(*this);
        state = BROWSING;
      }
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      pendingDownloadIndex = -1;
      {
        RenderLock lock(*this);
        state = BROWSING;
      }
      requestUpdate();
    }
    return;
  }

  if (state == SERIES_LIST) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      {
        RenderLock lock(*this);
        state = CATEGORY_SELECTION;
      }
      requestUpdate();
      return;
    }
    int tappedIndex;
    const auto tap = TouchListNav::tapRow(mappedInput, listRect(), seriesPage.count, selectedSeries,
                                          /*hasSubtitle=*/false, tappedIndex);
    if (tap != TouchListNav::TapResult::None) selectedSeries = tappedIndex;
    if (tap == TouchListNav::TapResult::SelectionMoved) {
      requestUpdate();
      return;
    }
    if (tap == TouchListNav::TapResult::Activated || mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      currentSeries = seriesPage.series[selectedSeries];
      currentCategory = CATEGORY_ALL_BOOKS;
      currentBookshelfId = 0;
      searchActive = false;
      beginBrowse();
      return;
    }
    pageThroughList();
    return;
  }

  if (state == BROWSING) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      if (fromReader()) {
        openBook(finishedBook.bookPath);
        return;
      }
      {
        RenderLock lock(*this);
        state = currentSeries.id != 0 ? SERIES_LIST : CATEGORY_SELECTION;
      }
      requestUpdate();
      return;
    }

    int tappedIndex;
    switch (TouchListNav::tapRow(mappedInput, listRect(), searchResult.count, selectedIndex,
                                 /*hasSubtitle=*/true, tappedIndex)) {
      case TouchListNav::TapResult::SelectionMoved:
        selectedIndex = tappedIndex;
        requestUpdate();
        return;
      case TouchListNav::TapResult::Activated:
        selectedIndex = tappedIndex;
        activateSelectedBook();
        return;
      case TouchListNav::TapResult::None:
        break;
    }

    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      activateSelectedBook();
      return;
    }

    // Plan to Read gives the front Right key to All to TBR, so only the side keys step there.
    if (browsingPlanToRead() && mappedInput.wasReleased(MappedInputManager::Button::Right)) {
      startTbrRun();
      return;
    }
    pageThroughList();
  }
}

// Stepping and paging through SERIES_LIST and BROWSING, whose pages are the server's.
void BookFusionBrowserActivity::pageThroughList() {
  const bool ofSeries = state == SERIES_LIST;
  int& selected = ofSeries ? selectedSeries : selectedIndex;
  const int totalItems = ofSeries ? seriesPage.count : searchResult.count;
  const int pageNumber = ofSeries ? seriesPageNumber : currentPage;
  const bool hasMore = ofSeries ? seriesPage.hasMore : searchResult.hasMore;
  const int totalCount = ofSeries ? seriesPage.totalCount : searchResult.totalCount;
  const int perPage = ofSeries ? BookFusionSeriesPage::MAX_SERIES : BookFusionSearchResult::MAX_BOOKS;
  const int lastPage = totalCount > 0 ? (totalCount + perPage - 1) / perPage : 0;
  const bool planToRead = !ofSeries && browsingPlanToRead();
  const auto load = [this, ofSeries](const int page) {
    if (ofSeries) {
      loadSeriesPage(page);
    } else {
      loadPage(page);
    }
  };

  // Tap = step through the current page. Falling off either end loads the
  // adjacent API page so paging works without requiring the hold-Up/Down
  // gesture. Coming back from a forward fall, the cursor lands on the
  // first item of the new page; coming back from a backward fall, it
  // lands on the last item — both keep "one step at a time" feeling
  // continuous across the page break.
  const auto nextBook = [&] {
    if (selected == totalItems - 1) {
      if (hasMore) {
        load(pageNumber + 1);
        return;
      }
      // On the last item of the last page — wrap forward to page 1 if we
      // know there's more than one page. Mirrors the tap-Up wrap from page 1
      // back to the last page. Lands on item 0 of page 1 so the continuous
      // step keeps going forward.
      if (pageNumber > 1) {
        load(1);
        return;
      }
    }
    selected = ButtonNavigator::nextIndex(selected, totalItems);
    requestUpdate();
  };

  const auto previousBook = [&] {
    // First item, not on page 1 → step back a page.
    // First item, already on page 1, and we know there are more pages →
    //   wrap all the way around to the last page.
    // Either case lands on the last item of the loaded page so backward
    // stepping feels continuous across the page break.
    if (selected == 0) {
      int target = 0;
      if (pageNumber > 1) {
        target = pageNumber - 1;
      } else if (lastPage > 1) {
        target = lastPage;
      }
      if (target > 0) {
        load(target);
        const int loaded = ofSeries ? seriesPage.count : searchResult.count;
        if (state != ERROR && loaded > 0) {
          selected = loaded - 1;
          requestUpdate();
        }
        return;
      }
    }
    selected = ButtonNavigator::previousIndex(selected, totalItems);
    requestUpdate();
  };

  if (planToRead) {
    buttonNavigator.onRelease({MappedInputManager::Button::Down}, nextBook);
    buttonNavigator.onRelease({MappedInputManager::Button::Up}, previousBook);
  } else {
    buttonNavigator.onNextRelease(nextBook);
    buttonNavigator.onPreviousRelease(previousBook);
  }

  // Hold = flip to the next/previous API page. Pagination is server-side
  // (only `hasMore` is known, not the total page count), so we just bounce off
  // the ends rather than wrapping.
  const auto nextApiPage = [&] {
    if (hasMore) {
      load(pageNumber + 1);
      return;
    }
    // No more pages forward — wrap to page 1 (jump semantics: land on
    // item 0). Mirrors the hold-Up wrap to the last page from page 1.
    if (pageNumber > 1) {
      load(1);
    }
  };

  const auto previousApiPage = [&] {
    if (pageNumber > 1) {
      load(pageNumber - 1);
      return;
    }
    // Already on page 1 — wrap to the last page when we know how many there
    // are (Total-Count). Lands on item 0 of the last page (jump semantics)
    // rather than the last item (which is the tap-Up continuous-step
    // behaviour). If totalCount is unknown we leave hold-Up as a no-op.
    if (lastPage > 1) {
      load(lastPage);
    }
  };

  // Full Touch: a vertical swipe flips API pages, matching the held side
  // key. Return immediately after dispatch — loadPage can leave BROWSING, so
  // the button bindings below must not run against a state we just left. The
  // lambdas' own bounds checks provide the one-page inertness pageSwipeDelta
  // deliberately doesn't (see its doc comment).
  switch (TouchListNav::pageSwipeDelta(mappedInput)) {
    case +1:
      nextApiPage();
      return;
    case -1:
      previousApiPage();
      return;
    default:
      break;
  }

  if (planToRead) {
    buttonNavigator.onContinuous({MappedInputManager::Button::Down}, nextApiPage);
    buttonNavigator.onContinuous({MappedInputManager::Button::Up}, previousApiPage);
  } else {
    buttonNavigator.onNextContinuous(nextApiPage);
    buttonNavigator.onPreviousContinuous(previousApiPage);
  }
}

void BookFusionBrowserActivity::activateSelectedBook() {
  if (selectedIndex < searchResult.count) {
    // Gate large image-heavy EPUBs behind a confirm screen — the API gives us
    // download_size up front, so we can ask before spending the transfer. A
    // PDF is converted to text only, so its images cost nothing on the device;
    // unsupported formats are rejected inside startDownload regardless.
    const auto& book = searchResult.books[selectedIndex];
    if (BookFusionDownload::formatIsEpub(book) && BookFusionDownload::isLarge(book)) {
      pendingDownloadIndex = selectedIndex;
      {
        RenderLock lock(*this);
        state = CONFIRM_LARGE_DOWNLOAD;
      }
      requestUpdate();
    } else {
      startDownload(selectedIndex);
    }
  }
}

void BookFusionBrowserActivity::drawDownloadDynamic(const int statusY) {
  const int pageWidth = renderer.getScreenWidth();

  // Clear just the status band to white before (re)drawing it. On the full
  // path the whole screen was already cleared so this is a harmless no-op; on
  // the partial path it wipes the previous phase label (Connecting / retrying
  // / Saving differ in width) so it doesn't ghost in the retained framebuffer.
  renderer.fillRect(0, statusY, pageWidth, 40, false);

  // Phase label set by startDownload (Connecting / wait notice / Saving /
  // retrying). Falls back to the generic STR_DOWNLOADING if somehow blank.
  const char* status = (downloadStatus[0] != '\0') ? downloadStatus : tr(STR_DOWNLOADING);
  renderer.drawCenteredText(UI_10_FONT_ID, statusY, status, true, EpdFontFamily::BOLD);
}

// List body between the header and the page-indicator strip. Shared by
// render() and the loop()'s tap hit-testing so the two can never disagree, and
// by both list states — the category menu and the BROWSING book list occupy the
// same band, and differ only in whether their rows carry a subtitle.
Rect BookFusionBrowserActivity::listRect() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int contentTop = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  // No explicit indicator reserve: drawList takes the counter strip out of the
  // rect it is handed (BaseTheme::pageIndicatorRect).
  const int contentHeight = renderer.getScreenHeight() - contentTop - metrics.buttonHintsHeight;
  return Rect{0, contentTop, renderer.getScreenWidth(), contentHeight};
}

void BookFusionBrowserActivity::render(RenderLock&&) {
  // Fast path: a progress tick on an already-painted Downloading screen. In
  // single-buffer mode the framebuffer survives between renders, so the header,
  // cover and title are still present — repaint only the dynamic status/progress
  // band instead of wiping everything and re-parsing the cover BMP from SD (the
  // SD read contends with the download's own writes on the HalStorage mutex).
  if (state == DOWNLOADING && downloadScreenPainted) {
    drawDownloadDynamic(downloadStatusY);
    if (SETTINGS.darkMode) renderer.invertScreen();
    renderer.displayBuffer();
    // Back to normal polarity: the next tick draws over this persistent card.
    if (SETTINGS.darkMode) renderer.invertScreen();
    return;
  }

  renderer.clearScreen();

  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const auto& metrics = UITheme::getInstance().getMetrics();

  const char* headerTitle;
  if (state == CATEGORY_SELECTION) {
    headerTitle = tr(STR_BF_BROWSE_LIBRARY);
  } else if (searchActive && searchHeader[0] != '\0') {
    // Browsing search results — header reads 'Search: <term>'.
    headerTitle = searchHeader;
  } else if (state == SERIES_LIST) {
    headerTitle = tr(STR_SERIES);
  } else if (currentSeries.id != 0) {
    headerTitle = currentSeries.title;
  } else if (fromReader()) {
    headerTitle = finishedBook.series.c_str();
  } else if (currentBookshelfId != 0) {
    // Browsing inside a user shelf — header reads the shelf's own name.
    headerTitle = currentBookshelfName;
  } else {
    headerTitle = I18N.get(CATEGORIES[currentCategory].nameId);
  }
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, headerTitle);

  if (state == CATEGORY_SELECTION) {
    // Same rect the loop()'s tap hit-testing uses — see listRect().
    const Rect menuRect = listRect();

    // Unified menu layout:
    //   [MENU_SEARCH_INDEX]                 → free-text search (magnifier icon)
    //   [MENU_CATEGORY_BASE..MENU_SERIES_INDEX) → functional categories (book/star/arrow/check/library icons)
    //   [MENU_SERIES_INDEX]                 → the series list (books icon)
    //   [MENU_SHELF_BASE..end]              → user shelves (folder icon)
    // No textual "── Bookshelves ──" separator: the icon changes between the
    // three groups are themselves the visual delimiters.
    const bool showShelves = bookshelvesLoaded && bookshelves.count > 0;
    const int total = MENU_SHELF_BASE + (showShelves ? bookshelves.count : 0);

    GUI.drawList(
        renderer, menuRect, total, selectedCategory,
        [this](int index) -> std::string {
          if (index == MENU_SEARCH_INDEX) return std::string(tr(STR_BF_SEARCH));
          if (index == MENU_SERIES_INDEX) return std::string(tr(STR_SERIES));
          if (index < MENU_SERIES_INDEX) {
            return std::string(I18N.get(CATEGORIES[index - MENU_CATEGORY_BASE].nameId));
          }
          return std::string(bookshelves.shelves[index - MENU_SHELF_BASE].name);
        },
        nullptr,
        [](int index) -> UIIcon {
          if (index == MENU_SEARCH_INDEX) return UIIcon::Search;
          if (index == MENU_SERIES_INDEX) return UIIcon::Series;
          if (index < MENU_SERIES_INDEX) return CATEGORIES[index - MENU_CATEGORY_BASE].icon;
          return UIIcon::Folder;
        },
        nullptr, true);

    // The page count is drawn by drawList itself, in the strip every screen
    // reserves for it — the category list pages by its own rows, so nothing
    // here needs to say it differently.

    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_OPEN), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    if (SETTINGS.darkMode) renderer.invertScreen();
    renderer.displayBuffer();
    return;
  }

  if (state == WIFI_SELECTION || state == LOADING) {
    renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2, tr(STR_LOADING));
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    if (SETTINGS.darkMode) renderer.invertScreen();
    renderer.displayBuffer();
    return;
  }

  if (state == TBR_CHECKING || state == TBR_NEXT_PAGE || state == TBR_SUMMARY) {
    renderTbrRun();
    if (SETTINGS.darkMode) renderer.invertScreen();
    renderer.displayBuffer();
    return;
  }

  if (state == ERROR) {
    // Failure reasons run to a few sentences; wrap them and centre the block
    // on the same midline a one-line message has always used.
    const auto lines = renderer.wrappedText(UI_10_FONT_ID, errorMsg, pageWidth - 40, 6, EpdFontFamily::BOLD);
    const int lineH = renderer.getLineHeight(UI_10_FONT_ID) + 4;
    int y = pageHeight / 2 - (static_cast<int>(lines.size()) - 1) * lineH / 2;
    for (const auto& line : lines) {
      renderer.drawCenteredText(UI_10_FONT_ID, y, line.c_str(), true, EpdFontFamily::BOLD);
      y += lineH;
    }
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    if (SETTINGS.darkMode) renderer.invertScreen();
    renderer.displayBuffer();
    return;
  }

  if (state == CONFIRM_LARGE_DOWNLOAD) {
    const int maxWidth = pageWidth - 40;
    const bool valid = pendingDownloadIndex >= 0 && pendingDownloadIndex < searchResult.count;
    const BookFusionBook& book = searchResult.books[valid ? pendingDownloadIndex : 0];

    auto title = renderer.truncatedText(UI_10_FONT_ID, valid ? book.title : "", maxWidth);
    const auto warnLines = renderer.wrappedText(SMALL_FONT_ID, tr(STR_BF_LARGE_BOOK_WARNING), maxWidth, 4);
    const int smallH = renderer.getTextHeight(SMALL_FONT_ID) + 6;

    // Centre the title + size + warning stack around the screen midpoint.
    const int blockH = 30 + 34 + static_cast<int>(warnLines.size()) * smallH;
    int y = pageHeight / 2 - blockH / 2;

    renderer.drawCenteredText(UI_10_FONT_ID, y, title.c_str(), true, EpdFontFamily::BOLD);
    y += 30;
    char sizeText[24];
    snprintf(sizeText, sizeof(sizeText), "%.1f MB", (valid ? book.downloadSize : 0) / (1024.0f * 1024.0f));
    renderer.drawCenteredText(UI_10_FONT_ID, y, sizeText, true, EpdFontFamily::BOLD);
    y += 34;
    for (const auto& line : warnLines) {
      renderer.drawCenteredText(SMALL_FONT_ID, y, line.c_str());
      y += smallH;
    }

    const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), tr(STR_DOWNLOAD), "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    if (SETTINGS.darkMode) renderer.invertScreen();
    renderer.displayBuffer();
    return;
  }

  if (state == DOWNLOADING) {
    // Frozen info card: cover (when pre-fetched) above title / author /
    // filesize+estimate / status. No progress bar — this frame is painted once
    // and then the screen holds it while the framebuffer is lent to TLS for
    // the whole transfer (see startDownload). Only the status line repaints
    // (retrying / Saving), via the fast path at the top of render().
    constexpr int lineH = 34;
    constexpr int coverTextGap = 20;
    const int maxWidth = pageWidth - 40;
    char line[128];

    const int lineCount = downloadSeries[0] != '\0' ? 5 : 4;

    // Centre the cover + text stack around the screen midpoint. Without a
    // cover this degrades to the plain centred text card.
    int y = pageHeight / 2 - lineCount * lineH / 2;
    if (downloadedCoverPath[0] != '\0') {
      FsFile coverFile;
      if (Storage.openFileForRead("BFB", downloadedCoverPath, coverFile)) {
        Bitmap bitmap(coverFile);
        if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getHeight() > 0) {
          const int coverH = metrics.homeCoverHeight;
          const int coverW = static_cast<int>(static_cast<float>(coverH) * static_cast<float>(bitmap.getWidth()) /
                                              static_cast<float>(bitmap.getHeight()));
          const int stackH = coverH + coverTextGap + lineCount * lineH;
          const int coverY = pageHeight / 2 - stackH / 2;
          renderer.drawBitmap(bitmap, (pageWidth - coverW) / 2, coverY, coverW, coverH, 0.0f);
          y = coverY + coverH + coverTextGap;
        }
        coverFile.close();
      }
    }

    snprintf(line, sizeof(line), tr(STR_DOWNLOAD_TITLE_FORMAT), downloadTitle);
    renderer.drawCenteredText(UI_10_FONT_ID, y, renderer.truncatedText(UI_10_FONT_ID, line, maxWidth).c_str(), true,
                              EpdFontFamily::BOLD);
    y += lineH;

    snprintf(line, sizeof(line), tr(STR_DOWNLOAD_AUTHOR_FORMAT), downloadAuthor);
    renderer.drawCenteredText(UI_10_FONT_ID, y, renderer.truncatedText(UI_10_FONT_ID, line, maxWidth).c_str());
    y += lineH;

    if (downloadSeries[0] != '\0') {
      snprintf(line, sizeof(line), tr(STR_DOWNLOAD_SERIES_FORMAT), downloadSeries);
      renderer.drawCenteredText(UI_10_FONT_ID, y, renderer.truncatedText(UI_10_FONT_ID, line, maxWidth).c_str());
      y += lineH;
    }

    if (downloadTotal > 0) {
      // Duration estimate from the observed transfer rate (TLS decrypt + SD
      // write on the C3; measured 2.7MB in ~90s on hardware); "approx."
      // absorbs the spread.
      constexpr size_t kEstimatedBytesPerSec = 30 * 1024;
      const unsigned estSec =
          static_cast<unsigned>((downloadTotal + kEstimatedBytesPerSec - 1) / kEstimatedBytesPerSec);
      char sizeStr[16];
      snprintf(sizeStr, sizeof(sizeStr), "%.1f MB", downloadTotal / (1024.0f * 1024.0f));
      if (estSec > 90) {
        snprintf(line, sizeof(line), tr(STR_DOWNLOAD_SIZE_MIN_FORMAT), sizeStr, (estSec + 59) / 60);
      } else {
        snprintf(line, sizeof(line), tr(STR_DOWNLOAD_SIZE_SEC_FORMAT), sizeStr, estSec);
      }
      renderer.drawCenteredText(UI_10_FONT_ID, y, line);
    }
    y += lineH;

    downloadStatusY = y;           // Shared with the fast-path partial repaint
    downloadScreenPainted = true;  // Card now lives in the persistent framebuffer
    if (tbrRun.downloading) {
      // Below the band drawDownloadDynamic() clears.
      snprintf(line, sizeof(line), tr(STR_BF_TBR_BOOK_FORMAT), static_cast<unsigned>(tbrRun.tried),
               static_cast<unsigned>(std::max(tbrRun.tried, tbrRun.toDownload)));
      renderer.drawCenteredText(UI_10_FONT_ID, y + 44, line);
      const auto labels = mappedInput.mapLabels(tr(STR_SEARCH_STOP), "", "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    }
    drawDownloadDynamic(y);
    if (SETTINGS.darkMode) renderer.invertScreen();
    renderer.displayBuffer();
    // Leave the persistent card in normal polarity for the fast-path ticks.
    if (SETTINGS.darkMode) renderer.invertScreen();
    return;
  }

  if (state == DOWNLOAD_COMPLETE) {
    // If pre-gen produced a cover, draw it above the text. Centre cover + text block
    // around pageHeight/2 by shifting text down by half the cover height + gap.
    int textBaseY = pageHeight / 2;
    if (downloadedCoverPath[0] != '\0') {
      FsFile coverFile;
      if (Storage.openFileForRead("BFB", downloadedCoverPath, coverFile)) {
        Bitmap bitmap(coverFile);
        if (bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getHeight() > 0) {
          const int coverH = metrics.homeCoverHeight;
          const int coverW = static_cast<int>(static_cast<float>(coverH) * static_cast<float>(bitmap.getWidth()) /
                                              static_cast<float>(bitmap.getHeight()));
          constexpr int coverTextGap = 20;
          const int coverY = pageHeight / 2 - (coverH + coverTextGap) / 2 - 15;
          renderer.drawBitmap(bitmap, (pageWidth - coverW) / 2, coverY, coverW, coverH, 0.0f);
          textBaseY = coverY + coverH + coverTextGap;
        }
        coverFile.close();
      }
    }

    renderer.drawCenteredText(UI_10_FONT_ID, textBaseY, tr(STR_BF_DOWNLOAD_COMPLETE), true, EpdFontFamily::BOLD);
    const int maxWidth = pageWidth - 40;
    auto title = renderer.truncatedText(UI_10_FONT_ID, downloadTitle, maxWidth);
    renderer.drawCenteredText(UI_10_FONT_ID, textBaseY + 30, title.c_str());
    if (tbrNote) renderer.drawCenteredText(UI_10_FONT_ID, textBaseY + 60, tbrNote);
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), fromReader() ? tr(STR_OPEN) : "", "",
                                              tbrOffer ? tr(STR_ADD_TO_TBR) : "", /*directional=*/false);
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, /*allSlots=*/true);
    if (SETTINGS.darkMode) renderer.invertScreen();
    renderer.displayBuffer();
    return;
  }

  if (state == SERIES_LIST) {
    char indicator[24];
    pageLabel(indicator, sizeof(indicator), seriesPageNumber, BookFusionSeriesPage::MAX_SERIES, seriesPage.totalCount,
              seriesPage.hasMore);
    GUI.drawList(
        renderer, listRect(), seriesPage.count, selectedSeries,
        [this](int index) -> std::string { return std::string(seriesPage.series[index].title); }, nullptr,
        [](int) { return UIIcon::Series; }, nullptr, false, nullptr, indicator);
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_OPEN), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    if (SETTINGS.darkMode) renderer.invertScreen();
    renderer.displayBuffer();
    return;
  }

  // BROWSING state — subtitle list with title + author + BookFusion icon (matches
  // RecentBooksActivity).
  const Rect contentRect = listRect();

  // These pages are the SERVER's, not this rect's rows, so the shared counter
  // strip gets our wording.
  char indicator[24];
  pageLabel(indicator, sizeof(indicator), currentPage, BookFusionSearchResult::MAX_BOOKS, searchResult.totalCount,
            searchResult.hasMore);

  GUI.drawList(
      renderer, contentRect, searchResult.count, selectedIndex,
      [this](int index) -> std::string { return std::string(searchResult.books[index].title); },
      [this](int index) -> std::string {
        const BookFusionBook& book = searchResult.books[index];
        if (currentSeries.id == 0 || book.seriesIndex < 0.0f) return std::string(book.authors);
        char line[80];
        snprintf(line, sizeof(line), "#%g \xC2\xB7 %s", static_cast<double>(book.seriesIndex), book.authors);
        return std::string(line);
      },
      [this](int index) { return downloadedFlags[index] ? UIIcon::Check : UIIcon::BookFusion; }, nullptr, false,
      nullptr, indicator);

  // Overlay a strike-through on rows whose format can't be read here (audio) so the user can
  // see the book exists but at a glance knows it can't be opened here. The rows
  // come from the theme's own geometry (so the overlay cannot page differently
  // from the list it marks up); only the in-row line offsets (title at itemY+7,
  // subtitle at itemY+30) are replicated here, and they are the one thing to
  // update if a theme ever moves them.
  {
    const auto geo = GUI.listGeometry(contentRect, selectedIndex, /*hasSubtitle=*/true);
    const int titleStrikeY = 7 + renderer.getLineHeight(UI_10_FONT_ID) / 2;
    const int subtitleStrikeY = 30 + renderer.getLineHeight(SMALL_FONT_ID) / 2;
    const int strikeLeft = metrics.contentSidePadding + 8;
    const int strikeRight = pageWidth - metrics.contentSidePadding - 8;
    for (int i = geo.pageStart; i < searchResult.count && i < geo.pageStart + geo.pageItems; ++i) {
      if (BookFusionDownload::formatIsSupported(searchResult.books[i])) continue;
      const int itemY = contentRect.y + (i % geo.pageItems) * geo.rowHeight;
      renderer.drawLine(strikeLeft, itemY + titleStrikeY, strikeRight, itemY + titleStrikeY, true);
      renderer.drawLine(strikeLeft, itemY + subtitleStrikeY, strikeRight, itemY + subtitleStrikeY, true);
    }
  }

  if (browsingPlanToRead()) {
    // Right runs All to TBR here, so its label must not trade places with the one beside it.
    const auto labels =
        mappedInput.mapLabels(tr(STR_BACK), tr(STR_DOWNLOAD), "", tr(STR_BF_ALL_TO_TBR), /*directional=*/false);
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, /*allSlots=*/true);
  } else {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_DOWNLOAD), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  if (SETTINGS.darkMode) renderer.invertScreen();
  renderer.displayBuffer();
}
