#pragma once

#include <cstdint>
#include <string>
#include <vector>

// The books that have bookmarks, for Saved > Bookmarks.
//
// A bookmark file is named after its book's path with the folders and the extension flattened
// (BookmarkUtil::getBookmarkPath), which cannot be turned back into a path. So the known books are
// asked which file would be theirs: the reading statistics and the recent books first (both in
// RAM, and every bookmarked book has been opened), then the Library index for what is left.
// Files whose book is gone from the card are left out.
//
// Main task only: reads READING_STATS and RECENT_BOOKS.
namespace BookmarkedBooks {

struct Book {
  std::string path;
  std::string title;
  std::string author;
  uint16_t count = 0;
};

// Sorted by title. `beforeSlowPass` runs once before the Library index has to be read (up to a few
// seconds on a card with thousands of books); may be null.
void load(std::vector<Book>& out, void (*beforeSlowPass)(void* context), void* context);

// Bookmarks saved for this book; 0 when there are none.
uint16_t countFor(const std::string& bookPath);

}  // namespace BookmarkedBooks
