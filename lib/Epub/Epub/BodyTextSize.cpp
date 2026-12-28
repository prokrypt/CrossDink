#include <Arduino.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <Print.h>

#include <algorithm>
#include <cstring>
#include <mutex>

#include "../Epub.h"
#include "EpubBodyTextSize.h"
#include "css/CssParser.h"
#include "parsers/ChapterHtmlSlimParser.h"

namespace {
// Raise with any change that measures a different size, together with the section cache version.
constexpr uint32_t RECORD_MAGIC = 0x42545300;  // "BTS", version 0
constexpr size_t SHORT_SAMPLE_BYTES = 8192;
constexpr size_t LONG_SAMPLE_BYTES = 65536;

struct Record {
  uint32_t magic = RECORD_MAGIC;
  uint32_t cssVersion = CssParser::CSS_CACHE_VERSION;
  std::array<uint16_t, EpubBodyTextSize::LOOKUPS> scales{256, 256};
};
static_assert(sizeof(Record) == 12);

// The render task and the next-chapter worker may start building at once.
std::mutex measureMutex;

bool loadRecord(const std::string& path, Record& out) {
  FsFile file;
  if (!Storage.exists(path.c_str()) || !Storage.openFileForRead("EBP", path, file)) return false;
  Record stored;
  const bool read = file.size() == sizeof(stored) && file.read(&stored, sizeof(stored)) == sizeof(stored);
  file.close();
  const Record current;
  if (!read || stored.magic != current.magic || stored.cssVersion != current.cssVersion ||
      !std::all_of(stored.scales.begin(), stored.scales.end(), [](const uint16_t scale) {
        return EpubBodyTextSize::size(scale) > 0 && EpubBodyTextSize::size(scale) <= 8 * 256;
      })) {
    return false;
  }
  out = stored;
  return true;
}

// Keeps the start of a chapter in PSRAM and then stops the inflate.
class Sample final : public Print {
 public:
  explicit Sample(const size_t limit) : limit(limit), bytes(makePsramByteBufferNoThrow(limit)) {}
  size_t write(const uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* source, const size_t length) override {
    const size_t wanted = std::min(length, limit - used);
    memcpy(bytes.get() + used, source, wanted);
    used += wanted;
    return wanted;
  }
  const size_t limit;
  const HeapByteBuffer bytes;
  size_t used = 0;
};
}  // namespace

uint16_t Epub::bodyTextScale(const EpubRenderMode mode) {
  // Light mode ignores the book's sizes. Protected books cannot stop an inflate early.
  if (mode == EpubRenderMode::Light || decryptor || !psramHeapAvailable()) return 256;
  if (!bodyTextMeasured_.load(std::memory_order_acquire)) {
    const std::lock_guard<std::mutex> lock(measureMutex);
    if (!bodyTextMeasured_.load(std::memory_order_relaxed)) {
      measureBodyTextScales();
      bodyTextMeasured_.store(true, std::memory_order_release);
    }
  }
  return bodyTextScales_[EpubBodyTextSize::lookup(mode)];
}

void Epub::measureBodyTextScales() {
  Record record;
  const std::string path = cachePath + "/body_text.bin";
  if (loadRecord(path, record)) {
    bodyTextScales_ = record.scales;
    return;
  }

  const uint32_t started = millis();
  const int spineCount = getSpineItemsCount();
  const size_t bookSize = getBookSize();
  bool measured = spineCount > 0 && bookSize > 0 && !optimizerChoseBodyTextSize();

  // Sample the middle of the book, away from front matter and notes. A normal size
  // there settles it; any other must be confirmed by another chapter.
  std::array<int, 3> chapters{-1, -1, -1};
  std::array<BodyTextSamples, EpubBodyTextSize::LOOKUPS> samples{};
  for (size_t position = 0; measured && position < chapters.size(); ++position) {
    constexpr uint8_t quarters[] = {2, 1, 3};
    const size_t target = bookSize / 4 * quarters[position];
    int low = 0, high = spineCount - 1;
    while (low < high) {
      const int middle = low + (high - low) / 2;
      if (getCumulativeSpineItemSize(middle) > target)
        high = middle;
      else
        low = middle + 1;
    }
    if (std::find(chapters.begin(), chapters.end(), low) != chapters.end()) continue;
    chapters[position] = low;
    EpubBodyTextSize size;
    bool reachedEnd = false;
    measured = sampleBodyText(low, SHORT_SAMPLE_BYTES, size, reachedEnd);
    if (measured && !reachedEnd && std::min(size.bytes[0], size.bytes[1]) < BodyTextSamples::minProseBytes) {
      measured = sampleBodyText(low, LONG_SAMPLE_BYTES, size, reachedEnd);
    }
    if (!measured) LOG_ERR("EBP", "Could not measure the book's text size in spine item %d", low);
    for (size_t i = 0; i < samples.size(); ++i) samples[i].add(size.scales[i], size.bytes[i]);
    if (samples[0].settled() && samples[1].settled()) break;
  }
  if (measured) {
    for (size_t i = 0; i < samples.size(); ++i) record.scales[i] = samples[i].result();
  }
  bodyTextScales_ = record.scales;
  LOG_DBG("EBP", "Book text size: %04x, Balanced %04x (%u ms)", static_cast<unsigned>(record.scales[0]),
          static_cast<unsigned>(record.scales[1]), static_cast<unsigned>(millis() - started));

  // Chapter layouts do not name the size they were built for, so the book keeps this
  // answer, also after a failure: a later one could differ from the cached chapters.
  FsFile file;
  if (!Storage.openFileForWrite("EBP", path, file)) return;
  const bool written = file.write(&record, sizeof(record)) == sizeof(record);
  if (!file.close() || !written) Storage.remove(path.c_str());
}

bool Epub::sampleBodyText(const int spineIndex, const size_t sampleBytes, EpubBodyTextSize& size,
                          bool& reachedEnd) const {
  Sample sample(sampleBytes);
  if (!sample.bytes) {
    LOG_ERR("EBP", "OOM: %u-byte text sample", static_cast<unsigned>(sampleBytes));
    return false;
  }
  const auto href = getSpineItem(spineIndex).href;
  if (href.empty() || !readItemContentsToStream(href, sample, 1024, /*allowEarlyStop=*/true)) return false;
  reachedEnd = sample.used < sample.limit;
  const std::string_view html(reinterpret_cast<const char*>(sample.bytes.get()), sample.used);
  const auto css = loadSampleCss(html, href);
  return css && ChapterHtmlSlimParser::measureBodyText(html, *css, size);
}
