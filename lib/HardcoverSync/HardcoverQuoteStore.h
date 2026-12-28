#pragma once

#include <cstddef>
#include <cstdint>

#include "HardcoverQuoteLog.h"

/**
 * The per-book list of highlights waiting for, or already on, Hardcover.
 *
 * File path: /.crosspoint/hardcover_<md5_of_epub_path>.quotes (docs/file-formats.md)
 *
 * Separate from the .json sidecar on purpose: a push holds that one in memory
 * for the length of its network calls and then writes it back, which would undo
 * a highlight queued by the reader meanwhile. Here every call reads, changes and
 * writes the file under one lock, so the reader and the background push can both
 * use it.
 */
class HardcoverQuoteStore {
 public:
  // Queue highlights by HardcoverQuoteLog::hashText. False when the list could
  // not be written; ones already waiting or sent are skipped, not an error.
  static bool queue(const char* epubPath, const uint32_t* hashes, size_t count);

  static bool hasPending(const char* epubPath);
  static size_t pending(const char* epubPath, uint32_t* out, size_t max);
  static HardcoverQuoteLog::Counts counts(const char* epubPath);

  // False when the change could not be written.
  static bool markSent(const char* epubPath, uint32_t hash);
  static bool putBack(const char* epubPath, uint32_t hash);
  static bool recordRefusal(const char* epubPath, uint32_t hash);
  static bool remove(const char* epubPath, uint32_t hash);
  static bool forgetSent(const char* epubPath);

  // The EPUB was renamed or moved. True when there was nothing to move.
  static bool movePath(const char* oldEpubPath, const char* newEpubPath);
};
