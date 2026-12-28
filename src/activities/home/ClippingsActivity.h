#pragma once

#include <I18n.h>

#include <memory>
#include <vector>

#include "ClippingStore.h"
#include "TbrStore.h"
#include "VocabStore.h"
#include "activities/Activity.h"
#include "util/BookmarkedBooks.h"
#include "util/ButtonNavigator.h"

struct Rect;
class DictionaryLookup;

// "Saved" on screen: a hub, like Settings. The root lists four sections, and
// opening one shows its list. Back from a section returns to the root; Back
// from the root goes Home.
//
// Highlights: every book with saved clippings, Kindle style: one row per book
// (title - author, clipping count). Confirm opens that book's clippings
// (EpubReaderClippingListActivity, standalone), where each clipping opens its
// full text and can jump into the book. Only the book list is held here
// (ClippedBookEntry, read from each clipping file's header); clippings
// themselves are loaded one book at a time by the per-book list.
//
// Bookmarks: the same for bookmarks (BookmarkedBooks). Confirm opens the book's
// own bookmark list (EpubReaderBookmarksActivity, standalone), where opening a
// bookmark opens the book on that page.
//
// Vocabulary: the words saved from the dictionary (VocabStore), newest first,
// with the book each came from. Confirm looks the word up again and opens its
// definition; holding Confirm deletes it. The list is one buffer of at most
// VocabStore::MAX_FILE_BYTES, loaded when the section is first opened.
//
// To Be Read: the reading list (TbrStore), built from the book menus. Confirm
// opens the book, holding Confirm takes it off. The front Left/Right keys, or
// the arrows on each row of a touch board, move a book up and down; the new
// order is written once, on the way out.
//
// With a Hardcover token the section also has Sync (HardcoverTbrActivity): the
// Right slot of a touch board's bottom bar. A key board needs both front keys to
// move a book, so there Left is Sync and Right is Move: after Move, the front and
// side keys carry the book until Confirm or Back.
//
// Reached from Home (Licorice's clipping card).
class ClippingsActivity final : public Activity {
 public:
  ClippingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~ClippingsActivity() override;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // Rows are tapped directly on both levels.
  bool handlesDirectTouch() const override { return true; }

 private:
  // Root rows, in display order; the value is also the open section's id.
  enum Section : int { SECTION_BOOKS = 0, SECTION_BOOKMARKS = 1, SECTION_VOCAB = 2, SECTION_TBR = 3, SECTION_COUNT };
  static constexpr int ROOT = -1;

  std::vector<ClippedBookEntry> books;
  std::vector<BookmarkedBooks::Book> bookmarked;  // loaded when its section is first opened
  bool bookmarkedLoaded = false;
  VocabStore::VocabList vocab;
  bool vocabLoaded = false;
  std::vector<TbrStore::Entry> tbr;  // loaded while its section is open
  bool tbrMoved = false;             // order changed since the last write
  bool canSync = false;              // there is a Hardcover token
  bool moving = false;               // key boards with canSync: Left/Right move the book
  // Created on the first lookup from the Vocabulary section and kept for the
  // visit, so a second word costs a lookup rather than another open.
  std::unique_ptr<DictionaryLookup> lookup;

  ButtonNavigator buttonNavigator;
  int openSection = ROOT;     // ROOT = the section list is showing
  int rootSelectedIndex = 0;  // row focus on the section list
  int selectedIndex = 0;      // row focus inside the open section
  // Swallow the Back release that closed a sub-screen, so it does not also
  // close this screen.
  bool waitForBackRelease = false;
  // Hold-Confirm delete latch (Vocabulary section): set when the hold fired, so the
  // release does not also open the next word.
  bool deleteHoldTriggered = false;
  // "Looking up..." or "Loading..." over the list before something blocks on the SD card.
  bool busy = false;
  StrId busyMessage = StrId::STR_DICT_LOOKING_UP;
  bool messageVisible = false;
  StrId message = StrId::STR_DICT_NOT_FOUND;
  unsigned long messageTime = 0;

  int itemCount() const;
  void openSectionAt(int section);
  void closeSection();
  void loopRoot();
  void loadBooks();
  void loadVocab();
  void activateSelected();
  void loadBookmarked();
  void openSelectedBook();
  void openSelectedBookmarked();
  void showBusy(StrId which);
  void openSelectedWord();
  bool deleteSelectedWord();
  void openSelectedTbr();
  void removeSelectedTbr();
  void moveSelectedTbr(int delta);
  void saveTbrOrder();
  void syncTbr();
  bool loopTbrKeys(int count);
  void drawTbrArrows() const;
  void drawTbrHints(const char* confirm, const char* sync, const char* move) const;
  // Hold Confirm (or a long tap): delete the word, or take the book off the list.
  bool holdDeletes() const { return openSection == SECTION_VOCAB || openSection == SECTION_TBR; }
  void deleteSelected();
  void showMessage(StrId which);
  // Newest first: row i of the list is entry size-1-i of the file.
  size_t vocabIndexForRow(int row) const { return vocab.size() - 1 - static_cast<size_t>(row); }
  // Shared by both levels: the root list and a section's list fill the same body.
  Rect listRect() const;
  // The same, less the arrow columns of the To Be Read section on touch boards.
  Rect rowsRect() const;
};
