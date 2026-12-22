#include <esp_ota_ops.h>
#include <gtest/gtest.h>

#include "PendingFirmwareBoot.h"

extern "C" bool verifyRollbackLater();

namespace {
const esp_partition_t slot{};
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
}  // namespace

const esp_partition_t* esp_ota_get_running_partition() { return hasRunning ? &slot : nullptr; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t* partition, esp_ota_img_states_t* out) {
  EXPECT_EQ(partition, &slot);
  *out = state;
  return readResult;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback() {
  ++accepts;
  return acceptResult;
}
