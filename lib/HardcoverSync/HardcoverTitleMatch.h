#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>

// How titles and authors are compared between an EPUB and Hardcover. Plain C strings and no
// platform headers, so test/run_hardcover_title_match_test.sh runs it on a computer.
namespace hardcover {

// Bytes to step over at `p`: 3 for the typographic punctuation of U+2000-U+206F (a curly
// apostrophe must key the same as a straight one), 0 for anything a key keeps.
inline size_t typographicLength(const char* p) {
  const auto* u = reinterpret_cast<const unsigned char*>(p);
  return u[0] == 0xE2 && (u[1] == 0x80 || u[1] == 0x81) && u[2] != 0 ? 3 : 0;
}

// Title key for matching: lowercase ASCII letters and digits, other non-ASCII
// bytes kept as-is, everything else dropped. With cutAtSubtitle the key stops at the
// first colon: "The Hobbit: or There and Back Again" -> "thehobbit".
inline void titleKey(const char* title, char* out, const size_t outLen, const bool cutAtSubtitle) {
  size_t n = 0;
  // The cut key stops at a subtitle (':') and at a bracketed tag: an EPUB's
  // "The Ballad of Songbirds and Snakes (A Hunger Games Novel)" must key the
  // same as Hardcover's "The Ballad of Songbirds and Snakes", or every push
  // re-matches the book (and, until 2.0.1, dropped the link's queued rating).
  const auto cutsHere = [cutAtSubtitle](const char c) { return cutAtSubtitle && (c == ':' || c == '(' || c == '['); };
  for (const char* p = title; *p && !cutsHere(*p) && n + 1 < outLen; ++p) {
    if (const size_t skip = typographicLength(p)) {
      p += skip - 1;
      continue;
    }
    const auto c = static_cast<unsigned char>(*p);
    if (c >= 0x80) {
      out[n++] = static_cast<char>(c);
    } else if (isalnum(c)) {
      out[n++] = static_cast<char>(tolower(c));
    }
  }
  out[n] = '\0';
}

// The EPUB's first author's surname as a key: "Suzanne Collins" and
// "Collins, Suzanne" both give "collins". Empty when there is no author.
inline void authorSurnameKey(const char* author, char* out, const size_t outLen) {
  out[0] = '\0';
  if (!author || author[0] == '\0') return;
  // Only the first of several " & "-joined authors.
  const char* amp = strstr(author, " & ");
  const size_t len = amp ? static_cast<size_t>(amp - author) : strlen(author);
  const char* comma = static_cast<const char*>(memchr(author, ',', len));
  size_t from = 0;
  size_t to = len;
  if (comma) {
    to = static_cast<size_t>(comma - author);  // "Surname, Given"
  } else {
    for (size_t i = len; i > 0; --i) {  // "Given Surname": the last word
      if (author[i - 1] == ' ') {
        from = i;
        break;
      }
    }
  }
  size_t n = 0;
  for (size_t i = from; i < to && n + 1 < outLen; ++i) {
    if (const size_t skip = typographicLength(author + i)) {
      i += skip - 1;
      continue;
    }
    const auto c = static_cast<unsigned char>(author[i]);
    if (c >= 0x80) {
      out[n++] = static_cast<char>(c);
    } else if (isalnum(c)) {
      out[n++] = static_cast<char>(tolower(c));
    }
  }
  out[n] = '\0';
}

// Study guides, summaries and reviews are listed on Hardcover under the book's
// own title plus a subtitle; cut at the colon they look like the book.
inline bool looksLikeCompanion(const char* fullKey) {
  static constexpr const char* kMarkers[] = {"review", "summary", "studyguide", "analysis", "workbook", "sparknotes"};
  for (const char* marker : kMarkers) {
    if (strstr(fullKey, marker) != nullptr) return true;
  }
  return false;
}

// Both keys of one title.
struct TitleKeys {
  char full[96];
  char cut[96];  // up to the subtitle

  explicit TitleKeys(const char* title) {
    titleKey(title, full, sizeof(full), false);
    titleKey(title, cut, sizeof(cut), true);
  }
};

// For matching a whole shelf against a whole card, where no search has picked the likely books
// first: 2 = the same title, 1 = the same but for a subtitle or series tag that only one side
// has, 0 = different. Two different subtitles are two different books ("Star Wars: Thrawn" is not
// "Star Wars: Heir to the Empire"). Says nothing about the author.
inline int titleMatch(const TitleKeys& a, const TitleKeys& b) {
  if (a.full[0] == '\0' || b.full[0] == '\0') return 0;
  if (strcmp(a.full, b.full) == 0) return 2;
  if (a.cut[0] == '\0' || b.cut[0] == '\0') return 0;
  if (strcmp(a.cut, b.full) != 0 && strcmp(a.full, b.cut) != 0) return 0;
  return looksLikeCompanion(a.full) || looksLikeCompanion(b.full) ? 0 : 1;
}

// FNV-1a of a key, to find candidates among many titles without holding them. 0 = no title.
inline uint32_t keyHash(const char* key) {
  if (key[0] == '\0') return 0;
  uint32_t hash = 2166136261u;
  for (const char* p = key; *p; ++p) hash = (hash ^ static_cast<unsigned char>(*p)) * 16777619u;
  return hash == 0 ? 1 : hash;
}

}  // namespace hardcover
