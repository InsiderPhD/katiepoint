// Host tests for DailyMix: which days show a saved word, and which list line the rest show.
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "sleeptheme/DailyMix.h"

static int failed = 0;
#define CHECK(cond)                                                      \
  do {                                                                   \
    if (!(cond)) {                                                       \
      fprintf(stderr, "  FAIL: %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      failed++;                                                          \
    }                                                                    \
  } while (0)

static uint32_t pick(const std::vector<std::string>& words, uint32_t day) {
  uint32_t best = 0;
  for (uint32_t i = 1; i < words.size(); i++) {
    if (DailyMix::score(words[i].data(), words[i].size(), day) >
        DailyMix::score(words[best].data(), words[best].size(), day)) {
      best = i;
    }
  }
  return best;
}

int main() {
  // Off: the plain rotation, unchanged.
  for (uint32_t day = 20000; day < 20800; day++) {
    CHECK(!DailyMix::isVocabularyDay(day, 0));
    CHECK(DailyMix::listLine(day, 0, 366) == day % 366);
  }
  // Every second day: strictly alternating, and the list days cover the whole
  // list in order (day % 366 would only ever reach the even lines).
  std::set<uint32_t> seen;
  for (uint32_t day = 20000; day < 20000 + 732; day++) {
    CHECK(DailyMix::isVocabularyDay(day, 2) != DailyMix::isVocabularyDay(day + 1, 2));
    if (!DailyMix::isVocabularyDay(day, 2)) seen.insert(DailyMix::listLine(day, 2, 366));
  }
  CHECK(seen.size() == 366);
  // With nothing saved, the fallback never repeats the days around it.
  for (uint32_t every = 1; every <= 7; every++) {
    int repeats = 0;
    for (uint32_t day = 20000; day < 21000; day++) {
      CHECK(DailyMix::listLine(day, every, 366) < 366);
      repeats += DailyMix::listLine(day, every, 366) == DailyMix::listLine(day + 1, every, 366);
    }
    CHECK(repeats <= 2);
  }
  CHECK(DailyMix::listLine(20001, 2, 1) == 0);

  // Every saved word gets its turn, about equally often.
  std::vector<std::string> words;
  for (int i = 0; i < 20; i++) words.push_back("word" + std::to_string(i));
  std::vector<int> turns(words.size());
  for (uint32_t day = 20000; day < 24000; day++) turns[pick(words, day)]++;
  for (const int n : turns) CHECK(n > 130 && n < 270);  // 200 expected
  // Saving a word changes the day's pick only when the new word wins it.
  std::vector<std::string> more = words;
  more.push_back("newcomer");
  for (uint32_t day = 20000; day < 20500; day++) {
    const uint32_t now = pick(more, day);
    CHECK(now == 20 || now == pick(words, day));
  }

  printf(failed ? "%d checks failed\n" : "DailyMix: all checks passed\n", failed);
  return failed != 0;
}
