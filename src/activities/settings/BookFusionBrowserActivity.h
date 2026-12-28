#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "BookFusionSyncClient.h"
#include "TbrStore.h"
#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

struct Rect;

/**
 * Browse and download books from the user's BookFusion library.
 *
 * Shows the user's library 10 books at a time (paginated).
 * Selecting a book fetches a pre-signed download URL, streams the EPUB
 * to the SD card, and writes a BookFusion sidecar via BookFusionBookIdStore
 * so that progress sync works immediately after download.
 *
 * The Plan to Read list feeds the To Be Read list: a book downloaded from it is
 * added at the end, and "All to TBR" adds every book of it that is on the card,
 * then offers to download the others.
 *
 * Opened from the end-of-book screen (SeriesNext), it goes straight to the next
 * book of that series. The reader is gone by then, so its heap is free for TLS;
 * leaving goes back to it through a restart, as a sync does.
 *
 * Requires a linked BookFusion account (token in BF_TOKEN_STORE).
 */
class BookFusionBrowserActivity final : public Activity {
 public:
  // The finished book whose next one to look for.
  struct SeriesNext {
    std::string bookPath;
    std::string series;
    float number = 0.0f;
  };

  explicit BookFusionBrowserActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("BookFusionBrowser", renderer, mappedInput) {}
  BookFusionBrowserActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, SeriesNext finished)
      : Activity("BookFusionBrowser", renderer, mappedInput), finishedBook(std::move(finished)) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return true; }
  // Full Touch tap dispatch covers the two list states — the category menu and
  // the BROWSING book list — both of which hit-test taps against listRect().
  // The remaining states (confirm / downloading / error) are single
  // prompts with no rows to aim at, so they keep the global tap-is-Confirm
  // injection, which activates the highlighted option.
  // The All to TBR summary and the complete screen have buttons of their own, so
  // only a tap on one of those counts there.
  bool handlesDirectTouch() const override { return isList() || state == TBR_SUMMARY || state == DOWNLOAD_COMPLETE; }
  // Only the lists have rows; the others' Confirm is on its button alone.
  bool tapActivatesConfirm() const override { return isList(); }

 private:
  enum State {
    CATEGORY_SELECTION,
    WIFI_SELECTION,
    LOADING,
    SERIES_LIST,
    BROWSING,
    CONFIRM_LARGE_DOWNLOAD,
    DOWNLOADING,
    DOWNLOAD_COMPLETE,
    TBR_CHECKING,   // All to TBR: reading the Plan to Read list, a page per loop pass
    TBR_NEXT_PAGE,  // All to TBR: finding the next book to download; each is a DOWNLOADING
    TBR_SUMMARY,
    ERROR
  };

  State state = CATEGORY_SELECTION;
  ButtonNavigator buttonNavigator;

  BookFusionSearchResult searchResult;                           // Current page of 10 books plus cover URLs (~5 KB)
  bool downloadedFlags[BookFusionSearchResult::MAX_BOOKS] = {};  // true if the book file already exists on SD
  int selectedIndex = 0;
  int currentPage = 1;

  // Category menu: which item is highlighted, and which one we're browsing.
  // The menu is a unified list of [Search, 5 categories, Series, N shelves]; indices
  // map via the MENU_* bases in the .cpp.
  int selectedCategory = 0;
  int currentCategory = 0;

  // User's custom shelves, fetched up front in onEnter() once WiFi is available
  // so the unified menu (categories + shelves) is fully populated before the user
  // picks anything. Bounded at MAX_SHELVES (~1.6 KB on the activity).
  BookFusionBookshelfList bookshelves;
  bool bookshelvesLoaded = false;

  // What to do after WiFi connects: open the category menu (entry flow) or
  // jump straight to fetching a page (user already picked a category).
  enum PendingWifiAction { WIFI_FOR_MENU, WIFI_FOR_PAGE, WIFI_FOR_SERIES, WIFI_FOR_NEXT };
  PendingWifiAction pendingWifiAction = WIFI_FOR_MENU;

  // When non-zero, the currently-displayed book list is filtered to this
  // shelf id (passed as `bookshelf_id` to /api/user/books/search). Zero means
  // a normal category-driven browse.
  uint32_t currentBookshelfId = 0;
  char currentBookshelfName[48] = {};  // header label when browsing a shelf

  // The Series list, a server page at a time, and the series being browsed (id 0: none). The page
  // stays loaded under a series' books, so Back returns to it without a request.
  BookFusionSeriesPage seriesPage;
  int seriesPageNumber = 1;
  int selectedSeries = 0;
  BookFusionSeries currentSeries;

  SeriesNext finishedBook;     // empty path: opened from the menu
  std::string downloadedPath;  // the last download, for Open on the complete screen
  bool restarting = false;     // onExit() leaves WiFi to openBook()

  // Free-text search over the whole library, sent as `query` to
  // /api/user/books/search. Empty means "not searching". Kept between visits to
  // the menu so re-opening Search prefills the last query (the KOReader plugin
  // does the same), and re-sent on every page fetch so pagination stays in the
  // result set.
  char searchQuery[64] = {};
  char searchHeader[80] = {};  // Pre-formatted 'Search: foo' header label
  // Whether searchQuery is actually filtering the current browse. Separate from
  // searchQuery being non-empty: the term is deliberately retained after the
  // user leaves the results (so re-opening Search prefills it) but must NOT be
  // sent once they pick a category or shelf instead.
  bool searchActive = false;

  // Large enough for pre-signed S3 URLs with safety margin (can be >2000 chars).
  char downloadUrl[4096] = {};
  char downloadTitle[64] = {};
  char downloadAuthor[64] = {};       // For the frozen Downloading info card
  char downloadSeries[80] = {};       // "Name #3"; empty when the book has no series
  size_t downloadTotal = 0;           // Expected size (API download_size) for the Filesize line
  char downloadedCoverPath[96] = {};  // Resolved thumb BMP path for DOWNLOAD_COMPLETE popup
  int pendingDownloadIndex = -1;      // Book awaiting CONFIRM_LARGE_DOWNLOAD acceptance
  // Phase label shown on the Downloading screen — "Connecting…" → "Downloading…"
  // → "Saving…". Updated at each long-running step so the user can see the activity
  // isn't stuck. Empty string falls back to the generic Downloading label.
  char downloadStatus[32] = {};

  // The Downloading screen re-renders on every ~2 s progress tick. A full
  // render() wipes the framebuffer and re-parses the cover BMP from SD — wasteful
  // SD churn that contends with the download's own writes on the shared
  // HalStorage mutex, and we have no spare heap to cache the decoded cover
  // (the transfer already runs at ~16 KB free; see HttpDownloader.cpp). Instead
  // we exploit single-buffer mode: the framebuffer persists between renders, so
  // once the cover/title are painted we repaint only the dynamic status/progress
  // band on each tick and leave the static pixels untouched.
  bool downloadScreenPainted = false;  // Full Downloading layout already in the framebuffer
  int downloadStatusY = 0;             // Y of the status line, shared by full + partial repaint
  void drawDownloadDynamic(int statusY);

  // One run of All to TBR.
  struct TbrRun {
    int page = 1;
    int index = 0;            // next book of searchResult to look at while downloading
    bool pageLoaded = false;  // searchResult holds `page`
    int checked = 0;
    int total = 0;  // books on the list, 0 when the server does not say
    uint16_t added = 0;
    uint16_t listed = 0;
    uint16_t finished = 0;
    uint16_t missing = 0;  // not on the card, and still to download
    uint16_t large = 0;    // of those, EPUBs over LARGE_BOOK_WARN_BYTES
    uint64_t missingBytes = 0;
    uint16_t unsupported = 0;    // audio books
    uint16_t unavailable = 0;    // the server refused them
    uint16_t toDownload = 0;     // books this download pass will try
    uint16_t tried = 0;          // of those, started
    uint8_t failuresInARow = 0;  // two end the pass
    uint8_t room = 0;            // free places on the list when the check ended
    bool downloading = false;    // between startTbrDownloads() and the summary
    bool checkDone = false;      // the whole list was read
    bool listFull = false;
    bool failed = false;  // errorMsg says why
  };
  TbrRun tbrRun;
  volatile bool stopRequested = false;  // Back during a run's transfer
  unsigned long lastStopPollMs = 0;
  bool ignoreBackRelease = false;  // the Back that stopped a run must not close its summary
  // The complete screen after a single download: where the book stands with the To Be Read list
  // (a translated string, or none), and whether Add to TBR is on offer.
  const char* tbrNote = nullptr;
  bool tbrOffer = false;
  int downloadedIndex = 0;  // of downloadedPath's book in searchResult
  void noteTbr(TbrStore::AddResult result);

  char errorMsg[224] = {};  // "Download failed: <reason> <resume hint> <log hint>" runs to ~190 chars

  // List body shared by both list states (category menu and BROWSING book
  // list) and by render() + the loop()'s tap hit-testing, so no two of them
  // can disagree about where the rows are.
  Rect listRect() const;
  // Download the highlighted book (via the large-download confirm gate) — the
  // Confirm press body, also fired by a Full Touch tap on the selected row.
  void activateSelectedBook();
  void onWifiSelectionComplete(bool success);
  void handleCategorySelection();
  // Prompt for a search term on the keyboard, then browse the results.
  void promptForSearch();
  // Fetch page 1 of whatever category / shelf / query is currently selected,
  // re-prompting for WiFi first if it dropped while we were in the menu.
  void beginBrowse();
  void loadShelvesAndShowMenu();
  void loadPage(int page);
  void openSeriesList();
  void loadSeriesPage(int page);
  // Finds the book after finishedBook and opens its series with it selected.
  void findSeriesNext();
  bool isList() const { return state == BROWSING || state == CATEGORY_SELECTION || state == SERIES_LIST; }
  bool fromReader() const { return !finishedBook.bookPath.empty(); }
  // With WiFi used, through a restart, which gives the reader an unfragmented heap.
  void openBook(const std::string& path);
  void pageThroughList();
  // Fetches a page into searchResult and looks its books up on the card. False with errorMsg set
  // when the request failed. Nothing may render during the call.
  bool fetchPage(int page);
  void startDownload(int bookIndex);

  enum class Transfer : uint8_t { Done, Unavailable, Failed, CardFailed, Stopped };
  // The whole download of one book, on the DOWNLOADING screen, which it leaves up. errorMsg is set
  // for Failed and CardFailed. Part of an All to TBR run: Back stops it, and Recent Books is left alone.
  Transfer transferBook(int bookIndex, bool partOfRun, std::string& filename);

  bool browsingPlanToRead() const;
  void startTbrRun();
  void checkTbrPage();
  void startTbrDownloads();
  void downloadNextForTbr();
  void showTbrSummary();
  bool canDownloadForTbr() const;
  bool stopPressed();
  void pollForStop();
  void renderTbrRun();
};
