#include "NextInSeries.h"

#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <LibraryText.h>
#include <Logging.h>
#include <Memory.h>

#include <cstdio>
#include <cstring>

#include "BookFinished.h"

namespace NextInSeries {
namespace {

constexpr uint16_t NOT_FOUND = UINT16_MAX;
// Rows looked at after the book: far more than any series has left, and a bound on the SD reads
// when hundreds of books share one tag.
constexpr uint16_t MAX_ROWS = 64;

struct HashSearch {
  uint64_t wanted;
  uint16_t ordinal;
};

uint16_t ordinalOf(library::LibraryIndexFile& index, const std::string& path) {
  HashSearch search{library::clixPathHash(path.data(), path.size()), NOT_FOUND};
  index.forEachPathHash(
      [](void* context, const uint16_t ordinal, const uint64_t hash) {
        auto& s = *static_cast<HashSearch*>(context);
        if (hash != s.wanted) return true;
        s.ordinal = ordinal;
        return false;
      },
      &search);
  return search.ordinal;
}

// The folded series name (as the index sorts by) and the number; false when either is missing.
bool readPlace(library::LibraryIndexFile& index, const library::ClixRecord& record, std::string& series,
               uint32_t& position) {
  std::string name;
  if (!index.readSeries(record, name) || name.empty()) return false;
  series = library::fold(name);
  return index.readSeriesPosition(record, position) && position != library::CLIX_UNKNOWN_SERIES_POSITION;
}

// "2" or "1.5" from the index's sortable encoding of the float.
std::string numberText(const uint32_t position) {
  if (position == library::CLIX_UNKNOWN_SERIES_POSITION) return {};
  const uint32_t bits = (position & 0x80000000u) ? (position ^ 0x80000000u) : ~position;
  float value;
  memcpy(&value, &bits, sizeof(value));
  char text[16];
  snprintf(text, sizeof(text), "%g", static_cast<double>(value));
  return text;
}

}  // namespace

bool find(const std::string& bookPath, Book& out) {
  library::LibraryIndexFile index;
  if (!index.open(library::libraryIndexPath())) return false;

  const uint16_t self = ordinalOf(index, bookPath);
  library::ClixRecord record;
  std::string series;
  uint32_t position = 0;
  if (self == NOT_FOUND || !index.readRecord(self, record) || !readPlace(index, record, series, position)) return false;

  // Heap: 2 bytes per book on the card for the length of this call (4 KB for 2,000 books). The
  // count is the card's, so no fixed array; reading row by row instead would cost one SD read
  // per row to find this book's.
  const uint16_t count = index.bookCount();
  auto order = makeUniqueNoThrow<uint16_t[]>(count);
  if (!order) {
    LOG_ERR("NEXT", "OOM: %u series rows", static_cast<unsigned>(count));
    return false;
  }
  if (!index.readOrder(library::SortOrder::SeriesAsc, order.get())) return false;
  uint32_t row = 0;
  while (row < count && order[row] != self) row++;

  bool found = false;
  std::string otherSeries;
  const uint32_t end = std::min<uint32_t>(count, row + 1 + MAX_ROWS);
  for (uint32_t r = row + 1; r < end; r++) {
    uint32_t otherPosition = 0;
    if (!index.readRecord(order[r], record) || !readPlace(index, record, otherSeries, otherPosition)) break;
    if (otherSeries != series) break;
    if (otherPosition <= position) continue;  // another copy of this book

    Book candidate;
    std::string author;
    if (!index.readPath(record, candidate.path) || !Storage.exists(candidate.path.c_str())) continue;
    const bool finished = BookFinished::isFinished(candidate.path);
    if (finished && found) continue;
    if (!index.readDisplayText(record, candidate.title, author) || candidate.title.empty()) {
      index.readName(record, candidate.title);
    }
    candidate.number = numberText(otherPosition);
    out = std::move(candidate);
    found = true;
    if (!finished) break;
  }
  return found;
}

bool details(const std::string& bookPath, Details& out) {
  library::LibraryIndexFile index;
  if (!index.open(library::libraryIndexPath())) return false;
  const uint16_t ordinal = ordinalOf(index, bookPath);
  library::ClixRecord record;
  if (ordinal == NOT_FOUND || !index.readRecord(ordinal, record)) return false;
  if (!index.readDisplayText(record, out.title, out.author)) out.title.clear();
  uint32_t position = library::CLIX_UNKNOWN_SERIES_POSITION;
  if (index.readSeries(record, out.series) && !out.series.empty() && index.readSeriesPosition(record, position)) {
    out.number = numberText(position);
  }
  return true;
}

}  // namespace NextInSeries
