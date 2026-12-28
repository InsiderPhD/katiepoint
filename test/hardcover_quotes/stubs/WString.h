#pragma once

#include <cctype>
#include <string>

// The parts of Arduino's String the Hardcover client and ArduinoJson use.
class String {
 public:
  String(const char* text = "") : value(text ? text : "") {}
  const char* c_str() const { return value.c_str(); }
  size_t length() const { return value.size(); }
  bool isEmpty() const { return value.empty(); }
  char operator[](const size_t i) const { return value[i]; }
  bool concat(const char* text) {
    value += text;
    return true;
  }
  bool concat(const char* text, const size_t n) {
    value.append(text, n);
    return true;
  }
  bool concat(const char c) {
    value += c;
    return true;
  }
  bool reserve(const size_t n) {
    value.reserve(n);
    return true;
  }
  void trim() {
    while (!value.empty() && isspace(static_cast<unsigned char>(value.back()))) value.pop_back();
    while (!value.empty() && isspace(static_cast<unsigned char>(value.front()))) value.erase(value.begin());
  }

  std::string value;
};

class StringSumHelper : public String {};
