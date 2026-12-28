#include "LanguageRegistry.h"

#include <algorithm>
#include <array>

#include "HyphenationCommon.h"
#include "generated/shared-patterns.h"

namespace {

// English hyphenation patterns (3/3 minimum prefix/suffix length)
LanguageHyphenator englishHyphenator(hyphenation::en_patterns, isLatinLetter, toLowerLatin, 3, 3);
LanguageHyphenator frenchHyphenator(hyphenation::fr_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator germanHyphenator(hyphenation::de_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator russianHyphenator(hyphenation::ru_patterns, isCyrillicLetter, toLowerCyrillic);
LanguageHyphenator spanishHyphenator(hyphenation::es_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator italianHyphenator(hyphenation::it_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator swedishHyphenator(hyphenation::sv_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator ukrainianHyphenator(hyphenation::uk_patterns, isCyrillicLetter, toLowerCyrillic);
LanguageHyphenator polishHyphenator(hyphenation::pl_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator finnishHyphenator(hyphenation::fi_patterns, isLatinLetter, toLowerLatin);

using EntryArray = std::array<LanguageEntry, 10>;

const EntryArray& entries() {
  static const EntryArray kEntries = {{{"english", "en", &englishHyphenator},
                                       {"french", "fr", &frenchHyphenator},
                                       {"german", "de", &germanHyphenator},
                                       {"russian", "ru", &russianHyphenator},
                                       {"spanish", "es", &spanishHyphenator},
                                       {"italian", "it", &italianHyphenator},
                                       {"polish", "pl", &polishHyphenator},
                                       {"swedish", "sv", &swedishHyphenator},
                                       {"ukrainian", "uk", &ukrainianHyphenator},
                                       {"finnish", "fi", &finnishHyphenator}}};
  return kEntries;
}

}  // namespace

const LanguageHyphenator* getLanguageHyphenatorForPrimaryTag(const std::string& primaryTag) {
  const auto& allEntries = entries();
  const auto it = std::find_if(allEntries.begin(), allEntries.end(),
                               [&primaryTag](const LanguageEntry& entry) { return primaryTag == entry.primaryTag; });
  return (it != allEntries.end()) ? it->hyphenator : nullptr;
}

LanguageEntryView getLanguageEntries() {
  const auto& allEntries = entries();
  return LanguageEntryView{allEntries.data(), allEntries.size()};
}
