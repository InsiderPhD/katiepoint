// Host test for src/util/BookmarkCounter.h (bookmarks in a file, without parsing it).
#include <cstdio>
#include <string>

#include "src/util/BookmarkCounter.h"

static int failures = 0;
#define CHECK(cond)                                              \
  do {                                                           \
    if (!(cond)) {                                               \
      std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                \
    }                                                            \
  } while (0)

static int count(const std::string& json, const size_t block) {
  BookmarkCounter counter;
  for (size_t i = 0; i < json.size(); i += block) counter.feed(std::string_view(json).substr(i, block));
  return counter.count();
}

int main() {
  const std::string two =
      R"({"bookmarks":[{"xpath":"/body/DocFragment[3]/body/p[4]/text().0","percentage":0.12,"summary":"One"},)"
      R"({"xpath":"","percentage":0.5,"summary":"He wrote \"xpath\": twice","name":"xpath"}]})";
  // Every block size, so the key is split at each of its bytes.
  for (size_t block = 1; block <= two.size(); block++) CHECK(count(two, block) == 2);
  CHECK(count(R"({"bookmarks":[]})", 512) == 0);
  CHECK(count("", 512) == 0);
  CHECK(count(R"({"bookmarks": [ {"percentage": 0.1, "xpath": "a"} ]})", 7) == 1);
  CHECK(count(R"(""xpath":)", 512) == 1);

  if (failures == 0) std::printf("BookmarkCounter: all tests passed\n");
  return failures == 0 ? 0 : 1;
}
