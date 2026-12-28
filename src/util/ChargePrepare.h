#pragma once

class GfxRenderer;

// Prepare Books While Charging (Settings > Sleep, off by default).
//
// Lays out the chapters of the unfinished recent books while the device sleeps
// on the charger, so opening them and crossing into a new chapter later finds a
// finished cache instead of "Indexing". The shape of CrossInk's
// ChargingBookPreparation; the implementation is ours.
//
// Runs on the loop task with the sleep screen up and no activity drawing: it
// lends the framebuffer to the inflate, so the caller must have finished with
// the frame. Nothing is painted; the panel keeps the sleep screen.
namespace ChargePrepare {

enum class Result : unsigned char {
  Done,          // everything is prepared, or nothing (more) can be: go to sleep
  Unplugged,     // the cable came out: go to sleep
  PowerPressed,  // the user wants the device back: wake up
};

// The setting is on and the device has external power.
bool shouldRun();

Result run(GfxRenderer& renderer);

}  // namespace ChargePrepare
