#include <GfxRenderer.h>
#include <HalStorage.h>
#include <JPEGDEC.h>
#include <JpegToFramebufferConverter.h>
#include <MemoryBudget.h>
#include <gtest/gtest.h>

#include <atomic>
#include <fstream>
#include <iterator>
#include <vector>

class JpegDecoderPolicyTest : public testing::Test {
 protected:
  void SetUp() override {
    fakeheap::reset();
    Storage.reset();
    Storage.put("image.jpg", {0xff, 0xd8, 0xff, 0xd9});
    jpegdec_test::reset();
  }

  void TearDown() override { EXPECT_TRUE(fakeheap::live.empty()); }
};

TEST_F(JpegDecoderPolicyTest, PsramFailureTakesFreshSafeInternalFallback) {
  fakeheap::internal.free = MemoryBudget::EPUB_INLINE_JPEG_MIN_FREE;
  fakeheap::internal.largest = MemoryBudget::EPUB_INLINE_JPEG_MIN_MAX_ALLOC;
  fakeheap::external.free = MemoryBudget::EPUB_PSRAM_RESERVE + sizeof(JPEGDEC);
  fakeheap::external.largest = sizeof(JPEGDEC);
  fakeheap::external.fail = 1;

  ImageDimensions dimensions{};
  EXPECT_TRUE(JpegToFramebufferConverter::getDimensionsStatic("image.jpg", dimensions));
  EXPECT_EQ(dimensions.width, jpegdec_test::width);
  EXPECT_EQ(dimensions.height, jpegdec_test::height);
  EXPECT_EQ(fakeheap::external.attempts, 1u);
  EXPECT_EQ(fakeheap::internal.attempts, 1u);
  EXPECT_EQ(jpegdec_test::closeCalls, 1);
  EXPECT_EQ(Storage.openHandles("image.jpg"), 0);
}

TEST_F(JpegDecoderPolicyTest, PsramFailureRejectsWhenFreshSnapshotLosesInternalFallback) {
  fakeheap::internal.free = MemoryBudget::EPUB_INLINE_JPEG_MIN_FREE;
  fakeheap::internal.largest = MemoryBudget::EPUB_INLINE_JPEG_MIN_MAX_ALLOC;
  fakeheap::external.free = MemoryBudget::EPUB_PSRAM_RESERVE + sizeof(JPEGDEC);
  fakeheap::external.largest = sizeof(JPEGDEC);
  fakeheap::external.fail = 1;
  fakeheap::reduceInternalFreeOnExternalFailure = MemoryBudget::IMAGE_DECODER_HEADROOM - 1;

  ImageDimensions dimensions{};
  EXPECT_FALSE(JpegToFramebufferConverter::getDimensionsStatic("image.jpg", dimensions));
  EXPECT_EQ(fakeheap::external.attempts, 1u);
  EXPECT_EQ(fakeheap::internal.attempts, 0u);
  EXPECT_EQ(jpegdec_test::closeCalls, 0);
  EXPECT_EQ(Storage.openHandles("image.jpg"), 0);
}

TEST_F(JpegDecoderPolicyTest, MalformedOpenClosesTakenFileExactlyOnce) {
  fakeheap::reset(false);
  jpegdec_test::openResult = 0;

  ImageDimensions dimensions{};
  EXPECT_FALSE(JpegToFramebufferConverter::getDimensionsStatic("image.jpg", dimensions));
  EXPECT_EQ(jpegdec_test::closeCalls, 1);
  EXPECT_EQ(Storage.openHandles("image.jpg"), 0);
}

TEST_F(JpegDecoderPolicyTest, DecodeFailureClosesTakenFileExactlyOnce) {
  fakeheap::reset(false);
  jpegdec_test::decodeResult = 0;
  GfxRenderer renderer;
  RenderConfig config{};
  config.maxWidth = 320;
  config.maxHeight = 240;
  JpegToFramebufferConverter converter;

  EXPECT_FALSE(converter.decodeToFramebuffer("image.jpg", renderer, config));
  EXPECT_EQ(jpegdec_test::closeCalls, 1);
  EXPECT_EQ(Storage.openHandles("image.jpg"), 0);
}

TEST_F(JpegDecoderPolicyTest, SuccessfulDecodeUsesPsramAndClosesTakenFileExactlyOnce) {
  fakeheap::internal.free = MemoryBudget::IMAGE_DECODER_HEADROOM;
  fakeheap::internal.largest = 1;
  fakeheap::external.free = MemoryBudget::EPUB_PSRAM_RESERVE + sizeof(JPEGDEC);
  fakeheap::external.largest = sizeof(JPEGDEC);
  GfxRenderer renderer;
  RenderConfig config{};
  config.maxWidth = 320;
  config.maxHeight = 240;
  JpegToFramebufferConverter converter;

  EXPECT_TRUE(converter.decodeToFramebuffer("image.jpg", renderer, config));
  EXPECT_EQ(fakeheap::external.attempts, 1u);
  EXPECT_EQ(fakeheap::internal.attempts, 0u);
  EXPECT_EQ(jpegdec_test::closeCalls, 1);
  EXPECT_EQ(Storage.openHandles("image.jpg"), 0);
}

TEST_F(JpegDecoderPolicyTest, DownsamplesWideChapterOrnamentWithoutPsram) {
  fakeheap::reset(false);
  jpegdec_test::width = 4638;
  jpegdec_test::height = 289;
  RenderConfig config{};
  config.useExactDimensions = true;
  config.maxWidth = 394;
  config.maxHeight = 25;
  GfxRenderer renderer;
  JpegToFramebufferConverter converter;

  ASSERT_TRUE(converter.decodeToFramebuffer("image.jpg", renderer, config));
  EXPECT_EQ(jpegdec_test::decodeOptions, JPEG_SCALE_EIGHTH);
  EXPECT_EQ(fakeheap::internal.attempts, 1u);
  EXPECT_EQ(Storage.openHandles("image.jpg"), 0);
}

TEST_F(JpegDecoderPolicyTest, RejectsWideJpegsOutsideDownsampleLimits) {
  GfxRenderer renderer;
  JpegToFramebufferConverter converter;
  RenderConfig config{};
  config.maxWidth = 394;
  config.maxHeight = 25;

  const auto expectRejected = [&](int width, int height) {
    jpegdec_test::width = width;
    jpegdec_test::height = height;
    EXPECT_FALSE(converter.decodeToFramebuffer("image.jpg", renderer, config)) << width << "x" << height;
    EXPECT_EQ(jpegdec_test::decodeOptions, -1);
    EXPECT_EQ(Storage.openHandles("image.jpg"), 0);
  };
  expectRejected(8193, 289);
  expectRejected(4638, 1400);  // Over the original source-pixel budget.
  config.maxWidth = 0;
  config.maxHeight = 0;
  expectRejected(4638, 289);  // Full-size decode.
}

class ProgressiveJpegPolicyTest : public JpegDecoderPolicyTest {
 protected:
  void SetUp() override {
    JpegDecoderPolicyTest::SetUp();
    fakeheap::internal.free = fakeheap::internal.largest = 256 * 1024;
    fakeheap::external.free = fakeheap::external.largest = 6 * 1024 * 1024;
    std::ifstream file(JPEG_FIXTURE_DIR "/luma-420.jpg", std::ios::binary);
    jpeg.assign(std::istreambuf_iterator<char>(file), {});
    ASSERT_FALSE(jpeg.empty());
    Storage.put("image.jpg", jpeg);
    jpegdec_test::type = JPEG_MODE_PROGRESSIVE;
    jpegdec_test::width = 24;
    jpegdec_test::height = 40;
    config.useExactDimensions = true;
    config.maxWidth = 24;
    config.maxHeight = 40;
  }

  bool decode() { return converter.decodeToFramebuffer("image.jpg", renderer, config); }

  std::vector<uint8_t> jpeg;
  std::atomic<bool> cancel{false};
  RenderConfig config{};
  GfxRenderer renderer;
  JpegToFramebufferConverter converter;
};

TEST_F(ProgressiveJpegPolicyTest, DetailJobDecodesEveryScan) {
  config.cancel = &cancel;
  config.allScans = true;
  EXPECT_TRUE(decode());
  EXPECT_EQ(jpegdec_test::decodeOptions, -1);  // JPEGDEC drew nothing
  EXPECT_EQ(Storage.openHandles("image.jpg"), 0);

  config.sourceData = jpeg.data();
  config.sourceSize = jpeg.size();
  EXPECT_TRUE(decode());
  EXPECT_EQ(jpegdec_test::decodeOptions, -1);
}

TEST_F(ProgressiveJpegPolicyTest, EverythingElseStaysOnTheFastDecode) {
  config.cancel = &cancel;
  EXPECT_TRUE(decode());
  EXPECT_EQ(jpegdec_test::decodeOptions, JPEG_SCALE_EIGHTH);
}

TEST_F(ProgressiveJpegPolicyTest, DamagedFileOrShortMemoryFallsBack) {
  config.cancel = &cancel;
  config.allScans = true;
  Storage.put("image.jpg", {jpeg.begin(), jpeg.begin() + jpeg.size() / 2});
  EXPECT_TRUE(decode());
  EXPECT_EQ(jpegdec_test::decodeOptions, JPEG_SCALE_EIGHTH);
  EXPECT_EQ(Storage.openHandles("image.jpg"), 0);

  Storage.put("image.jpg", jpeg);
  jpegdec_test::decodeOptions = -1;
  fakeheap::external.free = 1024 * 1024;
  EXPECT_TRUE(decode());
  EXPECT_EQ(jpegdec_test::decodeOptions, JPEG_SCALE_EIGHTH);
}

TEST_F(ProgressiveJpegPolicyTest, CancelStopsWithoutTheFallback) {
  config.cancel = &cancel;
  config.allScans = true;
  cancel = true;
  EXPECT_FALSE(decode());
  EXPECT_EQ(jpegdec_test::decodeOptions, -1);
  EXPECT_EQ(Storage.openHandles("image.jpg"), 0);
}
