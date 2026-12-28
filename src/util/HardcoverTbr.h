#pragma once

#include <HardcoverSyncClient.h>
#include <LibraryIndexFile.h>

#include <cstdint>
#include <memory>
#include <vector>

// Fills the To Be Read list with the books on the account's Hardcover "Want to Read" shelf that
// are on this card. One way: nothing is sent to Hardcover, and nothing leaves the list.
//
// Books are matched by title and author (HardcoverTitleMatch.h) against the Library index, not by
// a request per book. In three steps, because the middle one may run with the framebuffer lent to
// TLS: prepare(), fetch(), apply(). Main task only.
class HardcoverTbr {
 public:
  struct Counts {
    uint16_t wanted = 0;    // on the shelf
    uint16_t onCard = 0;    // of those, found here
    uint16_t added = 0;     // new on the list
    uint16_t listed = 0;    // were on it already
    uint16_t finished = 0;  // read on this device, so not added
    bool listFull = false;  // ran out of room before the last one
  };

  // Reads every title out of the Library index, which the caller has brought up to date. False
  // when there is no index or no memory (8 bytes per book).
  bool prepare();
  // Asks Hardcover for the shelf. WiFi must be up.
  HardcoverSyncClient::Error fetch();
  // Adds what was found to the list. False when the card refused the write.
  bool apply();

  const Counts& counts() const { return result; }

 private:
  // Hashes of a book's title keys: whole, and up to its subtitle.
  struct TitleHashes {
    uint32_t full;
    uint32_t cut;
  };

  library::LibraryIndexFile index;
  std::unique_ptr<TitleHashes[]> titles;  // by record ordinal
  uint16_t bookCount = 0;
  std::vector<uint16_t> matches;  // ordinals, in shelf order
  Counts result;

  void match(const HardcoverShelfBook& book);
};
