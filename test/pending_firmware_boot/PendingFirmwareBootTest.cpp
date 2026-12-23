#include <esp_ota_ops.h>
#include <gtest/gtest.h>
#include <nvs.h>

#include "PendingFirmwareBoot.h"

extern "C" bool verifyRollbackLater();

namespace {
const esp_partition_t slot{};
const esp_partition_t otherSlot{};
esp_ota_img_states_t otherState;
int storedNote;  // -1: never written
int noteWrites;
bool hasRunning;
esp_ota_img_states_t state;
esp_err_t readResult;
esp_err_t acceptResult;
int accepts;

class PendingFirmwareBoot : public testing::Test {
 protected:
  void SetUp() override {
    hasRunning = true;
    state = ESP_OTA_IMG_PENDING_VERIFY;
    readResult = acceptResult = ESP_OK;
    accepts = 0;
    otherState = ESP_OTA_IMG_VALID;
    storedNote = -1;
    noteWrites = 0;
  }
};

TEST_F(PendingFirmwareBoot, OtherStatesNeedNoConfirmation) {
  for (const auto settled :
       {ESP_OTA_IMG_NEW, ESP_OTA_IMG_VALID, ESP_OTA_IMG_INVALID, ESP_OTA_IMG_ABORTED, ESP_OTA_IMG_UNDEFINED}) {
    state = settled;
    EXPECT_FALSE(verifyRollbackLater());
    EXPECT_FALSE(pending_firmware_boot::pending());
    pending_firmware_boot::confirm();
  }
  EXPECT_EQ(accepts, 0);
}

TEST_F(PendingFirmwareBoot, UnreadableStateIsNeitherAcceptedByArduinoNorPending) {
  hasRunning = false;
  EXPECT_TRUE(verifyRollbackLater());
  EXPECT_FALSE(pending_firmware_boot::pending());
  hasRunning = true;
  readResult = -1;
  EXPECT_TRUE(verifyRollbackLater());
  EXPECT_FALSE(pending_firmware_boot::pending());
}

TEST_F(PendingFirmwareBoot, NewImageIsAcceptedOnceOnConfirm) {
  EXPECT_TRUE(verifyRollbackLater());
  EXPECT_TRUE(pending_firmware_boot::pending());
  EXPECT_EQ(accepts, 0);
  pending_firmware_boot::confirm();
  pending_firmware_boot::confirm();
  EXPECT_EQ(accepts, 1);
  EXPECT_FALSE(pending_firmware_boot::pending());
}

TEST_F(PendingFirmwareBoot, FailedConfirmIsNotRetried) {
  EXPECT_TRUE(verifyRollbackLater());
  acceptResult = -1;
  pending_firmware_boot::confirm();
  pending_firmware_boot::confirm();
  EXPECT_EQ(accepts, 1);
}

TEST_F(PendingFirmwareBoot, RollbackIsReportedOncePerSwitch) {
  otherState = ESP_OTA_IMG_ABORTED;
  EXPECT_FALSE(pending_firmware_boot::takeRolledBack());  // an old rollback, no switch since
  for (int update = 0; update < 2; ++update) {            // the same image flashed again fails again
    pending_firmware_boot::noteSwitch();
    EXPECT_TRUE(pending_firmware_boot::takeRolledBack());
    EXPECT_FALSE(pending_firmware_boot::takeRolledBack());
  }
}

TEST_F(PendingFirmwareBoot, UpdateThatRunsReportsNothingAndKeepsTheNote) {
  pending_firmware_boot::noteSwitch();
  EXPECT_FALSE(pending_firmware_boot::takeRolledBack());  // the new image itself, before it may still fail
  pending_firmware_boot::noteSwitch();
  EXPECT_EQ(noteWrites, 1);
  otherState = ESP_OTA_IMG_ABORTED;
  EXPECT_TRUE(pending_firmware_boot::takeRolledBack());
}
}  // namespace

const esp_partition_t* esp_ota_get_running_partition() { return hasRunning ? &slot : nullptr; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t* partition, esp_ota_img_states_t* out) {
  if (partition == &otherSlot) {
    *out = otherState;
    return ESP_OK;
  }
  EXPECT_EQ(partition, &slot);
  *out = state;
  return readResult;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback() {
  ++accepts;
  return acceptResult;
}
const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) { return &otherSlot; }
esp_err_t nvs_open(const char*, nvs_open_mode_t mode, nvs_handle_t*) {
  return mode == NVS_READONLY && storedNote < 0 ? -1 : ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t, const char*, uint8_t* value) {
  *value = static_cast<uint8_t>(storedNote);
  return ESP_OK;
}
esp_err_t nvs_set_u8(nvs_handle_t, const char*, uint8_t value) {
  storedNote = value;
  ++noteWrites;
  return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}
