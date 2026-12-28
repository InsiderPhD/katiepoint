#pragma once

#include "activities/Activity.h"
#include "util/HardcoverTbr.h"

// Saved > To Be Read > Sync: adds the Hardcover "Want to Read" books on this card to the list
// (HardcoverTbr), then says what it did.
//
// Flow: bring the Library index up to date -> WiFi selection -> ask Hardcover -> summary. As in
// HardcoverPushActivity, each blocking step runs inside one loop() pass behind a static frame,
// and the request runs with the framebuffer lent to TLS.
class HardcoverTbrActivity final : public Activity {
 public:
  HardcoverTbrActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("HardcoverTbr", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return isWorking(); }
  bool skipLoopDelay() override { return isWorking(); }

 private:
  enum class State : uint8_t { Preparing, Connecting, Fetching, Done, Failed };

  State state = State::Preparing;
  HardcoverTbr sync;
  const char* failMessage = nullptr;  // translated; read in Failed

  bool isWorking() const { return state == State::Preparing || state == State::Fetching; }
  void prepare();
  void fetch();
  void fail(const char* message);
};
