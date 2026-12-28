// The To Be Read page and its data: the list, and every book on the card to pick from.
// See TbrStore.h and docs/webserver-endpoints.md.
#include <ArduinoJson.h>
#include <FsHelpers.h>
#include <JsonText.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_task_wdt.h>

#include <algorithm>
#include <string>
#include <vector>

#include "CrossPointWebServer.h"
#include "ReadingStatsStore.h"
#include "TbrStore.h"
#include "activities/home/LibraryScan.h"
#include "html/TbrPageHtml.generated.h"
#include "util/BookFinished.h"

namespace {

// Streams the elements of a JSON array one book at a time.
class BookArray {
 public:
  explicit BookArray(WebServer& server) : server(server) {}

  void add(const std::string& path, const std::string& title, const std::string& author, const bool finished = false) {
    doc.clear();
    doc["path"] = path;
    doc["title"] = title;
    doc["author"] = author;
    if (finished) doc["finished"] = true;
    if (count > 0) server.sendContent(",");
    JsonText::write(doc, out);
    server.sendContent(out);
    if ((++count & 0x0Fu) == 0) esp_task_wdt_reset();
  }

  unsigned size() const { return count; }

 private:
  WebServer& server;
  JsonDocument doc;
  String out;
  unsigned count = 0;
};

std::string fileStem(const std::string& path) {
  const size_t start = path.rfind('/') + 1;  // npos + 1 is 0
  return path.substr(start, path.rfind('.') - start);
}

bool isBookPath(const std::string& path) {
  return !path.empty() && path[0] == '/' &&
         (FsHelpers::hasEpubExtension(path) || FsHelpers::hasXtcExtension(path) || FsHelpers::hasTxtExtension(path));
}

}  // namespace

void CrossPointWebServer::handleTbrPage() const {
  server->sendHeader("Content-Encoding", "gzip");
  server->send_P(200, "text/html", TbrPageHtml, sizeof(TbrPageHtml));
}

// GET /api/tbr -> {"max":50,"books":[{"path","title","author"},...]} in reading order
void CrossPointWebServer::handleGetTbr() const {
  READING_STATS.ensureLoaded();  // which books are finished
  std::vector<TbrStore::Entry> entries;
  if (!TbrStore::load(entries)) {
    server->send(500, "application/json", "{\"error\":\"could not read the list\"}");
    return;
  }
  char head[32];
  snprintf(head, sizeof(head), "{\"max\":%u,\"books\":[", static_cast<unsigned>(TbrStore::MAX_ENTRIES));
  server->setContentLength(CONTENT_LENGTH_UNKNOWN);
  server->send(200, "application/json", head);
  BookArray books(*server);
  for (const TbrStore::Entry& entry : entries) books.add(entry.path, entry.title, entry.author);
  server->sendContent("]}");
  server->sendContent("", 0);
}

// POST /api/tbr {"paths":["/a.epub",...]} -> the list as GET returns it. The whole list, in order.
void CrossPointWebServer::handlePostTbr() const {
  JsonDocument doc;
  if (JsonText::parse(doc, server->arg("plain")) || !doc["paths"].is<JsonArrayConst>()) {
    server->send(400, "application/json", "{\"error\":\"paths expected\"}");
    return;
  }
  const JsonArrayConst wanted = doc["paths"];
  if (wanted.size() > TbrStore::MAX_ENTRIES) {
    server->send(400, "application/json", "{\"error\":\"the list is full\"}");
    return;
  }
  std::vector<std::string> paths;
  paths.reserve(wanted.size());
  for (const JsonVariantConst item : wanted) {
    std::string path = item | "";
    if (isBookPath(path)) paths.push_back(std::move(path));
  }
  READING_STATS.ensureLoaded();
  if (!TbrStore::setPaths(paths)) {
    server->send(500, "application/json", "{\"error\":\"could not write to the SD card\"}");
    return;
  }
  LOG_DBG("WEB", "Reading list saved: %u books", static_cast<unsigned>(paths.size()));
  handleGetTbr();
}

// GET /api/tbr/library -> [{"path","title","author","finished"?},...] every EPUB and XTC on the
// card. Titles come from the Library index; a book copied over since it was built has its file
// name until the Library is next opened.
void CrossPointWebServer::handleTbrLibrary() const {
  READING_STATS.ensureLoaded();
  // Heap: the card's paths, as /api/bookfusion/local-books holds them, freed on return. The index
  // can list files that are gone, so what is on the card decides.
  std::vector<std::string> paths;
  LibraryScan::enumerateBooks(paths);
  std::sort(paths.begin(), paths.end());
  std::vector<bool> sent(paths.size());

  server->setContentLength(CONTENT_LENGTH_UNKNOWN);
  server->send(200, "application/json", "[");
  BookArray books(*server);

  library::LibraryIndexFile index;
  if (index.open(library::libraryIndexPath())) {
    // 512 bytes, over the stack budget: turns each path read into a short folder walk.
    auto offsets = makeUniqueNoThrow<uint32_t[]>(library::LibraryIndexFile::FOLDER_CHECKPOINT_COUNT);
    uint16_t stride = 0;
    const bool haveOffsets = offsets && index.buildFolderCheckpoints(offsets.get(), stride);
    library::ClixRecord record;
    std::string path;
    std::string title;
    std::string author;
    for (uint16_t i = 0; i < index.bookCount(); i++) {
      if (!index.readRecord(i, record) ||
          !(haveOffsets ? index.readPath(record, path, offsets.get(), stride) : index.readPath(record, path))) {
        continue;
      }
      const auto it = std::lower_bound(paths.begin(), paths.end(), path);
      if (it == paths.end() || *it != path || !index.readDisplayText(record, title, author)) continue;
      sent[it - paths.begin()] = true;
      books.add(path, title, author, BookFinished::isFinished(path));
    }
  }
  for (size_t i = 0; i < paths.size(); i++) {
    if (!sent[i]) books.add(paths[i], fileStem(paths[i]), "", BookFinished::isFinished(paths[i]));
  }
  server->sendContent("]");
  server->sendContent("", 0);
  LOG_DBG("WEB", "Listed %u books for the reading list", books.size());
}
