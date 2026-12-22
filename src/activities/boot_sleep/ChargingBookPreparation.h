#pragma once

#include <cstdint>

class GfxRenderer;

// Prepare Books While Charging: with the reader asleep on external power, lays out the chapters of
// the open book, the recent books and one folder tree, so they open without an Indexing wait.
namespace ChargingBookPreparation {

enum class Result : uint8_t {
  Done,          // everything is prepared, or external power is gone
  PowerPressed,  // the user is waking the reader
};

// True when a folder is chosen and this device has the memory to lay out behind the sleep screen.
bool enabled();

// Needs the card mounted, settings loaded and the reader fonts registered. Blocks the main task,
// which watches the Power button and external power while a worker task lays out. Never draws.
Result run(GfxRenderer& renderer);

}  // namespace ChargingBookPreparation
