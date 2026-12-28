#include "BookmarkedBooks.h"

#include <FsHelpers.h>
#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_task_wdt.h>

#include <algorithm>
#include <memory>
#include <string_view>

#include "ReadingStatsStore.h"
#include "RecentBooksStore.h"
#include "util/BookmarkCounter.h"
#include "util/BookmarkUtil.h"

namespace BookmarkedBooks {
namespace {

constexpr size_t MAX_BOOKS = 200;
constexpr size_t READ_BLOCK = 512;
constexpr size_t NAME_SIZE = 256;  // longest FAT name and its terminator
constexpr std::string_view FILE_SUFFIX = ".json";

// A bookmark file whose book has not been found yet.
struct File {
  std::string name;
  uint16_t count;
};

uint16_t countIn(FsFile& file, char* buffer) {
  BookmarkCounter counter;
  int n;
  while ((n = file.read(buffer, READ_BLOCK)) > 0) counter.feed({buffer, static_cast<size_t>(n)});
  return counter.count();
}

// Heap: READ_BLOCK bytes for the length of a scan, too large for the stack.
std::unique_ptr<char[]> makeBuffer(const size_t size) {
  auto buffer = makeUniqueNoThrow<char[]>(size);
  if (!buffer) LOG_ERR("BKM", "OOM: bookmark scan buffer");
  return buffer;
}

std::string stemOf(const std::string& path) {
  const size_t slash = path.rfind('/');
  const size_t start = slash == std::string::npos ? 0 : slash + 1;
  return path.substr(start, path.rfind('.') - start);
}

std::vector<File> scanFiles() {
  std::vector<File> files;
  std::string dirPath = BookmarkUtil::getBookmarksDir();
  dirPath.pop_back();  // the trailing slash
  if (!Storage.exists(dirPath.c_str())) return files;
  FsFile dir = Storage.open(dirPath.c_str());
  if (!dir || !dir.isDirectory()) return files;
  const auto buffer = makeBuffer(std::max(READ_BLOCK, NAME_SIZE));
  if (!buffer) return files;

  files.reserve(16);  // typical card
  for (FsFile file = dir.openNextFile(); file && files.size() < MAX_BOOKS; file = dir.openNextFile()) {
    esp_task_wdt_reset();
    if (file.isDirectory()) continue;
    file.getName(buffer.get(), NAME_SIZE);
    std::string name = buffer.get();
    // Skips the .bfdeleted journals beside the bookmark files.
    if (name.size() <= FILE_SUFFIX.size() || !std::string_view(name).ends_with(FILE_SUFFIX)) continue;
    const uint16_t count = countIn(file, buffer.get());
    if (count > 0) files.push_back({std::move(name), count});  // deleting the last bookmark leaves an empty list
  }
  return files;
}

// Moves the file of this book, if it is still waiting, over to `out`.
void claim(std::vector<File>& files, std::vector<Book>& out, const std::string& path, const std::string& title,
           const std::string& author) {
  if (files.empty() || !FsHelpers::hasEpubExtension(path)) return;  // only EPUBs have bookmarks
  const std::string filePath = BookmarkUtil::getBookmarkPath(path);
  const std::string_view name = std::string_view(filePath).substr(filePath.rfind('/') + 1);
  const auto it = std::find_if(files.begin(), files.end(), [&](const File& f) { return f.name == name; });
  if (it == files.end() || !Storage.exists(path.c_str())) return;
  out.push_back({path, title.empty() ? stemOf(path) : title, author, it->count});
  files.erase(it);
}

void claimFromLibrary(std::vector<File>& files, std::vector<Book>& out) {
  library::LibraryIndexFile index;
  if (!index.open(library::libraryIndexPath())) return;
  library::ClixRecord record;
  std::string text;
  std::string title;
  std::string author;
  for (uint16_t i = 0; i < index.bookCount() && !files.empty(); i++) {
    if ((i & 0x0Fu) == 0) esp_task_wdt_reset();
    if (!index.readRecord(i, record) || !index.readName(record, text)) continue;
    // Rebuilding a path walks the index's folders, so only for a file name that can match.
    const std::string ending = stemOf(text) + std::string(FILE_SUFFIX);
    if (std::none_of(files.begin(), files.end(),
                     [&](const File& f) { return std::string_view(f.name).ends_with(ending); })) {
      continue;
    }
    if (!index.readPath(record, text)) continue;
    if (!index.readDisplayText(record, title, author)) {
      title.clear();
      author.clear();
    }
    claim(files, out, text, title, author);
  }
}

}  // namespace

void load(std::vector<Book>& out, void (*beforeSlowPass)(void* context), void* context) {
  out.clear();
  std::vector<File> files = scanFiles();
  out.reserve(files.size());

  READING_STATS.ensureLoaded();
  for (const ReadingBookStats& book : READING_STATS.getBooks()) claim(files, out, book.path, book.title, book.author);
  for (const RecentBook& book : RECENT_BOOKS.getBooks()) claim(files, out, book.path, book.title, book.author);
  if (!files.empty()) {
    if (beforeSlowPass) beforeSlowPass(context);
    claimFromLibrary(files, out);
  }
  if (!files.empty()) LOG_DBG("BKM", "%u bookmark files without a book", static_cast<unsigned>(files.size()));

  std::sort(out.begin(), out.end(), [](const Book& a, const Book& b) { return a.title < b.title; });
}

uint16_t countFor(const std::string& bookPath) {
  const std::string path = BookmarkUtil::getBookmarkPath(bookPath);
  if (!Storage.exists(path.c_str())) return 0;
  FsFile file;
  const auto buffer = makeBuffer(READ_BLOCK);
  if (!buffer || !Storage.openFileForRead("BKM", path, file)) return 0;
  const uint16_t count = countIn(file, buffer.get());
  file.close();
  return count;
}

}  // namespace BookmarkedBooks
