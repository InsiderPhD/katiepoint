#include "DefinitionSummary.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace {

struct Kind {
  const char* tag;   // as a dictionary writes it, lower case, without the dot
  const char* name;  // as shown
};
constexpr Kind KINDS[] = {
    {"noun", "noun"},
    {"n", "noun"},
    {"adjective", "adjective"},
    {"adj", "adjective"},
    {"a", "adjective"},
    {"verb", "verb"},
    {"v", "verb"},
    {"vt", "verb"},
    {"vi", "verb"},
    {"adverb", "adverb"},
    {"adv", "adverb"},
    {"preposition", "preposition"},
    {"prep", "preposition"},
    {"conjunction", "conjunction"},
    {"conj", "conjunction"},
    {"interjection", "interjection"},
    {"interj", "interjection"},
    {"intj", "interjection"},
    {"pronoun", "pronoun"},
    {"pron", "pronoun"},
    {"phrase", "phrase"},
    {"name", "name"},
    {"proverb", "proverb"},
    {"prefix", "prefix"},
    {"suffix", "suffix"},
    {"idiom", "idiom"},
};

bool isSpace(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
bool isDigit(const char c) { return c >= '0' && c <= '9'; }
char lower(const char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

const char* kindName(const std::string& s, const size_t from, const size_t to) {
  for (const Kind& kind : KINDS) {
    if (strlen(kind.tag) != to - from) continue;
    size_t i = 0;
    while (i < to - from && lower(s[from + i]) == kind.tag[i]) i++;
    if (i == to - from) return kind.name;
  }
  return nullptr;
}

size_t skipSpaces(const std::string& s, size_t pos) {
  while (pos < s.size() && isSpace(s[pos])) pos++;
  return pos;
}

// Past "1. " / "12) " at pos, or pos itself when there is no such number.
size_t skipNumber(const std::string& s, const size_t pos) {
  size_t p = pos;
  while (p < s.size() && isDigit(s[p])) p++;
  if (p == pos || p - pos > 2 || p + 1 >= s.size()) return pos;
  if ((s[p] != '.' && s[p] != ')') || !isSpace(s[p + 1])) return pos;
  return skipSpaces(s, p + 1);
}

// The word itself at pos, and what follows it up to a letter or an opening
// bracket's content: returns the position after the word, or pos.
size_t skipWord(const std::string& s, const size_t pos, const std::string& word) {
  // Webster files inflected forms under the base word's entry ("Tying" opens
  // "Tie \\Tie\\, v. t."): whatever stands before the pronunciation is the word.
  const size_t line = std::min(s.find('\n', pos), s.size());
  const size_t sound = s.find('\\', pos);
  if (sound != std::string::npos && sound < line) return sound;
  if (word.empty() || s.size() - pos < word.size()) return pos;
  for (size_t i = 0; i < word.size(); i++) {
    if (lower(s[pos + i]) != lower(word[i])) return pos;
  }
  const size_t end = pos + word.size();
  // "run" is not the start of "running".
  if (end < s.size() && std::isalnum(static_cast<unsigned char>(s[end]))) return pos;
  return end;
}

// A word-kind tag at pos: "(adj)", "adj.", "n.". A bare tag needs its dot or
// brackets, or "a gentle sadness" would read as an adjective tag. Returns the
// position after it, or pos.
size_t readKind(const std::string& s, const size_t pos, std::string& kind) {
  size_t p = pos;
  while (p < s.size() && (isSpace(s[p]) || s[p] == ',')) p++;
  const bool bracket = p < s.size() && (s[p] == '(' || s[p] == '[');
  if (bracket) p++;
  const size_t from = p;
  while (p < s.size() && std::isalpha(static_cast<unsigned char>(s[p]))) p++;
  const char* name = kindName(s, from, p);
  if (name == nullptr || p >= s.size()) return pos;
  if (s[p] == '.') {
    p++;
  } else if (!bracket) {
    return pos;
  }
  if (bracket) {
    if (p >= s.size() || (s[p] != ')' && s[p] != ']')) return pos;
    p++;
  }
  if (kind.empty()) kind = name;
  return p;
}

// Webster 1913 prints its header as: Word \Pro*nounce\ (sound), n. [origin].
// Returns the position after the closing backslash, or pos.
size_t skipPronunciation(const std::string& s, const size_t pos) {
  const size_t open = skipSpaces(s, pos);
  if (open >= s.size() || s[open] != '\\') return pos;
  const size_t close = s.find('\\', open + 1);
  if (close == std::string::npos) return pos;
  size_t p = skipSpaces(s, close + 1);
  if (p < s.size() && s[p] == '(') {
    const size_t end = s.find(')', p);
    if (end != std::string::npos) p = end + 1;
  }
  return p;
}

// Past any "[...]" right after a header (an etymology, which may run over
// several lines).
size_t skipBrackets(const std::string& s, const size_t pos) {
  size_t p = pos;
  // "v. t.", "n. pl.": the rest of a longer tag.
  while (true) {
    const size_t start = skipSpaces(s, p);
    size_t q = start;
    while (q < s.size() && std::islower(static_cast<unsigned char>(s[q]))) q++;
    if (q == start || q - start > 2 || q >= s.size() || s[q] != '.') break;
    p = q + 1;
  }
  while (true) {
    const size_t open = skipSpaces(s, p);
    if (open >= s.size() || s[open] != '[') return p;
    size_t depth = 0;
    size_t q = open;
    for (; q < s.size(); q++) {
      if (s[q] == '[') depth++;
      if (s[q] == ']' && --depth == 0) break;
    }
    if (q >= s.size()) return p;
    p = q + 1;
  }
}

// The text of the first numbered sense of the entry pos is in, or pos when its
// senses are not numbered. What stands before the number is still header: a
// plural, an unknown "(kind)".
size_t firstNumberedSense(const std::string& s, const size_t pos) {
  size_t line = skipSpaces(s, pos);
  while (line < s.size()) {
    const size_t start = std::min(s.find_first_not_of(" \t\r", line), s.size());
    if (start < s.size() && s[start] == '\n') break;  // blank line: the next entry
    const size_t sense = skipNumber(s, start);
    if (sense != start) return sense;
    const size_t next = s.find('\n', start);
    if (next == std::string::npos) break;
    line = next + 1;
  }
  return pos;
}

// Where the sense that starts at pos ends: a blank line, or a line that starts
// with a number.
size_t senseEnd(const std::string& s, const size_t pos) {
  for (size_t i = pos; i < s.size(); i++) {
    if (s[i] != '\n') continue;
    size_t next = i + 1;
    while (next < s.size() && (s[next] == ' ' || s[next] == '\t' || s[next] == '\r')) next++;
    if (next >= s.size() || s[next] == '\n' || skipNumber(s, next) != next) return i;
  }
  return s.size();
}

void cutToFit(std::string& s, const size_t maxBytes) {
  static constexpr char ELLIPSIS[] = "\xE2\x80\xA6";
  constexpr size_t ELLIPSIS_LEN = sizeof(ELLIPSIS) - 1;
  if (s.size() <= maxBytes) return;
  if (maxBytes <= ELLIPSIS_LEN) {
    s.clear();
    return;
  }
  const size_t limit = maxBytes - ELLIPSIS_LEN;
  size_t cut = s.rfind(' ', limit);
  if (cut == std::string::npos || cut == 0) {
    // One long run without spaces (Chinese, Japanese): cut between characters.
    cut = limit;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) cut--;
  }
  while (cut > 0 && (s[cut - 1] == ' ' || s[cut - 1] == ',' || s[cut - 1] == ';')) cut--;
  s.resize(cut);
  s += ELLIPSIS;
}

}  // namespace

DefinitionSummary summarizeDefinition(const std::string& text, const std::string& word, const size_t maxBytes) {
  DefinitionSummary out;

  // Headers: the word, its pronunciation, kind and origin. Twice, because a
  // group of entries puts the headword on a label line above the entry's own.
  size_t pos = 0;
  for (int i = 0; i < 2; i++) {
    // The label line's marker (DICTIONARY_PLAIN_HEADWORD_MARKER) is a control byte.
    while (pos < text.size() && static_cast<unsigned char>(text[pos]) <= ' ') pos++;
    const size_t afterWord = skipWord(text, pos, word);
    if (afterWord == pos) break;
    pos = skipPronunciation(text, afterWord);
    const size_t afterKind = readKind(text, pos, out.kind);
    if (afterKind != pos) pos = skipBrackets(text, afterKind);
    while (pos < text.size() && (text[pos] == ':' || text[pos] == ',')) pos++;
  }
  pos = skipSpaces(text, pos);
  pos = readKind(text, pos, out.kind);
  // "; pl. -goes or -gos. [It. ...]": the plural, then the origin.
  if (pos < text.size() && text[pos] == ';') {
    const size_t next = text.find_first_of("[\n", pos);
    if (next != std::string::npos) pos = skipBrackets(text, next);
  }
  pos = firstNumberedSense(text, skipSpaces(text, pos));

  const size_t end = senseEnd(text, pos);
  out.definition.reserve(end - pos);
  for (size_t i = pos; i < end; i++) {
    const char c = text[i];
    if (c == '{' || c == '}') continue;  // Webster's cross-reference marks
    if (static_cast<unsigned char>(c) <= ' ') {
      if (!out.definition.empty() && out.definition.back() != ' ') out.definition.push_back(' ');
      // "--Shak.", "-- n. ...": who said it, or the next form of the word.
      if (!out.definition.empty() && text.compare(i + 1, 2, "--") == 0) break;
      continue;
    }
    out.definition.push_back(c);
  }
  // Wiktionary's sub-senses repeat their group first: "To move swiftly.; To
  // move quickly on two feet." The last part is the sense itself.
  const size_t group = out.definition.rfind(".; ");
  if (group != std::string::npos) out.definition.erase(0, group + 3);
  while (!out.definition.empty() && out.definition.back() == ' ') out.definition.pop_back();
  cutToFit(out.definition, maxBytes);
  return out;
}
