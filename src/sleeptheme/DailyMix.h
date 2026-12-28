#pragma once

#include <cstddef>
#include <cstdint>

// Which days of a daily rotation show a saved vocabulary word, and which line of
// the plugin's own list the other days show. Pure arithmetic on the local day
// number, so the same day always gives the same answer and nothing is stored
// (host test: test/run_daily_mix_test.sh).
namespace DailyMix {

// every = 2: every second day shows a saved word; 1: every day; 0: never.
constexpr bool isVocabularyDay(const uint32_t day, const uint32_t every) {
  return every > 0 && day % every == every - 1;
}

// The list line for a day, count > 0. Counts only the list's own days, so a mix
// walks the whole list: day % count with every = 2 and an even count would show
// half of it and never the rest. A vocabulary day that found no word to show
// takes a line half the list away, so it does not repeat a neighbouring day's.
constexpr uint32_t listLine(const uint32_t day, const uint32_t every, const uint32_t count) {
  if (every == 0) return day % count;
  if (isVocabularyDay(day, every)) return (day / every + count / 2) % count;
  return (day - day / every) % count;
}

// The saved word with the highest score is the day's word. Unlike day % count,
// saving or deleting another word leaves today's word alone, unless the new
// one happens to score higher.
constexpr uint32_t score(const char* word, const size_t len, const uint32_t day) {
  uint32_t h = 2166136261u;  // FNV-1a over the word
  for (size_t i = 0; i < len; i++) h = (h ^ static_cast<uint8_t>(word[i])) * 16777619u;
  h ^= day * 2654435761u;
  // Murmur3's finalizer: one day's difference has to reshuffle every score.
  h = (h ^ (h >> 16)) * 0x85ebca6bu;
  h = (h ^ (h >> 13)) * 0xc2b2ae35u;
  return h ^ (h >> 16);
}

}  // namespace DailyMix
