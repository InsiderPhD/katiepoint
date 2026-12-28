#pragma once

#include <WString.h>

namespace obfuscation {
inline String obfuscateToBase64(const std::string& text) { return String(text.c_str()); }
inline std::string deobfuscateFromBase64(const char* text, bool* ok) {
  *ok = true;
  return text;
}
}  // namespace obfuscation
