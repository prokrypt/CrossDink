#pragma once

// Rollback of a firmware that does not start. Arduino would accept a new image
// before setup() runs; this waits until main.cpp has seen it work.
namespace pending_firmware_boot {
// The bootloader started this image for the first time and still waits for confirm().
bool pending();
void confirm();
}  // namespace pending_firmware_boot
