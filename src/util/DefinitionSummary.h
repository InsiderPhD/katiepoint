#pragma once

#include <cstddef>
#include <string>

// The first sense of a plain-text dictionary entry, short enough for one text
// element of a sleep theme. Pure string work, no device dependencies (host
// test: test/run_definition_summary_test.sh).
struct DefinitionSummary {
  std::string kind;        // "noun", "adjective", ...; empty when the entry names none
  std::string definition;  // one line; empty when the entry has nothing usable
};

// text is an entry as the dictionary stores it (or after htmlToPlainText()),
// word the headword it was found under. A definition longer than maxBytes is cut
// at a word and ends in an ellipsis, still within maxBytes.
DefinitionSummary summarizeDefinition(const std::string& text, const std::string& word, size_t maxBytes);
