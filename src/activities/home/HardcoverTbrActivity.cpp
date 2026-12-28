#include "HardcoverTbrActivity.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <WiFi.h>
#include <esp_task_wdt.h>

#include <cstdio>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "activities/RenderLock.h"
#include "activities/home/LibraryScan.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/reader/TlsFramebufferBorrow.h"
#include "components/UITheme.h"
#include "fontIds.h"

void HardcoverTbrActivity::onEnter() {
  Activity::onEnter();
  state = State::Preparing;  // the first loop() pass does the work
}

void HardcoverTbrActivity::onExit() {
  Activity::onExit();
  WiFi.disconnect(false);
  delay(100);
  WiFi.mode(WIFI_OFF);
}

void HardcoverTbrActivity::fail(const char* message) {
  {
    RenderLock lock(*this);
    failMessage = message;
    state = State::Failed;
  }
  requestUpdate();
}

void HardcoverTbrActivity::prepare() {
  requestUpdateAndWait();
  // Before WiFi: on the C3 the index's sort buffer and the radio do not fit together. Only new
  // books are read when the card changed since the Library was last open.
  if (!LibraryScan::indexIsCurrent()) {
    library::BuildCallbacks hooks;
    // Polled throughout: a first scan of a large card can outlast the loop watchdog.
    hooks.cancelRequested = [](void*) {
      esp_task_wdt_reset();
      return false;
    };
    LibraryScan::refreshIndex(&hooks);
  }
  if (!sync.prepare()) {  // an index one scan out of date still serves
    fail(tr(STR_TBR_SYNC_NO_LIBRARY));
    return;
  }
  state = State::Connecting;
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) {
                           if (result.isCancelled) {
                             finish();  // left the network list, which reports failures itself
                             return;
                           }
                           // Glyph cache re-warms on the next paint; TLS wants the heap now.
                           if (auto* fcm = renderer.getFontCacheManager()) fcm->clearCache();
                           state = State::Fetching;
                         });
}

void HardcoverTbrActivity::fetch() {
  requestUpdateAndWait();
  HardcoverSyncClient::Error err;
  {
    // Nothing may render until this ends; see HardcoverPushActivity::pushAll().
    TlsFramebufferBorrow borrow(renderer);
    err = sync.fetch();
  }
  switch (err) {
    case HardcoverSyncClient::OK:
      break;
    case HardcoverSyncClient::RATE_LIMITED:
      fail(tr(STR_HARDCOVER_RATE_LIMITED));
      return;
    case HardcoverSyncClient::NO_TOKEN:
    case HardcoverSyncClient::AUTH_FAILED:
      fail(tr(STR_HARDCOVER_TOKEN_REJECTED));
      return;
    case HardcoverSyncClient::NETWORK_ERROR:
    case HardcoverSyncClient::SERVER_ERROR:
    case HardcoverSyncClient::JSON_ERROR:
    case HardcoverSyncClient::NOT_FOUND:
      fail(tr(STR_HARDCOVER_NETWORK_FAILED));
      return;
  }
  if (!sync.apply()) {
    fail(tr(STR_TBR_SAVE_FAILED));
    return;
  }
  {
    RenderLock lock(*this);
    state = State::Done;
  }
  requestUpdate();
}

void HardcoverTbrActivity::loop() {
  switch (state) {
    case State::Preparing:
      prepare();
      return;
    case State::Fetching:
      fetch();
      return;
    case State::Connecting:
      return;
    case State::Done:
    case State::Failed:
      // On the release: the list underneath opens a book on the release of Confirm.
      if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
          mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        finish();
      }
      return;
  }
}

void HardcoverTbrActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID) + 10;
  int y = renderer.getScreenHeight() / 2 - 2 * lineHeight;
  char line[96];
  const auto text = [&](const char* message, const bool bold = false) {
    renderer.drawCenteredText(UI_10_FONT_ID, y, message, true, bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
    y += lineHeight;
  };
  // One line per count that is not zero.
  const auto count = [&](const char* format, const unsigned value) {
    if (value == 0) return;
    snprintf(line, sizeof(line), format, value);
    text(line);
  };

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight}, tr(STR_TBR));

  switch (state) {
    case State::Preparing:
      text(tr(STR_LIBRARY_SCANNING), true);
      text(tr(STR_DOWNLOAD_WAIT));
      break;
    case State::Connecting:
      break;
    case State::Fetching:
      text(tr(STR_HARDCOVER_WORKING), true);
      text(tr(STR_DOWNLOAD_WAIT));
      break;
    case State::Done: {
      const HardcoverTbr::Counts& c = sync.counts();
      if (c.wanted == 0) {
        text(tr(STR_TBR_SYNC_EMPTY), true);
        break;
      }
      snprintf(line, sizeof(line), tr(STR_TBR_SYNC_ADDED_FORMAT), static_cast<unsigned>(c.added));
      text(line, true);
      count(tr(STR_TBR_SYNC_LISTED_FORMAT), c.listed);
      count(tr(STR_TBR_SYNC_FINISHED_FORMAT), c.finished);
      count(tr(STR_TBR_SYNC_MISSING_FORMAT), c.wanted - c.onCard);
      if (c.listFull) text(tr(STR_TBR_FULL));
      break;
    }
    case State::Failed:
      text(failMessage ? failMessage : tr(STR_HARDCOVER_NETWORK_FAILED), true);
      break;
  }

  const auto labels = mappedInput.mapLabels(isWorking() ? "" : tr(STR_BACK), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  if (SETTINGS.darkMode) renderer.invertScreen();
  // Rails off for the blocking request, as in HardcoverPushActivity.
  renderer.displayBuffer(HalDisplay::FAST_REFRESH, /*powerOffAfter=*/state == State::Fetching);
}
