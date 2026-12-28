#include "ClippingsActivity.h"

#include <BluetoothHIDManager.h>
#include <DevicePolicy.h>
#include <Epub.h>
#include <GfxRenderer.h>
#include <HardcoverTokenStore.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <memory>
#include <string>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "activities/RenderLock.h"
#include "activities/home/HardcoverTbrActivity.h"
#include "activities/reader/DictionaryDefinitionActivity.h"
#include "activities/reader/EpubReaderBookmarksActivity.h"
#include "activities/reader/EpubReaderClippingListActivity.h"
#include "components/UITheme.h"
#include "components/icons/chevrondown24.h"
#include "components/icons/chevronup24.h"
#include "components/icons/x24.h"
#include "fontIds.h"
#include "util/DictionaryLookup.h"
#include "util/TouchListNav.h"

namespace {
// Same hold as the per-book clipping list's hold-Confirm delete.
constexpr unsigned long VOCAB_DELETE_HOLD_MS = 1000;
// How long a "Not found" / "No dictionary set" popup stays over the list.
constexpr unsigned long MESSAGE_DURATION_MS = 1500;
// The up, down and remove columns at the right of a To Be Read row. Remove is wider, which
// keeps it away from the arrow beside it.
constexpr int ARROW_COLUMN_W = 42;
constexpr int REMOVE_COLUMN_W = 54;
constexpr int ROW_CONTROLS_W = 2 * ARROW_COLUMN_W + REMOVE_COLUMN_W;
// From the screen edge to the remove column: clears the scroll bar.
constexpr int ROW_CONTROLS_INSET = 20;
}  // namespace

ClippingsActivity::ClippingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("Clippings", renderer, mappedInput) {}

// Out of line: DictionaryLookup is only forward-declared in the header.
ClippingsActivity::~ClippingsActivity() = default;

void ClippingsActivity::onEnter() {
  Activity::onEnter();
  // Entered from a Home press: its Back may still be held / about to release.
  waitForBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
  openSection = ROOT;
  rootSelectedIndex = 0;
  selectedIndex = 0;
  loadBooks();
  requestUpdate();
}

void ClippingsActivity::onExit() {
  books.clear();
  books.shrink_to_fit();
  std::vector<BookmarkedBooks::Book>().swap(bookmarked);
  bookmarkedLoaded = false;
  // Release the list buffer and the dictionary session (its open files and
  // chunk table) before Home is rebuilt.
  std::string().swap(vocab.text);
  std::vector<uint32_t>().swap(vocab.starts);
  saveTbrOrder();
  std::vector<TbrStore::Entry>().swap(tbr);
  vocabLoaded = false;
  lookup.reset();
  Activity::onExit();
}

int ClippingsActivity::itemCount() const {
  switch (openSection) {
    case SECTION_BOOKS:
      return static_cast<int>(books.size());
    case SECTION_BOOKMARKS:
      return static_cast<int>(bookmarked.size());
    case SECTION_VOCAB:
      return static_cast<int>(vocab.size());
    case SECTION_TBR:
      return static_cast<int>(tbr.size());
    default:
      return SECTION_COUNT;  // the root lists the sections
  }
}

void ClippingsActivity::loadBooks() {
  books.clear();
  books.reserve(16);  // typical library; getAllClippedBooks push_backs one per clipped book
  ClippingStore::getAllClippedBooks(books);
  std::sort(books.begin(), books.end(),
            [](const ClippedBookEntry& a, const ClippedBookEntry& b) { return a.bookTitle < b.bookTitle; });
  if (openSection == SECTION_BOOKS && selectedIndex >= static_cast<int>(books.size())) {
    selectedIndex = std::max(0, static_cast<int>(books.size()) - 1);
  }
}

void ClippingsActivity::loadVocab() {
  if (!VocabStore::load(vocab)) {
    LOG_ERR("CLIP", "Failed to load the vocabulary list");
  }
  vocabLoaded = true;
}

void ClippingsActivity::showBusy(const StrId which) {
  busyMessage = which;
  busy = true;
  requestUpdateAndWait();
  busy = false;
}

void ClippingsActivity::loadBookmarked() {
  std::vector<BookmarkedBooks::Book> found;
  BookmarkedBooks::load(
      found, [](void* self) { static_cast<ClippingsActivity*>(self)->showBusy(StrId::STR_LOADING); }, this);
  RenderLock lock(*this);  // render() reads the rows
  bookmarked = std::move(found);
  bookmarkedLoaded = true;
}

void ClippingsActivity::openSectionAt(const int section) {
  if (section < 0 || section >= SECTION_COUNT) return;
  // Before the section shows: its "Loading..." goes over the section list, not an empty one.
  if (section == SECTION_BOOKMARKS && !bookmarkedLoaded) loadBookmarked();
  openSection = section;
  selectedIndex = 0;
  deleteHoldTriggered = false;
  // Loaded lazily: a reader who never opens the section never pays for the buffer.
  if (openSection == SECTION_VOCAB && !vocabLoaded) loadVocab();
  if (openSection == SECTION_TBR) {
    TbrStore::load(tbr);
    canSync = HC_TOKEN_STORE.hasToken();
    editing = false;
  }
  requestUpdate();
}

void ClippingsActivity::closeSection() {
  saveTbrOrder();
  rootSelectedIndex = openSection;
  openSection = ROOT;
  selectedIndex = 0;
  deleteHoldTriggered = false;
  requestUpdate();
}

void ClippingsActivity::activateSelected() {
  if (openSection == SECTION_BOOKS) {
    openSelectedBook();
  } else if (openSection == SECTION_BOOKMARKS) {
    openSelectedBookmarked();
  } else if (openSection == SECTION_TBR) {
    openSelectedTbr();
  } else {
    openSelectedWord();
  }
}

void ClippingsActivity::openSelectedBook() {
  if (selectedIndex < 0 || selectedIndex >= static_cast<int>(books.size())) return;
  const ClippedBookEntry& book = books[static_cast<size_t>(selectedIndex)];
  // Open on a clipping launches the reader (replacing this screen); the
  // handler only runs on Back.
  startActivityForResult(std::make_unique<EpubReaderClippingListActivity>(renderer, mappedInput, book.bookPath,
                                                                          book.bookTitle, book.bookAuthor),
                         [this](const ActivityResult&) {
                           // Clippings may have been deleted there: refresh the counts.
                           loadBooks();
                           waitForBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
                           requestUpdate();
                         });
}

void ClippingsActivity::openSelectedBookmarked() {
  if (selectedIndex < 0 || selectedIndex >= static_cast<int>(bookmarked.size())) return;
  const BookmarkedBooks::Book& book = bookmarked[static_cast<size_t>(selectedIndex)];
  // Opening a book whose cache was cleared indexes it again, which takes seconds.
  if (!Epub::hasCache(book.path, "/.crosspoint", /*skipLoadingCss=*/true)) showBusy(StrId::STR_LOADING);
  // Open on a bookmark launches the reader (replacing this screen); the handler only runs on Back.
  const size_t row = static_cast<size_t>(selectedIndex);
  startActivityForResult(std::make_unique<EpubReaderBookmarksActivity>(renderer, mappedInput, book.path, book.title),
                         [this, row](const ActivityResult&) {
                           // Bookmarks may have been deleted there.
                           const uint16_t left = BookmarkedBooks::countFor(bookmarked[row].path);
                           {
                             RenderLock lock(*this);  // render() reads the rows
                             bookmarked[row].count = left;
                             if (left == 0) bookmarked.erase(bookmarked.begin() + static_cast<std::ptrdiff_t>(row));
                             selectedIndex =
                                 std::max(0, std::min(selectedIndex, static_cast<int>(bookmarked.size()) - 1));
                           }
                           waitForBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
                           requestUpdate();
                         });
}

void ClippingsActivity::openSelectedTbr() {
  if (selectedIndex < 0 || selectedIndex >= static_cast<int>(tbr.size())) return;
  onSelectBook(tbr[static_cast<size_t>(selectedIndex)].path);  // replaces this screen; onExit() saves the order
}

void ClippingsActivity::removeSelectedTbr() {
  if (selectedIndex < 0 || selectedIndex >= static_cast<int>(tbr.size())) return;
  {
    RenderLock lock(*this);  // render() reads the rows
    tbr.erase(tbr.begin() + selectedIndex);
    selectedIndex = std::max(0, std::min(selectedIndex, static_cast<int>(tbr.size()) - 1));
    if (tbr.empty()) editing = false;
  }
  tbrMoved = true;
  saveTbrOrder();
  requestUpdate();
}

void ClippingsActivity::moveSelectedTbr(const int delta) {
  const int to = selectedIndex + delta;
  if (to < 0 || to >= static_cast<int>(tbr.size())) return;
  {
    RenderLock lock(*this);  // render() reads the rows
    std::swap(tbr[static_cast<size_t>(selectedIndex)], tbr[static_cast<size_t>(to)]);
    selectedIndex = to;
  }
  tbrMoved = true;
  requestUpdate();
}

void ClippingsActivity::saveTbrOrder() {
  if (!tbrMoved) return;
  tbrMoved = false;
  if (!TbrStore::save(tbr)) LOG_ERR("CLIP", "Reading list not saved");
}

void ClippingsActivity::syncTbr() {
  saveTbrOrder();
  // The sync needs the heap for TLS: the vocabulary is read again when its section opens.
  std::string().swap(vocab.text);
  std::vector<uint32_t>().swap(vocab.starts);
  vocabLoaded = false;
  lookup.reset();
  startActivityForResult(std::make_unique<HardcoverTbrActivity>(renderer, mappedInput), [this](const ActivityResult&) {
    {
      RenderLock lock(*this);
      TbrStore::load(tbr);
      selectedIndex = std::max(0, std::min(selectedIndex, static_cast<int>(tbr.size()) - 1));
    }
    waitForBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
    requestUpdate();
  });
}

// The front Left/Right pair of the To Be Read section, and on key boards the side pair, which
// alone moves the cursor there. True when nothing else may act on this pass.
bool ClippingsActivity::loopTbrKeys(const int count) {
  using Button = MappedInputManager::Button;
#if FREEINK_CAP_TOUCH
  (void)count;
  if (!canSync || !mappedInput.wasReleased(Button::Right)) return false;
  syncTbr();
  return true;
#else
  if (editing) {
    buttonNavigator.onPressAndContinuous({Button::Left, Button::Up}, [this] { moveSelectedTbr(-1); });
    buttonNavigator.onPressAndContinuous({Button::Right, Button::Down}, [this] { moveSelectedTbr(1); });
    return true;
  }
  if (canSync && mappedInput.wasReleased(Button::Left)) {
    syncTbr();
    return true;
  }
  if (count == 0) return true;
  if (mappedInput.wasReleased(Button::Right)) {
    editing = true;
    requestUpdate();
    return true;
  }
  buttonNavigator.onRelease({Button::Down}, [this, count] {
    selectedIndex = ButtonNavigator::nextIndex(selectedIndex, count);
    requestUpdate();
  });
  buttonNavigator.onRelease({Button::Up}, [this, count] {
    selectedIndex = ButtonNavigator::previousIndex(selectedIndex, count);
    requestUpdate();
  });
  return true;
#endif
}

void ClippingsActivity::deleteSelected() {
  if (openSection == SECTION_TBR) {
    removeSelectedTbr();
  } else {
    deleteSelectedWord();
  }
}

void ClippingsActivity::showMessage(const StrId which) {
  message = which;
  messageVisible = true;
  messageTime = millis();
  requestUpdate();
}

void ClippingsActivity::openSelectedWord() {
  if (selectedIndex < 0 || selectedIndex >= static_cast<int>(vocab.size())) return;

  if (SETTINGS.dictionaryName[0] == '\0') {
    showMessage(StrId::STR_DICT_NO_DICT_SET);
    return;
  }
#if CROSSPOINT_BLE_EXCLUSIVE
  // Same refusal as the reader's lookup (EpubReaderActivity::dictionaryLookupAllowed):
  // the definition and its layout come off the heap the BLE stack is holding.
  if (BluetoothHIDManager::getInstance().isEnabled()) {
    showMessage(StrId::STR_DICT_BT_ON);
    return;
  }
#endif
  if (!lookup) {
    // Heap, not a member: a Dictionary holds open files and its index state,
    // which this screen only needs once a word is opened.
    lookup = makeUniqueNoThrow<DictionaryLookup>();
    if (!lookup) {
      LOG_ERR("CLIP", "OOM: dictionary session");
      showMessage(StrId::STR_DICT_LOW_MEMORY);
      return;
    }
  }

  const std::string word = vocab.wordAt(vocabIndexForRow(selectedIndex));
  lookup->prepare();
  busyMessage = lookup->needsIndexing() ? StrId::STR_DICT_INDEXING : StrId::STR_DICT_LOOKING_UP;
  // Paint the busy popup BEFORE the lookup blocks on the SD card.
  busy = true;
  requestUpdateAndWait();

  DictionaryLookup::Outcome outcome;
  {
    // run() borrows the framebuffer as its inflate window: no paint may
    // happen until it returns, and the screen is fully repainted after.
    RenderLock lock(*this);
    busy = false;
    outcome = lookup->run(renderer, word.c_str());
  }

  if (!outcome.found) {
    showMessage(outcome.message);
    return;
  }
  // No vocabulary hooks (the word is saved already); nested lookups inside the
  // definition use this screen's session.
  startActivityForResult(
      std::make_unique<DictionaryDefinitionActivity>(renderer, mappedInput, std::move(outcome.headword),
                                                     std::move(outcome.definition), outcome.html, lookup.get(), word),
      [this](const ActivityResult&) {
        waitForBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
        requestUpdate();
      });
}

bool ClippingsActivity::deleteSelectedWord() {
  if (selectedIndex < 0 || selectedIndex >= static_cast<int>(vocab.size())) return false;
  if (!VocabStore::remove(vocab, vocabIndexForRow(selectedIndex))) {
    showMessage(StrId::STR_VOCAB_SAVE_FAILED);
    return false;
  }
  if (selectedIndex >= static_cast<int>(vocab.size())) {
    selectedIndex = std::max(0, static_cast<int>(vocab.size()) - 1);
  }
  requestUpdate();
  return true;
}

void ClippingsActivity::loop() {
  if (messageVisible && millis() - messageTime >= MESSAGE_DURATION_MS) {
    messageVisible = false;
    requestUpdate();
  }

  if (waitForBackRelease) {
    if (mappedInput.isPressed(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      return;
    }
    waitForBackRelease = false;
  }

  if (editing) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      editing = false;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      removeSelectedTbr();
      return;
    }
  }

  // A section returns to the section list; the list goes Home.
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (openSection == ROOT) {
      onGoHome();
    } else {
      closeSection();
    }
    return;
  }

  if (openSection == ROOT) {
    loopRoot();
    return;
  }

#if FREEINK_CAP_TOUCH
  if (CrossPointSettings::FULL_TOUCH_UI) {
    int lx, ly;
    // Long tap on a row: the hold-Confirm delete.
    if (holdDeletes() && itemCount() > 0 && mappedInput.wasTouchLongPressPoint(lx, ly)) {
      const int row = GUI.hitTestList(listRect(), itemCount(), selectedIndex, /*hasSubtitle=*/true, lx, ly);
      if (row >= 0) {
        selectedIndex = row;
        mappedInput.suppressTouchContact();
        deleteSelected();
        return;
      }
    }
    if (openSection == SECTION_TBR && TouchListNav::touchContact(mappedInput, lx, ly) == TouchListNav::Contact::Tap) {
      const Rect rows = rowsRect();
      const int column = lx - (rows.x + rows.width);
      const int row = GUI.hitTestList(listRect(), itemCount(), selectedIndex, /*hasSubtitle=*/true, lx, ly);
      if (row >= 0 && column >= 0) {
        if (column >= ROW_CONTROLS_W) return;  // the edge past the X: a missed tap must not remove
        selectedIndex = row;
        if (column >= 2 * ARROW_COLUMN_W) {
          removeSelectedTbr();
        } else {
          moveSelectedTbr(column < ARROW_COLUMN_W ? -1 : 1);
        }
        requestUpdate();  // the first and last rows have no such move, but the cursor may have
        return;
      }
    }
  }
#endif

  const int count = itemCount();
  if (count == 0) {
    if (openSection == SECTION_TBR) loopTbrKeys(count);  // Sync works on an empty list too
    return;
  }

  int tappedIndex;
  switch (TouchListNav::tapRow(mappedInput, rowsRect(), count, selectedIndex, /*hasSubtitle=*/true, tappedIndex)) {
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

  // Hold Confirm to delete the selected word or book, as in the per-book
  // clipping list. Fires while held; the latch eats the release.
  if (holdDeletes() && !editing && mappedInput.isPressed(MappedInputManager::Button::Confirm) &&
      mappedInput.getHeldTime() >= VOCAB_DELETE_HOLD_MS && !deleteHoldTriggered) {
    deleteHoldTriggered = true;
    deleteSelected();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (deleteHoldTriggered) {
      deleteHoldTriggered = false;
      return;
    }
    activateSelected();
    return;
  }

  const int pageItems = GUI.listGeometry(listRect(), selectedIndex, /*hasSubtitle=*/true).pageItems;
  if (openSection == SECTION_TBR && loopTbrKeys(count)) return;
  buttonNavigator.onNextRelease([this, count] {
    selectedIndex = ButtonNavigator::nextIndex(selectedIndex, count);
    requestUpdate();
  });
  buttonNavigator.onPreviousRelease([this, count] {
    selectedIndex = ButtonNavigator::previousIndex(selectedIndex, count);
    requestUpdate();
  });
  if (TouchListNav::pageSwipe(mappedInput, count, pageItems, selectedIndex)) {
    requestUpdate();
    return;
  }
  buttonNavigator.onNextContinuous([this, count, pageItems] {
    selectedIndex = ButtonNavigator::nextPageIndex(selectedIndex, count, pageItems);
    requestUpdate();
  });
  buttonNavigator.onPreviousContinuous([this, count, pageItems] {
    selectedIndex = ButtonNavigator::previousPageIndex(selectedIndex, count, pageItems);
    requestUpdate();
  });
}

namespace {
// Root row labels, indexed by Section.
constexpr StrId SECTION_NAMES[] = {StrId::STR_SAVED_HIGHLIGHTS, StrId::STR_BOOKMARKS, StrId::STR_VOCABULARY,
                                   StrId::STR_TBR};
constexpr StrId SECTION_DESCRIPTIONS[] = {StrId::STR_CLIPPINGS_BOOKS_DESC, StrId::STR_BOOKMARKS_DESC,
                                          StrId::STR_VOCABULARY_DESC, StrId::STR_TBR_DESC};
constexpr StrId EMPTY_MESSAGES[] = {StrId::STR_NO_SAVED_HIGHLIGHTS, StrId::STR_NO_SAVED_BOOKMARKS,
                                    StrId::STR_NO_VOCABULARY, StrId::STR_NO_TBR};
constexpr UIIcon SECTION_ICONS[] = {UIIcon::Clippings, UIIcon::Bookmark, UIIcon::BookA, UIIcon::Library};
}  // namespace

// The section list: the same controls as the Settings root.
void ClippingsActivity::loopRoot() {
  int tappedIndex;
  switch (TouchListNav::tapRow(mappedInput, listRect(), SECTION_COUNT, rootSelectedIndex, /*hasSubtitle=*/true,
                               tappedIndex)) {
    case TouchListNav::TapResult::SelectionMoved:
      rootSelectedIndex = tappedIndex;
      requestUpdate();
      return;
    case TouchListNav::TapResult::Activated:
      openSectionAt(tappedIndex);
      return;
    case TouchListNav::TapResult::None:
      break;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    openSectionAt(rootSelectedIndex);
    return;
  }
  buttonNavigator.onNextRelease([this] {
    rootSelectedIndex = ButtonNavigator::nextIndex(rootSelectedIndex, SECTION_COUNT);
    requestUpdate();
  });
  buttonNavigator.onPreviousRelease([this] {
    rootSelectedIndex = ButtonNavigator::previousIndex(rootSelectedIndex, SECTION_COUNT);
    requestUpdate();
  });
}

// Shared by render() and loop()'s tap hit-testing so the two can never disagree.
Rect ClippingsActivity::listRect() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int contentTop = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  const int contentHeight =
      renderer.getScreenHeight() - contentTop - metrics.buttonHintsHeight - metrics.verticalSpacing * 2;
  return Rect{0, contentTop, renderer.getScreenWidth(), contentHeight};
}

Rect ClippingsActivity::rowsRect() const {
  Rect rect = listRect();
#if FREEINK_CAP_TOUCH
  if (openSection == SECTION_TBR) rect.width -= ROW_CONTROLS_W + ROW_CONTROLS_INSET;
#endif
  return rect;
}

// Up, down and remove on every visible row; no arrow where the row cannot go that way.
void ClippingsActivity::drawTbrRowControls() const {
  constexpr int ICON = 24;
  const Rect rows = rowsRect();
  const auto geometry = GUI.listGeometry(listRect(), selectedIndex, /*hasSubtitle=*/true);
  const int count = static_cast<int>(tbr.size());
  const int end = std::min(count, geometry.pageStart + geometry.pageItems);
  const int upX = rows.x + rows.width + ARROW_COLUMN_W / 2;
  const int downX = upX + ARROW_COLUMN_W;
  const int removeX = rows.x + rows.width + 2 * ARROW_COLUMN_W + REMOVE_COLUMN_W / 2;
  // The Classic theme's selected row is black.
  const bool blackSelection = SETTINGS.uiTheme == CrossPointSettings::UI_THEME::CLASSIC;
  for (int i = geometry.pageStart; i < end; i++) {
    const bool ink = !(blackSelection && i == selectedIndex);
    const int cy = rows.y + (i - geometry.pageStart) * geometry.rowHeight + geometry.rowHeight / 2;
    // drawIcon() rounds down to a multiple of 8 on the page; take the nearest one instead.
    const int top = (cy - ICON / 2 + 4) / 8 * 8;
    const auto icon = [this, top, ink](const uint8_t* bitmap, const int cx) {
      renderer.drawIcon(bitmap, cx - ICON / 2, top, ICON, ICON, ink);
    };
    if (i > 0) icon(ChevronUp24Icon, upX);
    if (i < count - 1) icon(ChevronDown24Icon, downX);
    icon(X24Icon, removeX);
  }
}

// The To Be Read section's keys, as loopTbrKeys() reads them. Sync and Edit are actions, not
// directions: they stay put when the reader is turned. A touch board has its rows' own controls,
// so it needs no Edit.
void ClippingsActivity::drawTbrHints() const {
  const bool any = !tbr.empty();
  const char* open = any ? tr(STR_OPEN) : "";
  const char* sync = canSync ? tr(STR_READER_ACTION_SYNC) : "";
  const auto labels = editing ? mappedInput.mapLabels(tr(STR_DONE), tr(STR_REMOVE), "^", "v", false)
                      : !CrossPointSettings::FULL_TOUCH_UI
                          ? mappedInput.mapLabels(tr(STR_BACK), open, sync, any ? tr(STR_TBR_EDIT) : "", false)
                      : canSync || !any ? mappedInput.mapLabels(tr(STR_BACK), open, "", sync, false)
                                        : mappedInput.mapLabels(tr(STR_BACK), open, tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, /*allSlots=*/true);
}

void ClippingsActivity::render(RenderLock&&) {
  renderer.clearScreen();

  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const Rect headerRect{0, metrics.topPadding, pageWidth, metrics.headerHeight};

  const int count = itemCount();
  if (openSection == ROOT) {
    GUI.drawHeader(renderer, headerRect, tr(STR_SAVED_CONTENT));
    GUI.drawList(
        renderer, listRect(), SECTION_COUNT, rootSelectedIndex,
        [](const int index) { return std::string(I18N.get(SECTION_NAMES[index])); },
        [](const int index) { return std::string(I18N.get(SECTION_DESCRIPTIONS[index])); },
        [](const int index) { return SECTION_ICONS[index]; });
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_OPEN), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else if (count == 0) {
    GUI.drawHeader(renderer, headerRect, I18N.get(SECTION_NAMES[openSection]));
    const Rect r = listRect();
    renderer.drawCenteredText(UI_10_FONT_ID, r.y + 20, I18N.get(EMPTY_MESSAGES[openSection]));
    if (openSection == SECTION_TBR && canSync) {
      renderer.drawCenteredText(UI_10_FONT_ID, r.y + 30 + renderer.getLineHeight(UI_10_FONT_ID), tr(STR_NO_TBR_SYNC));
    }
    if (openSection == SECTION_TBR) {
      drawTbrHints();
    } else {
      const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, /*allSlots=*/true);
    }
  } else {
    GUI.drawHeader(renderer, headerRect, I18N.get(SECTION_NAMES[openSection]));
    if (openSection == SECTION_BOOKS) {
      GUI.drawList(
          renderer, listRect(), count, selectedIndex, [this](const int index) { return books[index].bookTitle; },
          [this](const int index) { return books[index].bookAuthor; }, nullptr,
          [this](const int index) { return std::to_string(books[index].count); }, false);
    } else if (openSection == SECTION_BOOKMARKS) {
      GUI.drawList(
          renderer, listRect(), count, selectedIndex, [this](const int index) { return bookmarked[index].title; },
          [this](const int index) { return bookmarked[index].author; }, nullptr,
          [this](const int index) { return std::to_string(bookmarked[index].count); }, false);
    } else if (openSection == SECTION_TBR) {
      GUI.drawList(
          renderer, listRect(), count, selectedIndex, [this](const int index) { return tbr[index].title; },
          [this](const int index) { return tbr[index].author; }, nullptr, nullptr, false, nullptr, nullptr, false,
          CrossPointSettings::FULL_TOUCH_UI ? ROW_CONTROLS_W : 0);
#if FREEINK_CAP_TOUCH
      drawTbrRowControls();
#endif
    } else {
      // Rows are copied out of the list buffer per visible row (a word and a
      // short title), never for the whole list.
      GUI.drawList(
          renderer, listRect(), count, selectedIndex,
          [this](const int index) { return vocab.wordAt(vocabIndexForRow(index)); },
          [this](const int index) { return vocab.bookAt(vocabIndexForRow(index)); }, nullptr, nullptr, false);
    }
    if (openSection == SECTION_TBR) {
      drawTbrHints();
    } else {
      const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_OPEN), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    }
  }

  // drawPopup() inverts for dark mode and pushes the frame itself.
  if (busy) {
    GUI.drawPopup(renderer, I18N.get(busyMessage));
    return;
  }
  if (messageVisible) {
    GUI.drawPopup(renderer, I18N.get(message));
    return;
  }
  if (SETTINGS.darkMode) renderer.invertScreen();
  renderer.displayBuffer();
}
