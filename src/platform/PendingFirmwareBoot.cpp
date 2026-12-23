#include "PendingFirmwareBoot.h"

#ifndef SIMULATOR
#include <sdkconfig.h>
#endif

#if !defined(SIMULATOR) && defined(CONFIG_APP_ROLLBACK_ENABLE) && CONFIG_APP_ROLLBACK_ENABLE
#include <Logging.h>
#include <esp_ota_ops.h>
#include <nvs.h>

namespace {
constexpr char NVS_NAMESPACE[] = "fwboot";
constexpr char SWITCHED_KEY[] = "switched";
bool awaitingConfirm = false;

bool switched() {
  nvs_handle_t handle;
  if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) return false;  // never written yet
  uint8_t value = 0;
  const bool set = nvs_get_u8(handle, SWITCHED_KEY, &value) == ESP_OK && value != 0;
  nvs_close(handle);
  return set;
}

void setSwitched(const bool value) {
  nvs_handle_t handle;
  esp_err_t result = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
  if (result == ESP_OK) {
    result = nvs_set_u8(handle, SWITCHED_KEY, value ? 1 : 0);
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
  }
  if (result != ESP_OK) LOG_ERR("BOOT", "Firmware switch note not saved: %d", static_cast<int>(result));
}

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

void pending_firmware_boot::noteSwitch() {
  if (!switched()) setSwitched(true);
}

bool pending_firmware_boot::takeRolledBack() {
  if (!switched()) return false;
  // The note stays after an update that worked; the slot it left is never ABORTED then.
  const esp_partition_t* other = esp_ota_get_next_update_partition(nullptr);
  esp_ota_img_states_t state;
  if (!other || esp_ota_get_state_partition(other, &state) != ESP_OK || state != ESP_OTA_IMG_ABORTED) return false;
  setSwitched(false);
  LOG_ERR("BOOT", "New firmware did not start; rolled back to this one");
  return true;
}
#else
bool pending_firmware_boot::pending() { return false; }
void pending_firmware_boot::confirm() {}
void pending_firmware_boot::noteSwitch() {}
bool pending_firmware_boot::takeRolledBack() { return false; }
#endif
