#pragma once

#include <string>

// The book that follows another one in its series, from the Library index (CLX1). Nothing is
// scanned here: a card whose Library was never opened, or a book copied over since, has no answer.
namespace NextInSeries {

struct Book {
  std::string path;
  std::string title;
  std::string number;  // its place in the series, "2" or "1.5"
};

// The first unfinished book with a higher series number than `bookPath`; the first one of any
// when all are finished. False when the book has no series or number, or nothing follows it.
// Main task only (reads READING_STATS and RECENT_BOOKS).
bool find(const std::string& bookPath, Book& out);

// What the same index holds about one book, for callers that only know its file. Fields the book
// does not have are empty; false when the index does not list it.
struct Details {
  std::string title;
  std::string author;
  std::string series;
  std::string number;
};
bool details(const std::string& bookPath, Details& out);

}  // namespace NextInSeries
