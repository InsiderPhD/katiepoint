#include "ReaderMargins.h"

#include <GfxRenderer.h>
#include <HalGPIO.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "components/UITheme.h"

ReaderMargins computeReaderMargins(const GfxRenderer& renderer, const bool autoPageTurn) {
  ReaderMargins margins;
  renderer.getOrientedViewableTRBL(&margins.top, &margins.right, &margins.bottom, &margins.left);
  // The top status bar takes the top edge the same way the bottom bar takes
  // the bottom one. Its height is 0 until something is placed on it, so the
  // viewport (and with it the section-cache key) is unchanged for everyone else.
  const uint8_t topStatusBarHeight = UITheme::getTopStatusBarHeight();
  margins.top += std::max(SETTINGS.screenMargin, topStatusBarHeight);
  margins.left += SETTINGS.screenMargin;
  margins.right += SETTINGS.screenMargin;

  const uint8_t statusBarHeight = UITheme::getInstance().getStatusBarHeight();

  // reserves space for automatic page turn indicator when no status bar or progress bar only
  if (autoPageTurn && (statusBarHeight == 0 || statusBarHeight == UITheme::getInstance().getProgressBarHeight())) {
    margins.bottom +=
        std::max(SETTINGS.screenMargin, static_cast<uint8_t>(statusBarHeight + UITheme::getStatusBarTextLaneHeight()));
  } else {
    margins.bottom += std::max(SETTINGS.screenMargin, statusBarHeight);
  }

  // Status bars hidden via READER_ACTION_HIDE_STATUS_BAR: pagination must not
  // change (top+bottom sum — and therefore the viewport/section-cache key —
  // stays identical), so move half the difference between the strips the two
  // bars would have used from the larger margin to the smaller, re-centring
  // the text block in the freed space. With no top bar this is the classic
  // "half the bottom strip moves up".
  if (SETTINGS.statusBarHidden) {
    const int bottomExtra = std::max(0, static_cast<int>(statusBarHeight) - SETTINGS.screenMargin);
    const int topExtra = std::max(0, static_cast<int>(topStatusBarHeight) - SETTINGS.screenMargin);
    const int shift = (bottomExtra - topExtra) / 2;
    margins.top += shift;
    margins.bottom -= shift;
  }

  // Reserve space for the button-hint widgets so text never runs under them. The widgets
  // always draw in portrait coords (forced), so the front hint bar sits on the physical
  // portrait-bottom edge and the side boxes on the portrait-right edge (and portrait-left
  // on X3). Map those physical edges to the current reading orientation and pad there.
  // This shrinks the viewport, which is part of the section cache key, so toggling the
  // hints reflows the chapter automatically (unless the text margins already cover them).
  if (SETTINGS.showButtonHints != CrossPointSettings::BUTTON_HINTS_OFF) {
    const auto& metrics = UITheme::getInstance().getMetrics();
#if FREEINK_CAP_TOUCH
    // The reader draws no front hint bar on the X4 Pro (no front buttons, and
    // the strip belongs to the Full Touch action bar on the menu screens), so
    // it reserves nothing for one. See renderButtonHints().
    const int frontReserve = 0;
#else
    const int frontReserve = metrics.buttonHintsHeight;  // front hint bar thickness
#endif
    const int sideReserve = metrics.sideButtonHintsWidth + 6;  // side/power box strip
    // Front-only modes draw just the front-button bar, so only it needs reserved space.
    const bool sideHints = !CrossPointSettings::buttonHintsFrontOnly(SETTINGS.showButtonHints);
    // X3 and X4 Pro draw a side box on BOTH portrait edges (one key per side);
    // the X4 stacks both boxes on the portrait-right edge only.
    const bool splitSide = gpio.sideKeysAreLeftRight();
    const bool powerOnTop = gpio.powerKeyOnTopEdge();  // X3, EEGO A4
    // Collect each edge's hint strip first, then let it overlap the plain text margin
    // there: a margin already wider than the hints holds them, no extra padding.
    int hintTop = 0, hintRight = 0, hintBottom = 0, hintLeft = 0;
    switch (SETTINGS.orientation) {
      case CrossPointSettings::PORTRAIT:
        hintBottom += frontReserve;
        if (sideHints) {
          hintRight += sideReserve;
          if (splitSide) hintLeft += sideReserve;
        }
        break;
      case CrossPointSettings::INVERTED:
        hintTop += frontReserve;
        if (sideHints) {
          hintLeft += sideReserve;
          if (splitSide) hintRight += sideReserve;
        }
        break;
      case CrossPointSettings::LANDSCAPE_CW:
        hintLeft += frontReserve;
        if (sideHints) {
          hintBottom += sideReserve;
          if (splitSide) hintTop += sideReserve;
        }
        break;
      case CrossPointSettings::LANDSCAPE_CCW:
        hintRight += frontReserve - 10;  // trimmed: front bar sits flush to the right bezel
        if (sideHints) {
          hintTop += sideReserve;
          if (splitSide) hintBottom += sideReserve - 12;  // trimmed: left-edge box reserve
          // A top-edge Power-button hint (X3, EEGO A4) maps to the left edge in landscape
          // CCW. The X4 Pro's power hint stays on the portrait-right edge, covered by the
          // base reserve.
          if (powerOnTop) hintLeft += sideReserve;
        }
        break;
    }
    // Only the text-margin part of an edge can hold a hint. Left/right carry just the
    // margin; top/bottom only when no status bar draws there (else the bar owns that
    // strip, and the hint still stacks on top of it as before).
    const int margin = SETTINGS.screenMargin;
    const int topSlack = topStatusBarHeight == 0 ? margin : 0;
    const int bottomSlack = (statusBarHeight == 0 && !autoPageTurn) ? margin : 0;
    margins.top += std::max(0, hintTop - topSlack);
    margins.right += std::max(0, hintRight - margin);
    margins.bottom += std::max(0, hintBottom - bottomSlack);
    margins.left += std::max(0, hintLeft - margin);
  }
  return margins;
}
