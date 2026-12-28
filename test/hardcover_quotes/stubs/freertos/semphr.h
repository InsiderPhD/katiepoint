#pragma once
#include <cassert>
#include <cstdint>

// Single-threaded: taking it twice is the deadlock it would be on the device.
struct FakeMutex {
  bool taken = false;
};
using SemaphoreHandle_t = FakeMutex*;
inline SemaphoreHandle_t xSemaphoreCreateMutex() { return new FakeMutex; }
inline void xSemaphoreTake(SemaphoreHandle_t m, uint32_t) {
  assert(!m->taken);
  m->taken = true;
}
inline void xSemaphoreGive(SemaphoreHandle_t m) { m->taken = false; }
