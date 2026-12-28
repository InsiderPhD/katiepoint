#include "HardcoverQuoteStore.h"

#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "HardcoverBookStore.h"

namespace {

constexpr char EXTENSION[] = "quotes";
constexpr size_t PATH_SIZE = 72;

// Created with the other globals, before any task that could race for it.
const SemaphoreHandle_t storeMutex = xSemaphoreCreateMutex();

struct StoreLock {
  StoreLock() { xSemaphoreTake(storeMutex, portMAX_DELAY); }
  ~StoreLock() { xSemaphoreGive(storeMutex); }
};

// The list and its file image, about 1.8 KB: too much for a task stack, and
// freed again before the call returns.
struct Workspace {
  HardcoverQuoteLog log;
  uint8_t bytes[HardcoverQuoteLog::MAX_FILE_SIZE];
};

// Null when out of memory or when an existing file could not be read (writing a
// fresh list over it would forget what was sent). No file yet is an empty list,
// and so is one that does not parse: there is nothing left in it to keep.
std::unique_ptr<Workspace> openList(const char* path) {
  auto work = makeUniqueNoThrow<Workspace>();
  if (!work) {
    LOG_ERR("HCQ", "Out of memory for the quote list (%u bytes)", static_cast<unsigned>(sizeof(Workspace)));
    return nullptr;
  }
  if (!Storage.exists(path)) return work;
  HalFile file;
  if (!Storage.openFileForRead("HCQ", path, file)) return nullptr;
  const int got = file.read(work->bytes, sizeof(work->bytes));
  if (got < 0) {
    LOG_ERR("HCQ", "Failed to read %s", path);
    return nullptr;
  }
  if (!work->log.parse(work->bytes, static_cast<size_t>(got))) {
    LOG_ERR("HCQ", "Ignoring damaged quote list: %s", path);
  }
  return work;
}

// Written over the old contents rather than after truncating them, so losing
// power leaves the old list or the new one, not an empty file.
bool save(const char* path, Workspace& work) {
  Storage.mkdir("/.crosspoint");
  const size_t size = work.log.serialize(work.bytes);
  HalFile file = Storage.open(path, O_RDWR | O_CREAT);
  if (!file || file.write(work.bytes, size) != size || (file.size() > size && !file.truncate(size))) {
    LOG_ERR("HCQ", "Failed to write %s", path);
    return false;
  }
  file.flush();
  return true;
}

// One read-change-write. `change` returns false when it left the list as it was.
bool update(const char* epubPath, const uint32_t hash, bool (HardcoverQuoteLog::*change)(uint32_t)) {
  char path[PATH_SIZE];
  HardcoverBookStore::buildSidecarPath(epubPath, EXTENSION, path, sizeof(path));
  const StoreLock lock;
  const auto work = openList(path);
  if (!work) return false;
  return !((work->log).*change)(hash) || save(path, *work);
}

// Null when the book has no list, which is the usual case and costs one lookup.
std::unique_ptr<Workspace> openExisting(const char* epubPath) {
  char path[PATH_SIZE];
  HardcoverBookStore::buildSidecarPath(epubPath, EXTENSION, path, sizeof(path));
  const StoreLock lock;
  return Storage.exists(path) ? openList(path) : nullptr;
}

}  // namespace

bool HardcoverQuoteStore::queue(const char* epubPath, const uint32_t* hashes, const size_t count) {
  char path[PATH_SIZE];
  HardcoverBookStore::buildSidecarPath(epubPath, EXTENSION, path, sizeof(path));
  const StoreLock lock;
  const auto work = openList(path);
  if (!work) return false;
  bool changed = false;
  for (size_t i = 0; i < count; i++) changed |= work->log.queue(hashes[i]);
  return !changed || save(path, *work);
}

bool HardcoverQuoteStore::hasPending(const char* epubPath) {
  const auto work = openExisting(epubPath);
  return work && work->log.hasPending();
}

size_t HardcoverQuoteStore::pending(const char* epubPath, uint32_t* out, const size_t max) {
  const auto work = openExisting(epubPath);
  return work ? work->log.pending(out, max) : 0;
}

HardcoverQuoteLog::Counts HardcoverQuoteStore::counts(const char* epubPath) {
  const auto work = openExisting(epubPath);
  return work ? work->log.counts() : HardcoverQuoteLog::Counts{};
}

bool HardcoverQuoteStore::markSent(const char* epubPath, const uint32_t hash) {
  return update(epubPath, hash, &HardcoverQuoteLog::markSent);
}

bool HardcoverQuoteStore::putBack(const char* epubPath, const uint32_t hash) {
  return update(epubPath, hash, &HardcoverQuoteLog::putBack);
}

bool HardcoverQuoteStore::recordRefusal(const char* epubPath, const uint32_t hash) {
  return update(epubPath, hash, &HardcoverQuoteLog::recordRefusal);
}

bool HardcoverQuoteStore::remove(const char* epubPath, const uint32_t hash) {
  return update(epubPath, hash, &HardcoverQuoteLog::remove);
}

bool HardcoverQuoteStore::forgetSent(const char* epubPath) {
  char path[PATH_SIZE];
  HardcoverBookStore::buildSidecarPath(epubPath, EXTENSION, path, sizeof(path));
  const StoreLock lock;
  if (!Storage.exists(path)) return true;
  const auto work = openList(path);
  if (!work) return false;
  return !work->log.forgetSent() || save(path, *work);
}

bool HardcoverQuoteStore::movePath(const char* oldEpubPath, const char* newEpubPath) {
  char oldPath[PATH_SIZE];
  char newPath[PATH_SIZE];
  HardcoverBookStore::buildSidecarPath(oldEpubPath, EXTENSION, oldPath, sizeof(oldPath));
  HardcoverBookStore::buildSidecarPath(newEpubPath, EXTENSION, newPath, sizeof(newPath));
  const StoreLock lock;
  // As the .json sidecar: whatever is at the new key belonged to a book that is gone.
  if (Storage.exists(newPath)) Storage.remove(newPath);
  if (!Storage.exists(oldPath)) return true;
  if (!Storage.rename(oldPath, newPath)) {
    LOG_ERR("HCQ", "Failed to move %s -> %s", oldPath, newPath);
    return false;
  }
  return true;
}
