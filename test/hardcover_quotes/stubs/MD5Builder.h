#pragma once

#include <WString.h>

// Not MD5: the path itself is a good enough key for the in-memory card.
class MD5Builder {
 public:
  void begin() {}
  void add(const char* text) { value = text; }
  void calculate() {}
  String toString() const { return String(value.c_str()); }

 private:
  std::string value;
};
