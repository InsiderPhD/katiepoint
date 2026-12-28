#pragma once
#include <Arduino.h>
inline void vTaskDelay(const uint32_t ms) { fakeMillis += ms; }
