#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// The series an EPUB 3 package names without Calibre's own tags:
//
//   <meta property="belongs-to-collection" id="c1">Mill Stories</meta>
//   <meta refines="#c1" property="collection-type">series</meta>
//   <meta refines="#c1" property="group-position">2</meta>
//
// The three may come in any order and a book can be in several collections, so they are
// gathered by id and resolved once the metadata has been read. A book without them costs an
// empty vector.
class CollectionSeries {
  static constexpr size_t MAX_COLLECTIONS = 8;
  static constexpr size_t MAX_TEXT_BYTES = 255;

  enum class Field : uint8_t { None, Name, Type, Position };
  struct Collection {
    std::string id;
    std::string name;
    std::string type;
    std::string position;
  };

  std::vector<Collection> collections;
  std::string value;  // text of the open element
  size_t openIndex = 0;
  Field open = Field::None;

  static std::string trimmed(const std::string& text) {
    constexpr char SPACES[] = " \t\r\n";
    const size_t from = text.find_first_not_of(SPACES);
    if (from == std::string::npos) return {};
    return text.substr(from, text.find_last_not_of(SPACES) - from + 1);
  }

  static bool isSeries(const std::string& type) {
    constexpr char SERIES[] = "series";
    return type.size() == sizeof(SERIES) - 1 && std::equal(type.begin(), type.end(), SERIES, [](char a, char b) {
             return (a >= 'A' && a <= 'Z' ? static_cast<char>(a + 32) : a) == b;
           });
  }

 public:
  // A <meta property> opened (any argument may be null). True when its text matters: pass it to
  // text() and call end() when the element closes.
  bool begin(const char* property, const char* refines, const char* id) {
    open = Field::None;
    if (!property) return false;
    Field field = Field::None;
    if (strcmp(property, "belongs-to-collection") == 0) {
      // One that refines another is a collection of collections, not where the book belongs.
      if (refines || !id) return false;
      field = Field::Name;
    } else if (!refines || refines[0] != '#') {
      return false;
    } else if (strcmp(property, "collection-type") == 0) {
      field = Field::Type;
    } else if (strcmp(property, "group-position") == 0) {
      field = Field::Position;
    } else {
      return false;
    }

    const char* key = field == Field::Name ? id : refines + 1;
    size_t index = 0;
    while (index < collections.size() && collections[index].id != key) index++;
    if (index == collections.size()) {
      if (index >= MAX_COLLECTIONS) return false;
      collections.push_back({key, {}, {}, {}});
    }
    openIndex = index;
    open = field;
    value.clear();
    return true;
  }

  void text(const char* s, const int len) {
    if (open == Field::None || len <= 0) return;
    value.append(s, std::min(static_cast<size_t>(len), MAX_TEXT_BYTES - std::min(MAX_TEXT_BYTES, value.size())));
  }

  void end() {
    if (open == Field::None) return;
    Collection& c = collections[openIndex];
    std::string& target = open == Field::Name ? c.name : open == Field::Type ? c.type : c.position;
    target = trimmed(value);
    open = Field::None;
  }

  // The first collection typed "series", numbered ones first; else the first untyped one with a
  // number. False (arguments untouched) when there is none. A "set" (a box set) never counts.
  bool resolve(std::string& series, std::string& number) const {
    const Collection* best = nullptr;
    int bestRank = 0;
    for (const Collection& c : collections) {
      if (c.name.empty()) continue;
      const bool numbered = !c.position.empty();
      const int rank = isSeries(c.type) ? (numbered ? 3 : 2) : (c.type.empty() && numbered ? 1 : 0);
      if (rank > bestRank) {
        best = &c;
        bestRank = rank;
      }
    }
    if (!best) return false;
    series = best->name;
    number = best->position;
    return true;
  }
};
