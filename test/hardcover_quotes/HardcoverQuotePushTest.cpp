// Host test for posting highlights to Hardcover: the real client and stores
// against a scripted server (stubs/). Run by test/run_hardcover_quotes_test.sh.
// The property that matters most: Hardcover never receives the same quote twice.
#include <ArduinoJson.h>
#include <HalStorage.h>
#include <HardcoverBookStore.h>
#include <HardcoverQuoteStore.h>
#include <HardcoverSyncClient.h>
#include <HardcoverTokenStore.h>
#include <SecureHttpClient.h>

#include <cstdio>
#include <map>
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

using Client = HardcoverSyncClient;
using Mode = HardcoverQuoteMode;

constexpr char BOOK[] = "/books/moby.epub";
constexpr float AT = 50.0f;  // the progress Hardcover already has
const FakeReply POSTED{200, "{\"data\":{\"insert_reading_journal\":{\"reading_journal\":{\"id\":9}}}}", ""};
const FakeReply POSTED_NULL{200, "{\"data\":{\"insert_reading_journal\":null}}", ""};
const FakeReply GRAPHQL_ERROR{200, "{\"errors\":[{\"message\":\"entry is invalid\"}]}", ""};
const FakeReply PROGRESS_OK{200, "{\"data\":{\"update_user_book_read\":{\"user_book_read\":{\"id\":2}}}}", ""};
const FakeReply NO_CONNECTION{-1, "", "connect"};
const FakeReply NO_ANSWER{-1, "", "status"};

// The book's clippings.
std::map<uint32_t, std::string> clips;
bool clipsReadable = true;
const char* queueWhileLoading = nullptr;

uint32_t hashOf(const std::string& text) { return HardcoverQuoteLog::hashText(text.data(), text.size()); }

void addClip(const std::string& text) {
  const uint32_t hash = hashOf(text);
  clips[hash] = text;
  CHECK(HardcoverQuoteStore::queue(BOOK, &hash, 1));
}

HardcoverQuoteLoad loadQuote(const char*, const uint32_t hash, HardcoverQuote& out) {
  if (queueWhileLoading) {
    const char* text = queueWhileLoading;
    queueWhileLoading = nullptr;
    addClip(text);
  }
  if (!clipsReadable) return HardcoverQuoteLoad::Unavailable;
  const auto clip = clips.find(hash);
  if (clip == clips.end()) return HardcoverQuoteLoad::Gone;
  out.text = clip->second;
  out.epoch = 1782907200;  // 2026-07-01T12:00:00Z
  return HardcoverQuoteLoad::Found;
}

HardcoverBookInfo book() {
  HardcoverBookInfo info;
  info.epubPath = BOOK;
  info.title = "Moby-Dick";
  info.loadQuote = loadQuote;
  return info;
}

// A linked book, half read, with the setting at `mode`.
void setUp(const Mode mode) {
  fakeCard.clear();
  fakeCardReadOnly = false;
  fakeServer = {};
  clips.clear();
  clipsReadable = true;
  HC_TOKEN_STORE.setToken("");
  HC_TOKEN_STORE.setToken("hc_pat_test");
  HC_TOKEN_STORE.setAccount(1, 1);
  HC_TOKEN_STORE.setQuoteMode(Mode::Off);
  HC_TOKEN_STORE.setQuoteMode(mode);
  HardcoverBookLink link;
  link.bookId = 7;
  link.userBookId = 1;
  link.readId = 2;
  link.syncedPercent = AT;
  link.verified = true;
  HardcoverBookStore::save(BOOK, link);
}

Client::Error push(const float percent = AT, HardcoverPushResult* out = nullptr) {
  return Client::pushProgress(book(), percent, false, "2026-07-01", out);
}
bool upToDate() { return Client::isUpToDate(BOOK, AT, false); }

// How many times the server got `text` as a quote.
int timesReceived(const std::string& text) {
  int times = 0;
  for (const std::string& body : fakeServer.received) {
    JsonDocument doc;
    deserializeJson(doc, body);
    if (doc["variables"]["o"]["entry"] == text) times++;
  }
  return times;
}

void offSendsNothing() {
  setUp(Mode::Off);
  addClip("one");
  CHECK(upToDate());
  CHECK(push() == Client::OK && fakeServer.received.empty());
}

void postsOnceWithEverythingOnIt() {
  setUp(Mode::OnlyMe);
  CHECK(upToDate());
  addClip("Call me \"Ishmael\".");
  CHECK(!upToDate());
  fakeServer.script = {POSTED};
  HardcoverPushResult result;
  CHECK(push(AT, &result) == Client::OK && result.quotesSent == 1);
  CHECK(fakeServer.received.size() == 1);
  JsonDocument doc;
  deserializeJson(doc, fakeServer.received.at(0));
  JsonVariantConst o = doc["variables"]["o"];
  CHECK(o["book_id"] == 7);
  CHECK(o["event"] == "quote");
  CHECK(o["entry"] == "Call me \"Ishmael\".");
  CHECK(o["privacy_setting_id"] == 3);
  CHECK(o["tags"].is<JsonArrayConst>() && o["tags"].size() == 0);
  CHECK(o["action_at"] == "2026-07-01T12:00:00Z");
  CHECK(upToDate());
  CHECK(push() == Client::OK && fakeServer.received.size() == 1);
  addClip("Call me \"Ishmael\".");  // highlighted again
  CHECK(upToDate());
}

void privacyFollowsTheSetting() {
  const std::pair<Mode, int> cases[] = {{Mode::Off, 3}, {Mode::OnlyMe, 3}, {Mode::Followers, 2}, {Mode::Everyone, 1}};
  for (const auto& [mode, id] : cases) {
    setUp(mode);
    addClip("one");
    CHECK(Client::pushQuotes(book()) == Client::OK);  // Send Highlights works with the setting off too
    JsonDocument doc;
    deserializeJson(doc, fakeServer.received.at(0));
    CHECK(doc["variables"]["o"]["privacy_setting_id"] == id);
  }
}

void unconfirmedIsNotRepeated() {
  const FakeReply replies[] = {POSTED_NULL, FakeReply{200, "", ""}, FakeReply{504, "gateway", ""}, NO_ANSWER,
                               FakeReply{-1, "", ""}};  // the last: cut off in the reply headers
  for (const FakeReply& reply : replies) {
    setUp(Mode::OnlyMe);
    addClip("one");
    fakeServer.script = {reply};
    push();
    push();
    CHECK(timesReceived("one") == 1);
    CHECK(upToDate());
  }
}

// Progress goes first and leaves a kept-alive connection, on which the HTTP
// client would send an unanswered request again by itself.
void noResendAfterProgress() {
  setUp(Mode::OnlyMe);
  addClip("one");
  fakeServer.script = {PROGRESS_OK, NO_ANSWER, POSTED};
  CHECK(push(60) == Client::OK);
  CHECK(timesReceived("one") == 1);
  CHECK(push(60) == Client::OK && timesReceived("one") == 1);
}

void keptWhenItNeverArrived() {
  const FakeReply replies[] = {NO_CONNECTION, FakeReply{-1, "", "write"}, FakeReply{429, "", ""},
                               FakeReply{503, "", ""}};
  for (const FakeReply& reply : replies) {
    setUp(Mode::OnlyMe);
    addClip("one");
    addClip("two");
    fakeServer.script = {reply};
    CHECK(push() != Client::OK);
    CHECK(HardcoverQuoteStore::counts(BOOK).pending == 2);
    CHECK(!upToDate());
    CHECK(push() == Client::OK && upToDate());
  }
}

void failedQuoteDoesNotFailProgress() {
  setUp(Mode::OnlyMe);
  addClip("one");
  fakeServer.script = {PROGRESS_OK, NO_CONNECTION};
  CHECK(push(60) == Client::OK);
  HardcoverBookLink link;
  CHECK(HardcoverBookStore::load(BOOK, link) && link.syncedPercent == 60);
  CHECK(HardcoverQuoteStore::hasPending(BOOK));
}

void refusedKeyPausesQuotes() {
  const FakeReply replies[] = {FakeReply{403, "", ""},
                               FakeReply{200, "{\"errors\":[{\"message\":\"Unable to verify token\"}]}", ""}};
  for (const FakeReply& reply : replies) {
    setUp(Mode::OnlyMe);
    addClip("one");
    addClip("two");
    fakeServer.script = {reply};
    CHECK(push() == Client::OK);  // progress is fine, so the batch goes on
    CHECK(fakeServer.received.size() == 1);
    CHECK(upToDate() && HC_TOKEN_STORE.areQuotesForbidden());
    CHECK(HC_TOKEN_STORE.loadFromFile() && HC_TOKEN_STORE.areQuotesForbidden());
    HC_TOKEN_STORE.setToken("hc_pat_other");
    CHECK(!upToDate());
    fakeServer.received.clear();
    CHECK(push() == Client::OK && timesReceived("one") == 1 && timesReceived("two") == 1);
  }
}

void badQuoteGivesUpAndLetsOthersThrough() {
  setUp(Mode::OnlyMe);
  addClip("bad");
  addClip("good");
  fakeServer.script = {GRAPHQL_ERROR, POSTED};
  push();
  CHECK(timesReceived("good") == 1 && !upToDate());
  for (int i = 0; i < 4; i++) {
    fakeServer.script = {GRAPHQL_ERROR};
    push();
  }
  CHECK(timesReceived("bad") == HardcoverQuoteLog::MAX_REFUSALS && timesReceived("good") == 1);
  CHECK(upToDate());
}

void fewPerPush() {
  setUp(Mode::OnlyMe);
  for (int i = 0; i < 7; i++) addClip("clip " + std::to_string(i));
  HardcoverPushResult result;
  CHECK(push(AT, &result) == Client::OK && result.quotesSent == 5);
  CHECK(push(AT, &result) == Client::OK && result.quotesSent == 2);
  for (int i = 0; i < 7; i++) CHECK(timesReceived("clip " + std::to_string(i)) == 1);
}

void deletedAndUnreadableHighlights() {
  setUp(Mode::OnlyMe);
  addClip("one");
  clipsReadable = false;
  CHECK(push() == Client::OK && fakeServer.received.empty() && !upToDate());
  clipsReadable = true;
  clips.clear();
  CHECK(push() == Client::OK && fakeServer.received.empty() && upToDate());
}

void stopsWhenAsked() {
  setUp(Mode::OnlyMe);
  addClip("one");
  volatile bool stop = true;
  HardcoverBookInfo info = book();
  info.stopFlag = &stop;
  CHECK(Client::pushProgress(info, AT, false, nullptr) == Client::OK);
  CHECK(fakeServer.received.empty() && HardcoverQuoteStore::hasPending(BOOK));
}

void nothingGoesOutUnrecorded() {
  setUp(Mode::OnlyMe);
  addClip("one");
  fakeCardReadOnly = true;
  push();
  CHECK(fakeServer.received.empty());
}

void highlightSavedDuringAPushIsKept() {
  setUp(Mode::OnlyMe);
  addClip("one");
  queueWhileLoading = "two";
  fakeServer.script = {PROGRESS_OK, POSTED};
  CHECK(push(60) == Client::OK);
  CHECK(timesReceived("one") == 1 && HardcoverQuoteStore::counts(BOOK).pending == 1);
}

void otherBookAndMovedFile() {
  setUp(Mode::OnlyMe);
  addClip("one");
  push();
  CHECK(HardcoverQuoteStore::counts(BOOK).sent == 1);
  Client::forgetSyncState(BOOK);  // Push again
  CHECK(HardcoverQuoteStore::counts(BOOK).sent == 1);
  HardcoverCandidate pick;
  pick.bookId = 7;
  CHECK(Client::linkTo(BOOK, pick) && HardcoverQuoteStore::counts(BOOK).sent == 1);
  CHECK(HardcoverQuoteStore::movePath(BOOK, "/new.epub"));
  CHECK(HardcoverQuoteStore::counts(BOOK).sent == 0 && HardcoverQuoteStore::counts("/new.epub").sent == 1);
  CHECK(HardcoverQuoteStore::movePath("/new.epub", BOOK));
  pick.bookId = 8;
  CHECK(Client::linkTo(BOOK, pick) && HardcoverQuoteStore::counts(BOOK).sent == 0);
}
}  // namespace

int main() {
  offSendsNothing();
  postsOnceWithEverythingOnIt();
  privacyFollowsTheSetting();
  unconfirmedIsNotRepeated();
  noResendAfterProgress();
  keptWhenItNeverArrived();
  failedQuoteDoesNotFailProgress();
  refusedKeyPausesQuotes();
  badQuoteGivesUpAndLetsOthersThrough();
  fewPerPush();
  deletedAndUnreadableHighlights();
  stopsWhenAsked();
  nothingGoesOutUnrecorded();
  highlightSavedDuringAPushIsKept();
  otherBookAndMovedFile();
  if (failures == 0) printf("Hardcover quote push tests passed\n");
  return failures == 0 ? 0 : 1;
}
