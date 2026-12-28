#pragma once

#include <Arduino.h>
#include <fcntl.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <string>

// An SD card in memory.
inline std::map<std::string, std::string> fakeCard;
inline bool fakeCardReadOnly = false;

class HalFile {
 public:
  HalFile() = default;
  explicit HalFile(std::string* data) : data(data) {}
  explicit operator bool() const { return data != nullptr; }
  int read(void* out, const size_t n) {
    const size_t got = std::min(n, data->size() - position);
    memcpy(out, data->data() + position, got);
    position += got;
    return static_cast<int>(got);
  }
  size_t write(const void* in, const size_t n) {
    if (fakeCardReadOnly) return 0;
    if (data->size() < position + n) data->resize(position + n);
    memcpy(data->data() + position, in, n);
    position += n;
    return n;
  }
  size_t size() const { return data->size(); }
  bool truncate(const size_t n) {
    data->resize(n);
    return true;
  }
  void flush() {}

 private:
  std::string* data = nullptr;
  size_t position = 0;
};

struct FakeStorage {
  bool exists(const char* path) const { return fakeCard.count(path) != 0; }
  bool mkdir(const char*) const { return true; }
  bool remove(const char* path) const { return fakeCard.erase(path) != 0; }
  bool rename(const char* from, const char* to) const {
    fakeCard[to] = fakeCard[from];
    return fakeCard.erase(from) != 0;
  }
  String readFile(const char* path) const { return exists(path) ? String(fakeCard[path].c_str()) : String(); }
  bool writeFile(const char* path, const String& text) const {
    if (fakeCardReadOnly) return false;
    fakeCard[path] = text.value;
    return true;
  }
  HalFile open(const char* path, const int flags) const {
    if (!exists(path) && (!(flags & O_CREAT) || fakeCardReadOnly)) return HalFile();
    return HalFile(&fakeCard[path]);
  }
  bool openFileForRead(const char*, const char* path, HalFile& file) const {
    file = open(path, O_RDONLY);
    return static_cast<bool>(file);
  }
};
inline FakeStorage Storage;
