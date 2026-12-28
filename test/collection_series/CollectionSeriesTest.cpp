// Host test for lib/Epub/Epub/parsers/CollectionSeries.h (EPUB 3 series metadata).
#include <cstdio>
#include <string>

#include "lib/Epub/Epub/parsers/CollectionSeries.h"

static int failures = 0;
#define CHECK(cond)                                              \
  do {                                                           \
    if (!(cond)) {                                               \
      std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                \
    }                                                            \
  } while (0)

static void meta(CollectionSeries& c, const char* property, const char* refines, const char* id, const char* text) {
  if (!c.begin(property, refines, id)) return;
  // expat hands text over in pieces
  for (const char* p = text; *p; p++) c.text(p, 1);
  c.end();
}

static std::string resolved(const CollectionSeries& c) {
  std::string series = "-";
  std::string number = "-";
  c.resolve(series, number);
  return series + "|" + number;
}

int main() {
  {
    CollectionSeries c;
    CHECK(resolved(c) == "-|-");
    CHECK(!c.begin(nullptr, nullptr, nullptr));
    CHECK(!c.begin("dcterms:modified", nullptr, nullptr));
    CHECK(!c.begin("role", "#creator", nullptr));
    c.text("stray", 5);
    c.end();
    CHECK(resolved(c) == "-|-");
  }
  {  // The usual form, with the whitespace a pretty printer adds.
    CollectionSeries c;
    meta(c, "belongs-to-collection", nullptr, "c1", "\n   Mill Stories\n  ");
    meta(c, "collection-type", "#c1", nullptr, " Series ");
    meta(c, "group-position", "#c1", nullptr, "2");
    CHECK(resolved(c) == "Mill Stories|2");
  }
  {  // Refinements first.
    CollectionSeries c;
    meta(c, "group-position", "#c1", nullptr, "1.5");
    meta(c, "collection-type", "#c1", nullptr, "series");
    meta(c, "belongs-to-collection", nullptr, "c1", "Mill Stories");
    CHECK(resolved(c) == "Mill Stories|1.5");
  }
  {  // A box set beside the series, and a numbered series over an unnumbered one.
    CollectionSeries c;
    meta(c, "belongs-to-collection", nullptr, "set", "The Boxed Mill");
    meta(c, "collection-type", "#set", nullptr, "set");
    meta(c, "group-position", "#set", nullptr, "9");
    CHECK(resolved(c) == "-|-");
    meta(c, "belongs-to-collection", nullptr, "a", "Universe");
    meta(c, "collection-type", "#a", nullptr, "series");
    CHECK(resolved(c) == "Universe|");
    meta(c, "belongs-to-collection", nullptr, "b", "Mill Stories");
    meta(c, "collection-type", "#b", nullptr, "series");
    meta(c, "group-position", "#b", nullptr, "3");
    CHECK(resolved(c) == "Mill Stories|3");
  }
  {  // No type: only a number says it is a series.
    CollectionSeries c;
    meta(c, "belongs-to-collection", nullptr, "c1", "Publisher Classics");
    CHECK(resolved(c) == "-|-");
    meta(c, "group-position", "#c1", nullptr, "4");
    CHECK(resolved(c) == "Publisher Classics|4");
  }
  {  // A collection inside another, one without an id, and refinements of something else.
    CollectionSeries c;
    meta(c, "belongs-to-collection", "#c1", "c2", "Outer");
    meta(c, "belongs-to-collection", nullptr, nullptr, "Nameless");
    meta(c, "group-position", "c1", nullptr, "1");
    CHECK(resolved(c) == "-|-");
  }
  {  // Bounds: long text is cut, extra collections are ignored.
    CollectionSeries c;
    meta(c, "belongs-to-collection", nullptr, "c0", std::string(1000, 'x').c_str());
    meta(c, "group-position", "#c0", nullptr, "1");
    CHECK(resolved(c) == std::string(255, 'x') + "|1");
    for (int i = 1; i < 20; i++) {
      const std::string id = "c" + std::to_string(i);
      meta(c, "belongs-to-collection", nullptr, id.c_str(), "More");
    }
    CHECK(!c.begin("belongs-to-collection", nullptr, "c19"));
    CHECK(c.begin("belongs-to-collection", nullptr, "c0"));
  }
  std::printf(failures ? "%d FAILED\n" : "All collection series tests passed\n", failures);
  return failures ? 1 : 0;
}
