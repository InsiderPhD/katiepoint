#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// Counts the bookmarks in a bookmark file (`{"bookmarks":[{"xpath":"...",...},...]}`) from its raw
// bytes, block by block, so a list of books never parses their JSON. Every entry has one "xpath"
// key, and a quote inside a JSON string is escaped, so the key cannot appear in a page summary.
// Host-tested (test/run_bookmark_counter_test.sh).
class BookmarkCounter {
 public:
  void feed(const std::string_view block) {
    for (const char c : block) {
      if (c == KEY[matched]) {
        if (++matched < KEY.size()) continue;
        found++;
        matched = 0;
      } else {
        // Only the quotes can start the key again.
        matched = c == KEY[0] ? 1 : 0;
      }
    }
  }
  uint16_t count() const { return found; }

 private:
  static constexpr std::string_view KEY = "\"xpath\":";
  size_t matched = 0;
  uint16_t found = 0;
};
