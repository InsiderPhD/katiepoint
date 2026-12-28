#include <cstdio>

#include "lib/HardcoverSync/HardcoverTitleMatch.h"

namespace {
int failures = 0;

void check(const bool ok, const char* what) {
  if (ok) return;
  failures++;
  printf("FAIL: %s\n", what);
}

int match(const char* a, const char* b) {
  const int ab = hardcover::titleMatch(hardcover::TitleKeys(a), hardcover::TitleKeys(b));
  const int ba = hardcover::titleMatch(hardcover::TitleKeys(b), hardcover::TitleKeys(a));
  check(ab == ba, "titleMatch is symmetric");
  // The reader only looks at pairs whose hashes meet, so a match must never be missed by them.
  const hardcover::TitleKeys ka(a), kb(b);
  const uint32_t af = hardcover::keyHash(ka.full), ac = hardcover::keyHash(ka.cut);
  const uint32_t bf = hardcover::keyHash(kb.full), bc = hardcover::keyHash(kb.cut);
  if (ab > 0) check(af == bf || ac == bf || af == bc, "a match shares a hash");
  return ab;
}

bool surname(const char* author, const char* expected) {
  char key[32];
  hardcover::authorSurnameKey(author, key, sizeof(key));
  return strcmp(key, expected) == 0;
}
}  // namespace

int main() {
  check(match("The Hobbit", "The Hobbit") == 2, "same title");
  check(match("the hobbit!", "The Hobbit") == 2, "case and punctuation");
  check(match("The Sorcerer\xE2\x80\x99s Stone", "The Sorcerer's Stone") == 2, "curly apostrophe");
  check(match("Mistborn: The Final Empire", "Mistborn \xE2\x80\x94 The Final Empire") == 2, "colon against dash");
  check(match("The Hobbit: or There and Back Again", "The Hobbit") == 1, "subtitle on one side");
  check(match("The Hunger Games (The Hunger Games, #1)", "The Hunger Games") == 1, "series tag on one side");
  check(match("Star Wars: Thrawn", "Star Wars: Heir to the Empire") == 0, "two different subtitles");
  check(match("Mockingjay: by Suzanne Collins - Review", "Mockingjay") == 0, "a review is not the book");
  check(match("Dune", "Dune Messiah") == 0, "a longer title is another book");
  check(match("", "") == 0, "no title");
  check(match("!!!", "???") == 0, "nothing but punctuation");
  check(match(": A Novel", ": A Memoir") == 0, "nothing before the colon");

  check(surname("Suzanne Collins", "collins"), "given name first");
  check(surname("Collins, Suzanne", "collins"), "surname first");
  check(surname("Terry Pratchett & Neil Gaiman", "pratchett"), "first of two");
  check(surname("Flann O\xE2\x80\x99"
                "Brien",
                "obrien"),
        "curly apostrophe in a name");
  check(surname("", ""), "no author");

  printf(failures == 0 ? "All title match checks passed\n" : "%d checks failed\n", failures);
  return failures == 0 ? 0 : 1;
}
