#include "TbrStore.h"

#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>

#include "util/BookFinished.h"
#include "util/NextInSeries.h"

namespace TbrStore {
namespace {

constexpr char PATH[] = "/.crosspoint/tbr.tsv";
constexpr char TEMP_PATH[] = "/.crosspoint/tbr.tsv.tmp";
constexpr size_t MAX_FILE_BYTES = 32 * 1024;

// Takes the text up to the next tab off the front of `line`.
std::string takeField(const std::string& line, size_t& pos) {
  const size_t tab = std::min(line.find('\t', pos), line.size());
  std::string field = line.substr(pos, tab - pos);
  pos = std::min(tab + 1, line.size());
  return field;
}

// Tabs and line breaks separate fields and books, so they cannot stay in a title.
std::string cleanField(std::string text) {
  for (char& c : text) {
    if (c == '\t' || c == '\r' || c == '\n') c = ' ';
  }
  return text;
}

// False only when the file is there and cannot be read: a caller must not save over it then.
bool read(std::vector<Entry>& out) {
  out.clear();
  // A power cut between the remove and the rename in save() leaves only the new file.
  const char* path = Storage.exists(PATH) ? PATH : TEMP_PATH;
  if (!Storage.exists(path)) return true;
  FsFile probe;
  if (!Storage.openFileForRead("TBR", path, probe)) return false;
  const size_t size = probe.size();
  probe.close();
  if (size == 0) return true;
  std::string text;
  if (!Storage.readFileToString("TBR", path, MAX_FILE_BYTES, text)) return false;

  out.reserve(std::min<size_t>(MAX_ENTRIES, std::count(text.begin(), text.end(), '\n') + 1));
  for (size_t start = 0; start < text.size() && out.size() < MAX_ENTRIES;) {
    const size_t end = std::min(text.find('\n', start), text.size());
    const std::string line = text.substr(start, end - start);
    start = end + 1;
    size_t pos = 0;
    Entry entry;
    entry.path = takeField(line, pos);
    entry.title = takeField(line, pos);
    entry.author = takeField(line, pos);
    entry.reread = takeField(line, pos) == "1";
    if (!entry.path.empty()) out.push_back(std::move(entry));
  }
  return true;
}

auto find(std::vector<Entry>& entries, const std::string& path) {
  return std::find_if(entries.begin(), entries.end(), [&](const Entry& e) { return e.path == path; });
}

// A book new to the list. The titles given are used when the Library does not know the file.
Entry newEntry(const std::string& path, const std::string& title, const std::string& author) {
  NextInSeries::Details own;
  if (!NextInSeries::details(path, own) || own.title.empty()) {
    own.title = title;
    own.author = author;
  }
  return {path, std::move(own.title), std::move(own.author), BookFinished::isFinished(path)};
}

bool isCurrent(const Entry& entry) {
  return Storage.exists(entry.path.c_str()) && (entry.reread || !BookFinished::isFinished(entry.path));
}

}  // namespace

bool save(const std::vector<Entry>& entries) {
  Storage.ensureDirectoryExists("/.crosspoint");
  FsFile file;
  if (!Storage.openFileForWrite("TBR", TEMP_PATH, file)) return false;
  bool ok = true;
  for (const Entry& e : entries) {
    const std::string line =
        e.path + '\t' + cleanField(e.title) + '\t' + cleanField(e.author) + '\t' + (e.reread ? "1" : "0") + '\n';
    ok = ok && file.write(line.data(), line.size()) == line.size();
  }
  file.flush();
  file.close();
  if (!ok) {
    LOG_ERR("TBR", "Write failed");
    Storage.remove(TEMP_PATH);
    return false;
  }
  if (Storage.exists(PATH)) Storage.remove(PATH);
  if (!Storage.rename(TEMP_PATH, PATH)) {
    LOG_ERR("TBR", "Rename of %s failed", TEMP_PATH);
    return false;
  }
  return true;
}

State stateOf(const std::string& path) {
  std::vector<Entry> entries;
  read(entries);
  if (find(entries, path) != entries.end()) return State::Listed;
  return entries.size() >= MAX_ENTRIES ? State::Full : State::NotListed;
}

bool toggle(const std::string& path, const std::string& title, const std::string& author) {
  std::vector<Entry> entries;
  if (!read(entries)) return false;
  if (const auto it = find(entries, path); it != entries.end()) {
    entries.erase(it);
  } else {
    if (entries.size() >= MAX_ENTRIES) return false;
    entries.push_back(newEntry(path, title, author));
  }
  return save(entries);
}

AddResult add(const std::string& path, const std::string& title, const std::string& author) {
  std::vector<Entry> entries;
  if (!read(entries)) return AddResult::Failed;
  if (find(entries, path) != entries.end()) return AddResult::Listed;
  if (BookFinished::isFinished(path)) return AddResult::Finished;
  if (entries.size() >= MAX_ENTRIES) return AddResult::Full;
  entries.push_back(newEntry(path, title, author));
  return save(entries) ? AddResult::Added : AddResult::Failed;
}

bool remove(const std::string& path) {
  std::vector<Entry> entries;
  if (!read(entries)) return false;
  const auto it = find(entries, path);
  if (it == entries.end()) return true;
  entries.erase(it);
  return save(entries);
}

void movePath(const std::string& oldPath, const std::string& newPath) {
  std::vector<Entry> entries;
  if (!read(entries)) return;
  const auto it = find(entries, oldPath);
  if (it == entries.end()) return;
  it->path = newPath;
  save(entries);
}

bool load(std::vector<Entry>& out) {
  if (!read(out)) {
    LOG_ERR("TBR", "Cannot read %s", PATH);
    return false;
  }
  const size_t before = out.size();
  out.erase(std::remove_if(out.begin(), out.end(), [](const Entry& e) { return !isCurrent(e); }), out.end());
  if (out.size() != before) save(out);
  return true;
}

bool setPaths(const std::vector<std::string>& paths) {
  std::vector<Entry> old;
  if (!read(old)) return false;
  std::vector<Entry> entries;
  entries.reserve(std::min(paths.size(), MAX_ENTRIES));
  for (const std::string& path : paths) {
    if (entries.size() >= MAX_ENTRIES) break;
    if (!Storage.exists(path.c_str()) || find(entries, path) != entries.end()) continue;
    if (const auto it = find(old, path); it != old.end()) {
      entries.push_back(*it);
    } else {
      const size_t slash = path.rfind('/');
      const size_t start = slash == std::string::npos ? 0 : slash + 1;
      entries.push_back(newEntry(path, path.substr(start, path.rfind('.') - start), ""));
    }
  }
  return save(entries);
}

std::vector<std::string> paths() {
  std::vector<Entry> entries;
  read(entries);
  std::vector<std::string> out;
  out.reserve(entries.size());
  for (Entry& e : entries) {
    if (e.reread || !BookFinished::isFinished(e.path)) out.push_back(std::move(e.path));
  }
  return out;
}

std::vector<Entry> upNext(const std::string& currentPath, const size_t limit) {
  std::vector<Entry> entries;
  read(entries);
  std::vector<Entry> out;
  out.reserve(std::min(limit, entries.size()));
  for (Entry& e : entries) {
    if (out.size() >= limit) break;
    if (e.path != currentPath && isCurrent(e)) out.push_back(std::move(e));
  }
  return out;
}

}  // namespace TbrStore
