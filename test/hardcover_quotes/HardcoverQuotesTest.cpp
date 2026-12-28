// Host test for the highlights-as-quotes bookkeeping: test/run_hardcover_quotes_test.sh
#include <HardcoverQuoteLog.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace {
int failures = 0;

#define CHECK(cond)                                           \
  do {                                                        \
    if (!(cond)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); \
      failures++;                                             \
    }                                                         \
  } while (0)

using Log = HardcoverQuoteLog;

std::vector<uint32_t> pendingOf(const Log& log, const size_t max = Log::MAX_ENTRIES) {
  std::vector<uint32_t> out(max);
  out.resize(log.pending(out.data(), max));
  return out;
}

void queuesOnceAndInOrder() {
  Log log;
  CHECK(!log.hasPending());
  CHECK(log.queue(10) && log.queue(20) && log.queue(30));
  CHECK(!log.queue(20));
  CHECK((pendingOf(log) == std::vector<uint32_t>{10, 20, 30}));
  CHECK((pendingOf(log, 2) == std::vector<uint32_t>{10, 20}));
}

void sentIsNeverQueuedAgain() {
  Log log;
  log.queue(10);
  CHECK(log.markSent(10) && log.isSent(10) && !log.hasPending());
  CHECK(!log.queue(10) && !log.hasPending());
  CHECK(!log.markSent(99));
}

void putBackAndRefusals() {
  Log log;
  log.queue(10);
  log.markSent(10);
  CHECK(log.putBack(10) && log.hasPending());
  for (int i = 1; i <= Log::MAX_REFUSALS; i++) {
    log.markSent(10);  // as a push does before each request
    log.recordRefusal(10);
    CHECK(log.hasPending() == (i < Log::MAX_REFUSALS));
  }
  CHECK(log.counts().refused == 1);
  // Send Highlights gives it a full set of tries again.
  CHECK(log.queue(10) && log.hasPending());
  log.recordRefusal(10);
  CHECK(log.hasPending());
}

void fullLogForgetsOldestSentOnly() {
  Log log;
  for (uint32_t i = 1; i <= Log::MAX_ENTRIES; i++) CHECK(log.queue(i));
  CHECK(!log.queue(1000));  // everything is still waiting
  log.markSent(5);
  log.markSent(3);
  CHECK(log.queue(1000));
  CHECK(!log.isSent(3) && log.isSent(5));
  CHECK(pendingOf(log).size() == Log::MAX_ENTRIES - 1);
  CHECK(pendingOf(log).back() == 1000);
}

void removeAndForgetSent() {
  Log log;
  log.queue(1);
  log.queue(2);
  log.queue(3);
  CHECK(log.remove(2) && !log.remove(2));
  log.markSent(1);
  CHECK(log.forgetSent() && !log.forgetSent());
  CHECK((pendingOf(log) == std::vector<uint32_t>{3}));
  CHECK(log.queue(1));  // the new Hardcover book does not have it
}

void roundTrip() {
  Log log;
  log.queue(0xDEADBEEF);
  log.queue(2);
  log.queue(3);
  log.markSent(2);
  log.recordRefusal(3);
  std::vector<uint8_t> bytes(Log::MAX_FILE_SIZE, 0xAA);
  const size_t size = log.serialize(bytes.data());
  CHECK(size == Log::HEADER_SIZE + 3 * Log::ENTRY_SIZE);

  Log copy;
  CHECK(copy.parse(bytes.data(), size));
  CHECK((pendingOf(copy) == std::vector<uint32_t>{0xDEADBEEF, 3}));
  CHECK(copy.isSent(2));
  copy.recordRefusal(3);
  copy.recordRefusal(3);
  CHECK(copy.counts().refused == 1);              // the first refusal came through the file
  CHECK(copy.parse(bytes.data(), bytes.size()));  // a leftover tail is harmless

  CHECK(!copy.parse(bytes.data(), size - 1) && !copy.hasPending());
  CHECK(!copy.parse(bytes.data(), 0));
  std::vector<uint8_t> bad = bytes;
  bad[4]++;
  CHECK(!copy.parse(bad.data(), size));
  bad = bytes;
  bad[5] = Log::MAX_ENTRIES + 1;
  CHECK(!copy.parse(bad.data(), bad.size()));
  bad = bytes;
  bad[Log::HEADER_SIZE + 4] = 7;  // unknown state
  CHECK(!copy.parse(bad.data(), size) && !copy.hasPending());

  Log full;
  for (uint32_t i = 1; i <= Log::MAX_ENTRIES; i++) full.queue(i);
  CHECK(full.serialize(bytes.data()) == Log::MAX_FILE_SIZE);
  CHECK(copy.parse(bytes.data(), Log::MAX_FILE_SIZE) && pendingOf(copy).size() == Log::MAX_ENTRIES);
}

std::string prepared(std::string text, const size_t max = 512) {
  prepareHardcoverQuoteText(text, max);
  return text;
}

void quoteText() {
  CHECK(prepared("  Call me Ishmael.\n") == "Call me Ishmael.");
  CHECK(prepared(" \n\t ").empty());
  CHECK(prepared("").empty());
  // Cut by the store: back to a whole word.
  CHECK(prepared("Some years ago, never mi", 24) == "Some years ago, never\xE2\x80\xA6");
  // One long run without spaces, cut inside a 3-byte character.
  const std::string kanji = "\xE5\x90\xBE\xE8\xBC\xA9\xE3\x81\xAF";
  CHECK(prepared(kanji.substr(0, 8), 8) == kanji.substr(0, 6) + "\xE2\x80\xA6");
  CHECK(prepared(kanji) == kanji);
}

void hashes() {
  CHECK(Log::hashText("a", 1) == 0xE40C292Cu);  // FNV-1a reference value
  CHECK(Log::hashText("a", 1) != Log::hashText("b", 1));
  CHECK(Log::hashText("", 0) != 0);
}
}  // namespace

int main() {
  queuesOnceAndInOrder();
  sentIsNeverQueuedAgain();
  putBackAndRefusals();
  fullLogForgetsOldestSentOnly();
  removeAndForgetSent();
  roundTrip();
  quoteText();
  hashes();
  if (failures == 0) printf("Hardcover quote tests passed\n");
  return failures == 0 ? 0 : 1;
}
