#pragma once

#include <WString.h>

#include <cstdint>

inline uint32_t fakeMillis = 1;
inline uint32_t millis() { return fakeMillis; }

struct FakeEsp {
  uint32_t getFreeHeap() const { return 0; }
  uint32_t getMaxAllocHeap() const { return 0; }
};
inline FakeEsp ESP;
