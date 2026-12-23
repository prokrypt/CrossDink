#pragma once

// Rollback of a firmware that does not start. Arduino would accept a new image
// before setup() runs; this waits until main.cpp has seen it work.
namespace pending_firmware_boot {
// The bootloader started this image for the first time and still waits for confirm().
bool pending();
void confirm();
// Called when another image was selected for the next boot.
void noteSwitch();
// True once if the bootloader gave up on that image and returned to this one. Reads flash: not before the first frame.
bool takeRolledBack();
}  // namespace pending_firmware_boot
