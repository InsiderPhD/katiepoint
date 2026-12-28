#pragma once

class GfxRenderer;

// The space around an EPUB page's text block under the current SETTINGS and
// renderer orientation: bezel, text margin, status bars and button hints.
//
// The viewport left inside it is part of the section cache key, so everything
// that lays a chapter out (the open book, and ChargePrepare while the device
// sleeps on the charger) must get it from here or its caches are never used.
struct ReaderMargins {
  int top = 0;
  int right = 0;
  int bottom = 0;
  int left = 0;
};

// autoPageTurn: the auto page turn indicator is on, which reserves its strip.
ReaderMargins computeReaderMargins(const GfxRenderer& renderer, bool autoPageTurn);
