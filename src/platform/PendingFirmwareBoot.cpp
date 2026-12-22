#include "PendingFirmwareBoot.h"

#ifndef SIMULATOR
#include <sdkconfig.h>
#endif

#if !defined(SIMULATOR) && defined(CONFIG_APP_ROLLBACK_ENABLE) && CONFIG_APP_ROLLBACK_ENABLE
#include <Logging.h>
#include <esp_ota_ops.h>

namespace {
bool awaitingConfirm = false;

bool readRunningState(esp_ota_img_states_t& state) {
  const esp_partition_t* running = esp_ota_get_running_partition();
  return running && esp_ota_get_state_partition(running, &state) == ESP_OK;
}
}  // namespace

// Overrides Arduino's weak hook, called from initArduino() before setup().
// A bootloader without rollback leaves no PENDING_VERIFY state, so nothing waits there.
extern "C" bool verifyRollbackLater() {
  esp_ota_img_states_t state;
  const bool known = readRunningState(state);
  awaitingConfirm = known && state == ESP_OTA_IMG_PENDING_VERIFY;
  // True for an unreadable state too: Arduino must not accept what it cannot read.
  return !known || awaitingConfirm;
}

bool pending_firmware_boot::pending() { return awaitingConfirm; }

void pending_firmware_boot::confirm() {
  if (!awaitingConfirm) return;
  awaitingConfirm = false;  // one attempt: never retry a flash write from the loop
  const esp_err_t result = esp_ota_mark_app_valid_cancel_rollback();
  if (result == ESP_OK) {
    LOG_INF("BOOT", "New firmware confirmed");
  } else {
    LOG_ERR("BOOT", "Could not confirm the new firmware: %d", static_cast<int>(result));
  }
}
#else
bool pending_firmware_boot::pending() { return false; }
void pending_firmware_boot::confirm() {}
#endif
