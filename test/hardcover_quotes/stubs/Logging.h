#pragma once

#include <cstdio>
#include <cstdlib>

// HC_TEST_LOG=1 shows the client's log.
#define FAKE_LOG(...)                    \
  do {                                   \
    if (std::getenv("HC_TEST_LOG")) {    \
      std::fprintf(stderr, __VA_ARGS__); \
      std::fputc('\n', stderr);          \
    }                                    \
  } while (0)
#define LOG_DBG(tag, ...) FAKE_LOG(tag " " __VA_ARGS__)
#define LOG_INF(tag, ...) FAKE_LOG(tag " " __VA_ARGS__)
#define LOG_ERR(tag, ...) FAKE_LOG(tag " " __VA_ARGS__)
