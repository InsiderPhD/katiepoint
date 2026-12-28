#include "HardcoverQuoteLog.h"

#include <Utf8.h>

#include <cstring>

namespace {
constexpr char MAGIC[4] = {'K', 'P', 'H', 'Q'};
constexpr uint8_t VERSION = 1;
static_assert(HardcoverQuoteLog::MAX_ENTRIES <= UINT8_MAX, "the entry count is stored in one byte");
}  // namespace

uint32_t HardcoverQuoteLog::hashText(const char* text, const size_t length) {
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < length; i++) {
    hash ^= static_cast<uint8_t>(text[i]);
    hash *= 16777619u;
  }
  return hash != 0 ? hash : 1;
}

const HardcoverQuoteLog::Entry* HardcoverQuoteLog::find(const uint32_t hash) const {
  for (size_t i = 0; i < count; i++) {
    if (entries[i].hash == hash) return &entries[i];
  }
  return nullptr;
}

HardcoverQuoteLog::Entry* HardcoverQuoteLog::find(const uint32_t hash) {
  return const_cast<Entry*>(static_cast<const HardcoverQuoteLog*>(this)->find(hash));
}

void HardcoverQuoteLog::removeAt(const size_t index) {
  for (size_t i = index + 1; i < count; i++) entries[i - 1] = entries[i];
  count--;
}

// Drops the oldest entry that is not waiting.
bool HardcoverQuoteLog::makeRoom() {
  if (count < MAX_ENTRIES) return true;
  for (size_t i = 0; i < count; i++) {
    if (entries[i].state == State::Pending) continue;
    removeAt(i);
    return true;
  }
  return false;
}

bool HardcoverQuoteLog::queue(const uint32_t hash) {
  if (Entry* entry = find(hash)) {
    if (entry->state != State::Refused) return false;
    entry->state = State::Pending;
    entry->refusals = 0;
    return true;
  }
  if (!makeRoom()) return false;
  entries[count++] = Entry{hash, State::Pending, 0};
  return true;
}

size_t HardcoverQuoteLog::pending(uint32_t* out, const size_t max) const {
  size_t found = 0;
  for (size_t i = 0; i < count && found < max; i++) {
    if (entries[i].state == State::Pending) out[found++] = entries[i].hash;
  }
  return found;
}

bool HardcoverQuoteLog::hasPending() const {
  uint32_t first = 0;
  return pending(&first, 1) != 0;
}

HardcoverQuoteLog::Counts HardcoverQuoteLog::counts() const {
  Counts out;
  for (size_t i = 0; i < count; i++) {
    switch (entries[i].state) {
      case State::Pending:
        out.pending++;
        break;
      case State::Sent:
        out.sent++;
        break;
      case State::Refused:
        out.refused++;
        break;
    }
  }
  return out;
}

bool HardcoverQuoteLog::isSent(const uint32_t hash) const {
  const Entry* entry = find(hash);
  return entry != nullptr && entry->state == State::Sent;
}

bool HardcoverQuoteLog::markSent(const uint32_t hash) {
  Entry* entry = find(hash);
  if (entry == nullptr) return false;
  entry->state = State::Sent;
  return true;
}

bool HardcoverQuoteLog::putBack(const uint32_t hash) {
  Entry* entry = find(hash);
  if (entry == nullptr) return false;
  entry->state = State::Pending;
  return true;
}

bool HardcoverQuoteLog::recordRefusal(const uint32_t hash) {
  Entry* entry = find(hash);
  if (entry == nullptr) return false;
  if (entry->refusals < MAX_REFUSALS) entry->refusals++;
  entry->state = entry->refusals >= MAX_REFUSALS ? State::Refused : State::Pending;
  return true;
}

bool HardcoverQuoteLog::remove(const uint32_t hash) {
  for (size_t i = 0; i < count; i++) {
    if (entries[i].hash != hash) continue;
    removeAt(i);
    return true;
  }
  return false;
}

bool HardcoverQuoteLog::forgetSent() {
  size_t kept = 0;
  for (size_t i = 0; i < count; i++) {
    if (entries[i].state != State::Sent) entries[kept++] = entries[i];
  }
  const bool changed = kept != count;
  count = kept;
  return changed;
}

size_t HardcoverQuoteLog::serialize(uint8_t* out) const {
  memcpy(out, MAGIC, sizeof(MAGIC));
  out[4] = VERSION;
  out[5] = static_cast<uint8_t>(count);
  uint8_t* p = out + HEADER_SIZE;
  for (size_t i = 0; i < count; i++, p += ENTRY_SIZE) {
    const Entry& entry = entries[i];
    p[0] = static_cast<uint8_t>(entry.hash);
    p[1] = static_cast<uint8_t>(entry.hash >> 8);
    p[2] = static_cast<uint8_t>(entry.hash >> 16);
    p[3] = static_cast<uint8_t>(entry.hash >> 24);
    p[4] = static_cast<uint8_t>(entry.state);
    p[5] = entry.refusals;
  }
  return HEADER_SIZE + count * ENTRY_SIZE;
}

bool HardcoverQuoteLog::parse(const uint8_t* data, const size_t length) {
  count = 0;
  if (length < HEADER_SIZE || memcmp(data, MAGIC, sizeof(MAGIC)) != 0 || data[4] != VERSION) return false;
  const size_t stored = data[5];
  // Bytes past the last entry are allowed: a file that shrank may keep its tail
  // if the power went before it was cut to size.
  if (stored > MAX_ENTRIES || length < HEADER_SIZE + stored * ENTRY_SIZE) return false;
  const uint8_t* p = data + HEADER_SIZE;
  for (size_t i = 0; i < stored; i++, p += ENTRY_SIZE) {
    if (p[4] > static_cast<uint8_t>(State::Refused)) {
      count = 0;
      return false;
    }
    entries[i].hash = static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
                      static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
    entries[i].state = static_cast<State>(p[4]);
    entries[i].refusals = p[5];
    count = i + 1;
  }
  return true;
}

void prepareHardcoverQuoteText(std::string& text, const size_t storedMax) {
  constexpr char WHITESPACE[] = " \t\r\n";
  const bool cut = text.size() >= storedMax;
  if (cut) {
    text.resize(static_cast<size_t>(utf8SafeTruncateBuffer(text.data(), static_cast<int>(text.size()))));
    // Back to the last whole word, unless that would lose most of a text that
    // has no spaces (Chinese, Japanese).
    const size_t lastSpace = text.find_last_of(WHITESPACE);
    if (lastSpace != std::string::npos && lastSpace > text.size() / 2) text.resize(lastSpace);
  }
  const size_t last = text.find_last_not_of(WHITESPACE);
  if (last == std::string::npos) {
    text.clear();
    return;
  }
  text.resize(last + 1);
  text.erase(0, text.find_first_not_of(WHITESPACE));
  if (cut) text += "\xE2\x80\xA6";
}
