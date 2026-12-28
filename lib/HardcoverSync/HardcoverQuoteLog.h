#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

/**
 * Which highlights of one book are waiting to become Hardcover quotes, and which
 * already have. In-memory form of the .quotes file (HardcoverQuoteStore); no SD
 * and no Arduino here, so test/hardcover_quotes runs it on the host.
 *
 * A highlight is known by the hash of its text: the text never changes once
 * saved, and highlighting the same passage again must not post it twice.
 *
 * Hardcover can only add quotes, never replace one, so an entry is marked Sent
 * BEFORE its request goes out and only put back when Hardcover certainly did not
 * take it. A request cut off half way may be lost; it is never doubled.
 */
class HardcoverQuoteLog {
 public:
  enum class State : uint8_t {
    Pending = 0,
    Sent = 1,
    Refused = 2,  // turned down MAX_REFUSALS times; only "Send Highlights" queues it again
  };

  struct Entry {
    uint32_t hash = 0;
    State state = State::Pending;
    uint8_t refusals = 0;
  };

  struct Counts {
    uint16_t pending = 0;
    uint16_t sent = 0;
    uint16_t refused = 0;
  };

  // Twice CLIPPING_MAX_PER_BOOK, so quotes sent from highlights since deleted
  // are still remembered. The oldest of those make room when it fills up.
  static constexpr size_t MAX_ENTRIES = 128;
  static constexpr uint8_t MAX_REFUSALS = 3;
  static constexpr size_t HEADER_SIZE = 6;  // "KPHQ", version, count
  static constexpr size_t ENTRY_SIZE = 6;   // hash (LE), state, refusals
  static constexpr size_t MAX_FILE_SIZE = HEADER_SIZE + MAX_ENTRIES * ENTRY_SIZE;

  // FNV-1a of the stored text; never 0.
  static uint32_t hashText(const char* text, size_t length);

  // Queue a highlight. False when nothing changed: it is already waiting or
  // sent, or every slot holds one that is still waiting.
  bool queue(uint32_t hash);
  // Up to `max` waiting highlights, oldest first. Returns the count.
  size_t pending(uint32_t* out, size_t max) const;
  bool hasPending() const;
  Counts counts() const;
  bool isSent(uint32_t hash) const;

  // Each returns false when the highlight is not listed.
  bool markSent(uint32_t hash);
  bool putBack(uint32_t hash);        // it did not reach Hardcover
  bool recordRefusal(uint32_t hash);  // Hardcover turned it down: waiting again, or Refused at the limit
  bool remove(uint32_t hash);         // the highlight was deleted before it went

  // The book now points at another Hardcover book, which has none of these.
  bool forgetSent();

  // `out` must hold MAX_FILE_SIZE. Returns the bytes used.
  size_t serialize(uint8_t* out) const;
  // False (and empty) for anything that is not a whole file of this version.
  bool parse(const uint8_t* data, size_t length);

 private:
  Entry entries[MAX_ENTRIES];
  size_t count = 0;

  Entry* find(uint32_t hash);
  const Entry* find(uint32_t hash) const;
  void removeAt(size_t index);
  bool makeRoom();
};

// Make a stored highlight fit to post: surrounding whitespace goes, and a text
// the clippings store cut at `storedMax` bytes ends at its last whole word with
// an ellipsis (the cut can fall inside a UTF-8 character, which Hardcover's JSON
// parser would reject). Empty when nothing is left to post.
void prepareHardcoverQuoteText(std::string& text, size_t storedMax);
