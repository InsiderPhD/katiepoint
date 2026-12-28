#include "HardcoverTbr.h"

#include <HardcoverTitleMatch.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_task_wdt.h>

#include <algorithm>
#include <string>

#include "TbrStore.h"
#include "util/BookFinished.h"

bool HardcoverTbr::prepare() {
  result = Counts{};
  matches.clear();
  if (!index.open(library::libraryIndexPath())) {
    LOG_ERR("HCT", "No Library index");
    return false;
  }
  bookCount = index.bookCount();
  // Heap: 8 bytes per book on the card (1.6 KB for 200) until the shelf has been read. The titles
  // themselves stay on the card; reading the whole index again for every shelf page would take
  // longer than the requests.
  titles = makeUniqueNoThrow<TitleHashes[]>(bookCount);
  if (!titles) {
    LOG_ERR("HCT", "OOM: titles of %u books", static_cast<unsigned>(bookCount));
    return false;
  }
  library::ClixRecord record;
  std::string title;
  std::string author;
  for (uint16_t i = 0; i < bookCount; i++) {
    if ((i & 0x0Fu) == 0) esp_task_wdt_reset();
    titles[i] = {0, 0};
    if (!index.readRecord(i, record) || !index.readDisplayText(record, title, author)) continue;
    const hardcover::TitleKeys keys(title.c_str());
    titles[i] = {hardcover::keyHash(keys.full), hardcover::keyHash(keys.cut)};
  }
  return true;
}

HardcoverSyncClient::Error HardcoverTbr::fetch() {
  const auto err = HardcoverSyncClient::forEachWantToRead(
      [](void* context, const HardcoverShelfBook& book) { static_cast<HardcoverTbr*>(context)->match(book); }, this);
  titles.reset();
  LOG_INF("HCT", "Want to Read: %u books, %u on this card (%s)", static_cast<unsigned>(result.wanted),
          static_cast<unsigned>(result.onCard), HardcoverSyncClient::errorString(err));
  return err;
}

// Hashes find the candidates in RAM; only those are read back from the card and compared.
void HardcoverTbr::match(const HardcoverShelfBook& book) {
  result.wanted++;
  const hardcover::TitleKeys wanted(book.title);
  const uint32_t full = hardcover::keyHash(wanted.full);
  const uint32_t cut = hardcover::keyHash(wanted.cut);
  if (full == 0) return;

  int best = 0;
  uint16_t bestOrdinal = 0;
  library::ClixRecord record;
  std::string title;
  std::string author;
  for (uint16_t i = 0; i < bookCount && best < 2; i++) {
    const TitleHashes& own = titles[i];
    if (own.full != full && own.cut != full && own.full != cut) continue;
    if (!index.readRecord(i, record) || !index.readDisplayText(record, title, author)) continue;
    const int quality = hardcover::titleMatch(hardcover::TitleKeys(title.c_str()), wanted);
    if (quality <= best || !book.isBy(author.c_str())) continue;
    best = quality;
    bestOrdinal = i;
  }
  if (best == 0) {
    LOG_DBG("HCT", "Not on the card: %s", book.title);
    return;
  }
  result.onCard++;
  if (std::find(matches.begin(), matches.end(), bestOrdinal) == matches.end()) matches.push_back(bestOrdinal);
}

bool HardcoverTbr::apply() {
  std::vector<TbrStore::Entry> entries;
  if (!TbrStore::load(entries)) return false;
  library::ClixRecord record;
  for (const uint16_t ordinal : matches) {
    TbrStore::Entry entry;
    if (!index.readRecord(ordinal, record) || !index.readPath(record, entry.path)) continue;
    if (std::any_of(entries.begin(), entries.end(), [&](const auto& e) { return e.path == entry.path; })) {
      result.listed++;
      continue;
    }
    if (BookFinished::isFinished(entry.path)) {
      result.finished++;
      continue;
    }
    if (entries.size() >= TbrStore::MAX_ENTRIES) {
      result.listFull = true;
      break;
    }
    index.readDisplayText(record, entry.title, entry.author);
    entries.push_back(std::move(entry));
    result.added++;
  }
  index.close();
  return result.added == 0 || TbrStore::save(entries);
}
