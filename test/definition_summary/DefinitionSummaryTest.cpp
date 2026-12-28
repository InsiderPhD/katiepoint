// Host tests for summarizeDefinition(). The entries are real ones from the dictionary store.
#include <cstdio>
#include <string>

#include "DefinitionSummary.h"

static int failed = 0;
#define CHECK(cond)                                                      \
  do {                                                                   \
    if (!(cond)) {                                                       \
      fprintf(stderr, "  FAIL: %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      failed++;                                                          \
    }                                                                    \
  } while (0)

static void expect(const char* word, const char* text, const char* kind, const char* definition, size_t max = 180) {
  const DefinitionSummary got = summarizeDefinition(text, word, max);
  if (got.kind != kind || got.definition != definition) {
    fprintf(stderr, "  FAIL: %s: got [%s] \"%s\"\n        expected [%s] \"%s\"\n", word, got.kind.c_str(),
            got.definition.c_str(), kind, definition);
    failed++;
  }
}

int main() {
  // Wiktionary builds: "word (kind)", numbered senses, blank line between kinds.
  expect("mendacious", "mendacious (adj)\n1. Lying, untruthful or dishonest.\n2. False or untrue.", "adjective",
         "Lying, untruthful or dishonest.");
  expect("cheerfully", "cheerfully (adv)\n1. In a cheerful manner.", "adverb", "In a cheerful manner.");
  expect("run", "run (verb)\n1. To move swiftly.; To move forward quickly upon two feet.\n2. To move swiftly.", "verb",
         "To move forward quickly upon two feet.");
  // Grouped entries: the headword on a label line first.
  expect("polish", "\x01polish\npolish (noun)\n1. A substance used to polish.\n\npolish (verb)\n1. To shine.", "noun",
         "A substance used to polish.");

  // Webster 1913: pronunciation, origin over several lines, wrapped senses.
  expect(
      "Recondite",
      "Recondite \\Rec\"on*dite\\ (r?k\"?n*d?t or r?*k?n\"d?t; 277), a. [L.\n   reconditus, p. p. of recondere to put "
      "up again; pref. re- re- +\n   condere.\n   See {Abscond}.]\n   1. Hidden from the mental or intellectual view; "
      "secret;\n      abstruse; as, recondite causes of things.\n\n   2. Dealing in things abstruse.",
      "adjective", "Hidden from the mental or intellectual view; secret; abstruse; as, recondite causes of things.");
  expect(
      "Ubiquitous",
      "Ubiquitous \\U*biq\"ui*tous\\, a. [See {Ubiquity}.]\n   Existing or being everywhere, or in all places, at the "
      "same\n   time; omnipresent. -- {U*biq\"ui*tous*ly}, adv.",
      "adjective", "Existing or being everywhere, or in all places, at the same time; omnipresent.");
  expect("Polish",
         "Polish \\Pol\"ish\\, v. t. [imp. & p. p. {Polished}.] [F. polir.]\n   1. To make smooth and glossy.", "verb",
         "To make smooth and glossy.");
  expect("Melancholy", "Melancholy \\Mel\"an*chol*y\\, n. [OE.]\n   1. Depression of spirits; gloominess. --Shak.",
         "noun", "Depression of spirits; gloominess.");

  // An inflected form opens the base word's entry; a plural before the origin.
  expect("Tying", "Tie \\Tie\\, v. t. [imp. & p. p. {Tied}.]\n   1. To fasten with a band.", "verb",
         "To fasten with a band.");
  expect("Archipelago",
         "Archipelago \\Ar`chi*pel\"a*go\\, n.; pl. {-goes} or {-gos}. [It.\n   arcipelago.]\n   1. The "
         "Grecian Archipelago.",
         "noun", "The Grecian Archipelago.");
  // A kind this does not know still never becomes the definition.
  expect("in kind", "in kind (prep_phrase)\n1. With something similar.", "", "With something similar.");
  expect("ox bow", "ox bow (proverb)\n1. A saying.", "proverb", "A saying.");

  // No header, no numbers, no kind.
  expect("ox", "a castrated bull", "", "a castrated bull");
  expect("sad", "a gentle sadness", "", "a gentle sadness");
  expect("quixotic", "quixotic adj. foolishly romantic", "adjective", "foolishly romantic");
  expect("run", "running is good", "", "running is good");
  expect("ox", "", "", "");
  expect("ox", "ox", "", "");

  // Cut at a word, within the limit, and never inside a character.
  expect("x", "one two three four", "", "one two\xE2\x80\xA6", 12);
  const DefinitionSummary cjk = summarizeDefinition("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE6\x97\xA5", "x", 10);
  CHECK(cjk.definition == "\xE6\x97\xA5\xE6\x9C\xAC\xE2\x80\xA6");

  printf(failed ? "%d checks failed\n" : "DefinitionSummary: all checks passed\n", failed);
  return failed != 0;
}
