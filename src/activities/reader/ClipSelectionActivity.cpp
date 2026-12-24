#include "ClipSelectionActivity.h"

#include <Arduino.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <MemoryBudget.h>
#include <Utf8.h>

#include <algorithm>
#include <cstring>
#include <utility>

#include "ClipSelectionPaging.h"
#include "ClippingStore.h"
#include "MappedInputManager.h"
#include "PageWordGeometry.h"
#include "ReaderRuling.h"
#include "ReaderUtils.h"
#include "activities/ActivityResult.h"
#include "clippings/ClipTextBuilder.h"
#include "clippings/ClippingPageMatcher.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/InputReleaseGuard.h"

namespace {

constexpr int CLIP_SELECTION_FALLBACK_FONT_ID = UI_12_FONT_ID;
constexpr unsigned long TOUCH_CLIP_HOLD_MS = 500;

struct ClipAdvanceCollector {
  static constexpr uint8_t STYLE_COUNT = 4;
  static constexpr uint16_t CODEPOINT_CAPACITY = 256;
  uint32_t codepoints[STYLE_COUNT][CODEPOINT_CAPACITY]{};
  uint16_t counts[STYLE_COUNT]{};
  uint8_t truncatedStyles = 0;
  std::string rtlTokenScratch;
  std::string rtlVisualScratch;

  bool addCodepoint(const uint8_t style, const uint32_t codepoint) {
    auto& count = counts[style];
    auto* bucket = codepoints[style];
    if (std::find(bucket, bucket + count, codepoint) != bucket + count) return false;
    if (count >= CODEPOINT_CAPACITY) {
      truncatedStyles |= static_cast<uint8_t>(1U << style);
      return true;
    }
    bucket[count++] = codepoint;
    return false;
  }

  bool addLogicalText(const uint8_t style, const char* text) {
    const auto* p = reinterpret_cast<const unsigned char*>(text);
    uint32_t codepoint = 0;
    while ((codepoint = utf8NextCodepoint(&p))) {
      if (addCodepoint(style, codepoint)) return true;
    }
    return false;
  }
};

bool hasVisibleWordText(const char* text) {
  text += hasEmSpacePrefix(text) ? 3 : 0;
  return text[strspn(text, " \t\r\n")] != '\0';
}

// Vector and string growth cannot report failure, so check first.
bool hasRoomFor(const size_t bytes) {
  static constexpr size_t HEADROOM = 16U * 1024U;
  const size_t largest = MemoryBudget::largestPoolSnapshot().maxAllocHeap;
  if (largest >= bytes + HEADROOM) return true;
  LOG_ERR("CLIP", "Low heap for clipping words (%u largest, need %u)", static_cast<unsigned>(largest),
          static_cast<unsigned>(bytes + HEADROOM));
  return false;
}

bool pageUsesButtonHintBand(GfxRenderer& renderer) {
  // Button hints occupy the physical portrait footer in every reader orientation.
  const auto originalOrientation = renderer.getOrientation();
  renderer.setOrientation(GfxRenderer::Portrait);
  const int screenWidth = renderer.getScreenWidth();
  const int screenHeight = renderer.getScreenHeight();
  const int hintTop = std::max(0, screenHeight - UITheme::getButtonHintsReserve(renderer));
  const bool foregroundBlack = ReaderUtils::readerForegroundBlack();
  bool hasInk = false;
  for (int y = hintTop; y < screenHeight && !hasInk; ++y) {
    for (int x = 0; x < screenWidth; ++x) {
      if (renderer.isPixelBlack(x, y) == foregroundBlack) {
        hasInk = true;
        break;
      }
    }
  }
  renderer.setOrientation(originalOrientation);
  return hasInk;
}

}  // namespace

ClipSelectionActivity::ClipSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const int fontId,
                                             Section& section, const int startPageInSection, const int marginTop,
                                             const int marginLeft, const DictionaryClippingRequest* dictionaryRequest,
                                             const bool ignoreInitialBackRelease)
    : Activity("ClipSelection", renderer, mappedInput),
      layoutFontId(fontId),
      renderFontId(fontId),
      section(section),
      startPageInSection(startPageInSection),
      marginTop(marginTop),
      marginLeft(marginLeft),
      hasDictionaryRequest(dictionaryRequest != nullptr),
      ignoreInitialBackRelease(ignoreInitialBackRelease),
      dictionaryRequest(dictionaryRequest ? *dictionaryRequest : DictionaryClippingRequest{}) {}

void ClipSelectionActivity::onEnter() {
  Activity::onEnter();
  // Clipping needs direct word selection even when touch is disabled for the
  // reader. onExit() restores the reader's configured touch state.
  mappedInput.setReaderTouchscreenOverride(true);
  ignoreInitialConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  ignoreInitialPowerRelease = mappedInput.isPressed(MappedInputManager::Button::Power);

  savedSectionPage = section.currentPage;
  if (hasDictionaryRequest) {
    while (loadedPageCount <= dictionaryRequest.lastPageOffset && loadMoreWords()) {
    }
    if (!finishDictionarySelection()) finishWithFailure(selectionError != nullptr);
    return;
  }

  if (!loadMoreWords()) {
    LOG_ERR("CLIP", "No words available for selection");
    if (selectionError) {
      finishWithFailure(true);
      return;
    }
    ActivityResult result;
    result.isCancelled = true;
    setResult(std::move(result));
    finish();
    return;
  }
  positionCursorAtInitialPageCenter();

  if (!switchToPage(wordStore.words.front().pageIdx)) {
    ActivityResult result;
    result.isCancelled = true;
    setResult(std::move(result));
    finish();
    return;
  }
  requestUpdate();
}

void ClipSelectionActivity::onExit() {
  mappedInput.setReaderTouchscreenOverride(false);
  section.currentPage = savedSectionPage;
  resetSavedBufferChunks();
  hasSavedBuffer = false;
  if (usingFallbackFont) {
    if (auto* fcm = renderer.getFontCacheManager()) {
      fcm->clearCache();
    }
  }
  Activity::onExit();
}

// A result without text makes the reader show why nothing was saved.
void ClipSelectionActivity::finishWithFailure(const bool memoryError) {
  ClippingResult failure;
  failure.memoryError = memoryError;
  setResult(std::move(failure));
  finish();
}

bool ClipSelectionActivity::handleHomeGesture() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
  return true;
}

void ClipSelectionActivity::allocateSavedBuffer() {
  savedBufferSize = renderer.getBufferSize();
  const size_t chunkCount = (savedBufferSize + BUFFER_CHUNK_SIZE - 1) / BUFFER_CHUNK_SIZE;
  savedBufferChunkCount = 0;

  if (chunkCount > savedBufferChunks.size()) {
    LOG_ERR("CLIP", "Framebuffer snapshot needs %u chunks; using rerender fallback", static_cast<unsigned>(chunkCount));
    savedBufferSize = 0;
    return;
  }

  for (size_t i = 0; i < chunkCount; i++) {
    const size_t offset = i * BUFFER_CHUNK_SIZE;
    const size_t chunkSize = std::min(BUFFER_CHUNK_SIZE, savedBufferSize - offset);
    auto chunk = makeUniqueNoThrow<uint8_t[]>(chunkSize);
    if (!chunk) {
      LOG_ERR("CLIP", "OOM: clipping page snapshot chunk %u (%u bytes); using rerender fallback",
              static_cast<unsigned>(i), static_cast<unsigned>(chunkSize));
      resetSavedBufferChunks();
      savedBufferSize = 0;
      return;
    }
    savedBufferChunks[i] = std::move(chunk);
  }
  savedBufferChunkCount = chunkCount;
}

void ClipSelectionActivity::resetSavedBufferChunks() {
  for (auto& chunk : savedBufferChunks) {
    chunk.reset();
  }
  savedBufferChunkCount = 0;
}

void ClipSelectionActivity::storeCurrentBuffer() {
  if (savedBufferChunkCount == 0) {
    hasSavedBuffer = false;
    return;
  }

  const uint8_t* frameBuffer = renderer.getFrameBuffer();
  for (size_t i = 0; i < savedBufferChunkCount; i++) {
    const size_t offset = i * BUFFER_CHUNK_SIZE;
    const size_t chunkSize = std::min(BUFFER_CHUNK_SIZE, savedBufferSize - offset);
    memcpy(savedBufferChunks[i].get(), frameBuffer + offset, chunkSize);
  }
  hasSavedBuffer = true;
}

void ClipSelectionActivity::restoreSavedBuffer() const {
  if (!hasSavedBuffer) return;

  uint8_t* frameBuffer = renderer.getFrameBuffer();
  for (size_t i = 0; i < savedBufferChunkCount; i++) {
    const size_t offset = i * BUFFER_CHUNK_SIZE;
    const size_t chunkSize = std::min(BUFFER_CHUNK_SIZE, savedBufferSize - offset);
    memcpy(frameBuffer + offset, savedBufferChunks[i].get(), chunkSize);
  }
}

// Adds the words of the next page that has any. The render task reads the words, so they grow under its lock.
bool ClipSelectionActivity::loadMoreWords() {
  if (noMoreWords) return false;
  RenderLock lock(*this);
  const size_t firstNewWord = wordStore.words.size();
  while (wordStore.words.size() == firstNewWord) {
    const auto page = startPageInSection + loadedPageCount < section.pageCount
                          ? section.loadPage(startPageInSection + loadedPageCount)
                          : nullptr;
    if (!page || !loadFontAdvances(*page) || !appendWords(*page, loadedPageCount)) {
      noMoreWords = true;
      return false;
    }
    ++loadedPageCount;
  }
  markParagraphStarts(firstNewWord);
  appendReadingOrder(firstNewWord);
  MemoryBudget::logHeapShape("clip.after_word_store");
  return true;
}

// SD fonts measure a word only once its glyph advances are in memory.
bool ClipSelectionActivity::loadFontAdvances(const Page& page) {
  if (!renderer.isSdCardFont(layoutFontId)) return true;
  // About 4.2 KB: too large for the task stack.
  const auto collector = makeUniqueNoThrow<ClipAdvanceCollector>();
  if (!collector) {
    LOG_ERR("CLIP", "OOM: clipping advance collector (%u bytes)", static_cast<unsigned>(sizeof(ClipAdvanceCollector)));
    selectionError = tr(STR_MEMORY_ERROR);
    return false;
  }
  forEachPageTextLine(page, [&](const PageTextLine& line) {
    const auto& block = *line.block;
    for (uint16_t i = 0; i < block.wordCount(); ++i) {
      const uint8_t style = static_cast<uint8_t>(block.wordStyle(i)) & 0x03;
      const char* wordText = block.wordText(i);
      collector->addLogicalText(style, wordText);
      if ((collector->truncatedStyles & static_cast<uint8_t>(1U << style)) == 0 &&
          renderer.collectSdCardFontShapedRtlCodepoints(
              wordText, collector->codepoints[style], collector->counts[style],
              ClipAdvanceCollector::CODEPOINT_CAPACITY, collector->rtlTokenScratch, collector->rtlVisualScratch)) {
        collector->truncatedStyles |= static_cast<uint8_t>(1U << style);
      }
    }
    return true;
  });
  for (uint8_t style = 0; style < ClipAdvanceCollector::STYLE_COUNT; ++style) {
    const auto styleBit = static_cast<uint8_t>(1U << style);
    if (collector->truncatedStyles & styleBit) {
      LOG_ERR("CLIP", "SD-font advance bucket cap hit for style %u; using glyph-miss fallback", style);
    }
    if (collector->counts[style] > 0) {
      renderer.ensureSdCardFontReady(layoutFontId, collector->codepoints[style], collector->counts[style], false, false,
                                     styleBit);
    }
  }
  MemoryBudget::logHeapShape("clip.after_advance_batch");
  return true;
}

bool ClipSelectionActivity::appendWords(const Page& page, const int pageIdx) {
  // Reserve for the whole page at once instead of growing per word.
  size_t wordCount = wordStore.words.size();
  size_t textBytes = wordStore.textPool.size();
  forEachPageTextLine(page, [&](const PageTextLine& line) {
    const auto& block = *line.block;
    wordCount += block.wordCount();
    for (uint16_t i = 0; i < block.wordCount(); ++i) textBytes += strlen(block.wordText(i)) + 1;
    return true;
  });
  if (textBytes > ClipWordStore::MAX_TEXT_POOL_BYTES) {
    LOG_INF("CLIP", "Selection ends at page %d: 64 KB of words are loaded", startPageInSection + pageIdx);
    return false;
  }
  if (!hasRoomFor(wordCount * (sizeof(WordRef) + sizeof(uint16_t)) + textBytes)) {
    selectionError = tr(STR_MEMORY_ERROR);
    return false;
  }
  wordStore.words.reserve(wordCount);
  wordStore.textPool.reserve(textBytes);
  readingOrder.reserve(wordCount);

  const int lineHeight = renderer.getLineHeight(layoutFontId);
  uint16_t pageWordIndex = 0;
  forEachPageTextLine(page, [&](const PageTextLine& line) {
    const auto& block = *line.block;
    bool hasSpaceBefore = false;
    bool hasWordInBlock = false;
    const auto trackingJoinSlack = static_cast<uint8_t>((std::clamp<int>(block.getCharacterSpacing(), 0, 5) + 1) / 2);
    for (uint16_t i = 0; i < block.wordCount(); ++i) {
      const char* wordText = block.wordText(i);
      // The first word of a wrapped line can still have an authored preceding space.
      hasSpaceBefore |= block.wordHasSpaceBefore(i);
      if (!hasVisibleWordText(wordText)) {
        // Nonbreaking spaces are separate layout tokens, but cannot be selected.
        hasSpaceBefore |= *wordText != '\0';
        continue;
      }
      const PageWordGeometry geometry = pageWordGeometry(renderer, layoutFontId, line, block, i);
      if (geometry.width <= 0) continue;

      WordRef word;
      word.x = marginLeft + line.xPos + geometry.xOffset;
      word.y = marginTop + line.yPos;
      word.w = geometry.width;
      word.h = line.lineHeight > 0 ? line.lineHeight : lineHeight;
      word.pageIdx = pageIdx;
      word.pageWordIndex = pageWordIndex++;
      word.tableSelection = line.tableSelection;
      const auto source = block.wordSourceRange(i);
      word.sourceStart = source.start;
      word.sourceEnd = source.end;
      word.style = static_cast<EpdFontFamily::Style>(block.wordStyle(i) & ~EpdFontFamily::UNDERLINE);
      word.endsWithInsertedHyphen = block.wordEndsWithInsertedHyphen(i);
      word.lineIsRtl = block.getBlockStyle().isRtl;
      word.hasSpaceBefore = std::exchange(hasSpaceBefore, false);
      word.followsWordInBlock = std::exchange(hasWordInBlock, true);
      word.trackingJoinSlack = trackingJoinSlack;
      if (!wordStore.appendText(word, wordText)) return false;  // cannot happen: the pool size is checked above
      wordStore.words.push_back(word);
    }
    return true;
  });
  return true;
}

void ClipSelectionActivity::markParagraphStarts(const size_t firstNewWord) {
  auto& words = wordStore.words;
  const int indentThreshold = renderer.getLineHeight(layoutFontId) / 2;
  for (size_t i = firstNewWord; i < words.size(); ++i) {
    if (i > 0 && words[i].pageIdx == words[i - 1].pageIdx && words[i].y == words[i - 1].y) continue;
    words[i].paragraphStart = hasEmSpacePrefix(wordStore.text(words[i]));
    if (!words[i].paragraphStart && lastLineFirstWord >= 0 &&
        words[i].x > words[lastLineFirstWord].x + indentThreshold) {
      const WordRef& previous = words[i - 1];
      words[i].paragraphStart = wordStore.text(previous)[previous.textLength - 1] != '-';
    }
    lastLineFirstWord = static_cast<int>(i);
  }
}

void ClipSelectionActivity::appendReadingOrder(const size_t firstNewWord) {
  const auto& words = wordStore.words;
  for (size_t lineStart = firstNewWord; lineStart < words.size();) {
    size_t lineEnd = lineStart;
    while (lineEnd < words.size() && words[lineEnd].pageIdx == words[lineStart].pageIdx &&
           words[lineEnd].y == words[lineStart].y) {
      readingOrder.push_back(static_cast<uint16_t>(lineEnd++));
    }
    if (words[lineStart].lineIsRtl) std::reverse(readingOrder.begin() + lineStart, readingOrder.end());
    lineStart = lineEnd;
  }
}

void ClipSelectionActivity::positionCursorAtInitialPageCenter() {
  // Match button-driven dictionary lookup: begin on the middle text row and
  // middle word of the reader's current page, not at the opening word.
  size_t pageEnd = 0;
  const int firstPage = wordStore.words.front().pageIdx;
  while (pageEnd < readingOrder.size() && wordStore.words[readingOrder[pageEnd]].pageIdx == firstPage) {
    ++pageEnd;
  }

  size_t rowCount = 0;
  for (size_t rowStart = 0; rowStart < pageEnd;) {
    const int y = wordStore.words[readingOrder[rowStart]].y;
    size_t rowEnd = rowStart + 1;
    while (rowEnd < pageEnd && wordStore.words[readingOrder[rowEnd]].y == y) ++rowEnd;
    ++rowCount;
    rowStart = rowEnd;
  }

  const size_t targetRow = rowCount / 2;
  size_t rowIndex = 0;
  for (size_t rowStart = 0; rowStart < pageEnd;) {
    const int y = wordStore.words[readingOrder[rowStart]].y;
    size_t rowEnd = rowStart + 1;
    while (rowEnd < pageEnd && wordStore.words[readingOrder[rowEnd]].y == y) ++rowEnd;
    if (rowIndex == targetRow) {
      cursorIdx = static_cast<int>(rowStart + (rowEnd - rowStart) / 2);
      return;
    }
    ++rowIndex;
    rowStart = rowEnd;
  }
}

void ClipSelectionActivity::loop() {
  using Button = MappedInputManager::Button;

  if (InputReleaseGuard::consumeInitialRelease(mappedInput, Button::Back, ignoreInitialBackRelease) ||
      InputReleaseGuard::consumeInitialRelease(mappedInput, Button::Power, ignoreInitialPowerRelease) ||
      InputReleaseGuard::consumeInitialRelease(mappedInput, Button::Confirm, ignoreInitialConfirmRelease)) {
    return;
  }

  if (selectionError) {
    int x = 0, y = 0;
    if (mappedInput.wasReleased(Button::Back) || mappedInput.wasReleased(Button::Confirm) ||
        mappedInput.wasScreenTapped(x, y)) {
      selectionError = nullptr;
      requestUpdate();
    }
    return;
  }

  auto moveCursor = [this](const int nextOrderIdx) {
    if (nextOrderIdx == cursorIdx || nextOrderIdx < 0 || nextOrderIdx >= static_cast<int>(readingOrder.size())) return;
    const int previousPage = wordStore.words[readingOrder[cursorIdx]].pageIdx;
    cursorIdx = nextOrderIdx;
    if (wordStore.words[readingOrder[cursorIdx]].pageIdx != previousPage) {
      needsPageSwitch = true;
    }
    requestUpdate();
  };
  // Past the last loaded word the next page is loaded first.
  auto moveRight = [this, &moveCursor] {
    if (cursorIdx + 1 < static_cast<int>(readingOrder.size()) || loadMoreWords()) {
      moveCursor(cursorIdx + 1);
    } else if (selectionError) {
      requestUpdate();
    }
  };
  auto moveDown = [this, &moveCursor] {
    int next = lineEndForward(cursorIdx);
    if (next == cursorIdx && loadMoreWords()) next = lineEndForward(cursorIdx);
    moveCursor(next);
    if (selectionError) requestUpdate();
  };

  int touchX = 0;
  int touchY = 0;
  if (touchDragSelecting) {
    if (mappedInput.isScreenTouchHeld(touchX, touchY)) {
      touchDragHasMoved =
          touchDragHasMoved || ClipSelectionPaging::hasDraggedFrom(touchDragStartX, touchDragStartY, touchX, touchY);
      // Keep timing through a small capacitive-touch jitter margin around the
      // selected final word, but reset when the finger genuinely drags away.
      const bool keepPageEnd = touchDragPageEndIdx == cursorIdx && isWithinCurrentPageEndDwellSlop(touchX, touchY);
      const bool touchedWord = !keepPageEnd && selectWordAtPoint(touchX, touchY);
      if (touchDragHasMoved && cursorIdx >= startMarkIdx && cursorIdx + 1 == static_cast<int>(readingOrder.size())) {
        if (!loadMoreWords() && selectionError) requestUpdate();
      }
      // Releasing on the final word finishes there. Holding it for a moment
      // is the explicit intent to continue the clipping onto the next page.
      const int nextPageStart = ClipSelectionPaging::nextPageStartIndexForTouchDrag(
          touchDragHasMoved, startMarkIdx, wordStore.words, readingOrder.data(), readingOrder.size(), cursorIdx);
      if (nextPageStart >= 0 && (touchedWord || isWithinCurrentPageEndDwellSlop(touchX, touchY))) {
        const uint32_t now = static_cast<uint32_t>(millis());
        if (touchDragPageEndIdx != cursorIdx) {
          touchDragPageEndIdx = cursorIdx;
          touchDragPageEndHeldSince = now;
        } else if (ClipSelectionPaging::hasHeldPageEndLongEnough(now, touchDragPageEndHeldSince)) {
          touchDragPageEndIdx = -1;
          moveCursor(nextPageStart);
        }
      } else {
        touchDragPageEndIdx = -1;
      }
      return;
    }
    if (mappedInput.wasScreenTouchReleased()) {
      touchDragSelecting = false;
      touchDragHasMoved = false;
      touchDragPageEndIdx = -1;
      confirmSelection();
      return;
    }
  } else if (mappedInput.isScreenTouchLongPress(touchX, touchY, TOUCH_CLIP_HOLD_MS) &&
             selectWordAtPoint(touchX, touchY)) {
    if (startMarkIdx == -1) startMarkIdx = cursorIdx;
    touchDragSelecting = true;
    touchDragHasMoved = false;
    touchDragStartX = touchX;
    touchDragStartY = touchY;
    touchDragPageEndIdx = -1;
    requestUpdate();
    return;
  }

  if (mappedInput.wasScreenTapped(touchX, touchY) && selectWordAtPoint(touchX, touchY)) {
    confirmSelection();
    return;
  }

  // Both slots must be explicit: a missing second slot would bind Back.
  buttonNavigator.onRelease({Button::Left, Button::Left}, [this, &moveCursor] {
    if (cursorIdx > 0) moveCursor(cursorIdx - 1);
  });
  buttonNavigator.onContinuous({Button::Left, Button::Left}, [this, &moveCursor] {
    if (cursorIdx > 0) moveCursor(cursorIdx - 1);
  });
  buttonNavigator.onRelease({Button::Right, Button::Right}, moveRight);
  buttonNavigator.onContinuous({Button::Right, Button::Right}, moveRight);
  buttonNavigator.onRelease({Button::Down, Button::Down}, moveDown);
  buttonNavigator.onContinuous({Button::Down, Button::Down}, moveDown);
  buttonNavigator.onRelease({Button::Up, Button::Up}, [this, &moveCursor] { moveCursor(lineEndBackward(cursorIdx)); });
  buttonNavigator.onContinuous({Button::Up, Button::Up},
                               [this, &moveCursor] { moveCursor(lineEndBackward(cursorIdx)); });

  if (mappedInput.wasReleased(Button::Confirm)) {
    confirmSelection();
    return;
  }

  if (mappedInput.wasReleased(Button::Back)) {
    if (ignoreInitialBackRelease) {
      // A long Back press can launch this activity. Its release belongs to the
      // shortcut, not to the selection screen that has just opened.
      ignoreInitialBackRelease = false;
      return;
    }
    if (startMarkIdx != -1) {
      startMarkIdx = -1;
      requestUpdate();
      return;
    }

    ActivityResult result;
    result.isCancelled = true;
    setResult(std::move(result));
    finish();
  }
}

bool ClipSelectionActivity::selectWordAtPoint(const int x, const int y) {
  for (size_t orderIdx = 0; orderIdx < readingOrder.size(); orderIdx++) {
    const WordRef& word = wordStore.words[readingOrder[orderIdx]];
    if (word.pageIdx != currentDisplayPage || x < word.x || x >= word.x + word.w || y < word.y ||
        y >= word.y + word.h) {
      continue;
    }
    if (cursorIdx != static_cast<int>(orderIdx)) {
      cursorIdx = static_cast<int>(orderIdx);
      requestUpdate();
    }
    return true;
  }
  return false;
}

bool ClipSelectionActivity::isWithinCurrentPageEndDwellSlop(const int x, const int y) const {
  if (cursorIdx < 0 || cursorIdx >= static_cast<int>(readingOrder.size())) return false;
  const uint16_t wordIdx = readingOrder[cursorIdx];
  if (wordIdx >= wordStore.words.size()) return false;
  const WordRef& word = wordStore.words[wordIdx];
  return word.pageIdx == currentDisplayPage && ClipSelectionPaging::isWithinPageEndDwellSlop(word, x, y);
}

uint16_t ClipSelectionActivity::tableSelectionForRange(const int from, const int to) const {
  const WordRef& first = wordStore.words[readingOrder[from]];
  const WordRef& last = wordStore.words[readingOrder[to]];
  if (first.pageIdx != last.pageIdx || first.tableSelection == UINT16_MAX ||
      first.tableSelection != last.tableSelection) {
    return UINT16_MAX;
  }
  return first.tableSelection;
}

bool ClipSelectionActivity::hasTextBuildMemory(const int from, const int to, const uint16_t tableSelection) const {
  const auto budget = ClipTextBuilder::allocationBudget(wordStore, readingOrder.data(), from, to, tableSelection);
  const auto heap = MemoryBudget::snapshot();
  if (budget.fits(heap.freeHeap, heap.maxAllocHeap)) return true;
  // snapshot() is internal RAM only. Buffers over 512 B try PSRAM first
  // (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL), so a long clipping's text can live there.
  const auto psram = MemoryBudget::psramSnapshot();
  if (budget.textCapacity >= 1024 && psram.maxAllocHeap > budget.textCapacity && heap.freeHeap > 1024) {
    return true;
  }
  LOG_ERR("CLIP", "Low heap assembling selection (%u free, %u largest; %u text)", heap.freeHeap, heap.maxAllocHeap,
          static_cast<unsigned>(budget.textCapacity));
  return false;
}

void ClipSelectionActivity::confirmSelection() {
  if (startMarkIdx == -1) {
    startMarkIdx = cursorIdx;
    requestUpdate();
    return;
  }

  const int from = std::min(startMarkIdx, cursorIdx);
  const int to = std::max(startMarkIdx, cursorIdx);
  const uint16_t tableSelection = tableSelectionForRange(from, to);
  if (!hasTextBuildMemory(from, to, tableSelection)) {
    selectionError = tr(STR_MEMORY_ERROR);
    requestUpdate();
    return;
  }
  auto result = ClipTextBuilder::build(wordStore, readingOrder.data(), from, to, startPageInSection, section.pageCount,
                                       nullptr, tableSelection);
  if (result.text.size() > CLIPPING_TEXT_MAX) {
    LOG_ERR("CLIP", "Selection is too long (%u bytes)", static_cast<unsigned>(result.text.size()));
    selectionError = tr(STR_CLIPPING_LIMIT_REACHED);
    requestUpdate();
    return;
  }
  if (const auto paragraphIndex = section.getParagraphIndexForPage(result.sectionPage)) {
    result.paragraphIndex = *paragraphIndex;
  }
  // onExit() restores savedSectionPage so cancelling a clipping does not move
  // the reader. A confirmed selection instead resumes at the final cursor,
  // including when that cursor advanced onto the next page.
  savedSectionPage = startPageInSection + wordStore.words[readingOrder[cursorIdx]].pageIdx;
  setResult(std::move(result));
  finish();
}

bool ClipSelectionActivity::finishDictionarySelection() {
  const bool rangeIsReversed = dictionaryRequest.firstPageOffset > dictionaryRequest.lastPageOffset ||
                               (dictionaryRequest.firstPageOffset == dictionaryRequest.lastPageOffset &&
                                dictionaryRequest.firstPageWordOrdinal > dictionaryRequest.lastPageWordOrdinal);
  if (rangeIsReversed) {
    LOG_ERR("CLIP", "Dictionary clipping range is reversed (%u:%u > %u:%u)",
            static_cast<unsigned>(dictionaryRequest.firstPageOffset),
            static_cast<unsigned>(dictionaryRequest.firstPageWordOrdinal),
            static_cast<unsigned>(dictionaryRequest.lastPageOffset),
            static_cast<unsigned>(dictionaryRequest.lastPageWordOrdinal));
    return false;
  }

  int firstOrder = -1;
  int lastOrder = -1;
  const WordRef* firstRequestedWord = nullptr;
  const WordRef* lastRequestedWord = nullptr;
  for (size_t orderIdx = 0; orderIdx < readingOrder.size(); ++orderIdx) {
    const WordRef& word = wordStore.words[readingOrder[orderIdx]];
    if (word.pageIdx == dictionaryRequest.firstPageOffset &&
        word.pageWordIndex == dictionaryRequest.firstPageWordOrdinal) {
      firstOrder = static_cast<int>(orderIdx);
      firstRequestedWord = &word;
    }
    if (word.pageIdx == dictionaryRequest.lastPageOffset &&
        word.pageWordIndex == dictionaryRequest.lastPageWordOrdinal) {
      lastOrder = static_cast<int>(orderIdx);
      lastRequestedWord = &word;
    }
  }
  if (firstOrder < 0 || lastOrder < 0) {
    LOG_ERR("CLIP", "Dictionary clipping range is missing (%u:%u..%u:%u)",
            static_cast<unsigned>(dictionaryRequest.firstPageOffset),
            static_cast<unsigned>(dictionaryRequest.firstPageWordOrdinal),
            static_cast<unsigned>(dictionaryRequest.lastPageOffset),
            static_cast<unsigned>(dictionaryRequest.lastPageWordOrdinal));
    return false;
  }
  if (!hasTextBuildMemory(std::min(firstOrder, lastOrder), std::max(firstOrder, lastOrder))) {
    selectionError = tr(STR_MEMORY_ERROR);
    return false;
  }

  int from = std::min(firstOrder, lastOrder);
  int to = std::max(firstOrder, lastOrder);
  if (!firstRequestedWord || !lastRequestedWord ||
      dictionaryRequest.firstWordByteOffset > firstRequestedWord->textLength ||
      dictionaryRequest.lastWordByteEndOffset > lastRequestedWord->textLength ||
      (dictionaryRequest.firstPageOffset == dictionaryRequest.lastPageOffset &&
       dictionaryRequest.firstPageWordOrdinal == dictionaryRequest.lastPageWordOrdinal &&
       dictionaryRequest.firstWordByteOffset > dictionaryRequest.lastWordByteEndOffset)) {
    LOG_ERR("CLIP", "Dictionary clipping fragment range is invalid");
    return false;
  }
  ClipTextBuilder::SelectionBounds selectionBounds{
      dictionaryRequest.firstPageOffset,     dictionaryRequest.firstPageWordOrdinal,
      dictionaryRequest.firstWordByteOffset, dictionaryRequest.lastPageOffset,
      dictionaryRequest.lastPageWordOrdinal, dictionaryRequest.lastWordByteEndOffset};
  ClipTextBuilder::fitBoundsToPunctuation(wordStore, readingOrder.data(), static_cast<int>(readingOrder.size()), from,
                                          to, selectionBounds);
  auto result = ClipTextBuilder::build(wordStore, readingOrder.data(), from, to, startPageInSection, section.pageCount,
                                       &selectionBounds);
  if (const auto paragraphIndex = section.getParagraphIndexForPage(result.sectionPage)) {
    result.paragraphIndex = *paragraphIndex;
  }
  if (result.text.empty() || result.text.size() > CLIPPING_TEXT_MAX) {
    LOG_ERR("CLIP", "Dictionary clipping has %u text bytes", static_cast<unsigned>(result.text.size()));
    return false;
  }
  // Dictionary touch-drag selection skips confirmSelection(), so retain its
  // final page here before onExit() restores the reader position. The request
  // records the actual drag endpoint, rather than the first clipping page.
  savedSectionPage = startPageInSection + lastRequestedWord->pageIdx;
  setResult(std::move(result));
  finish();
  return true;
}

void ClipSelectionActivity::render(RenderLock&&) {
  if (needsPageSwitch) {
    switchToPage(wordStore.words[readingOrder[cursorIdx]].pageIdx);
    needsPageSwitch = false;
  } else if (hasSavedBuffer) {
    restoreSavedBuffer();
  } else if (!switchToPage(currentDisplayPage)) {
    return;
  }

  drawHighlights();
  if (selectionError) {
    GUI.drawPopup(renderer, selectionError);
    renderer.displayBuffer();
    return;
  }

  const auto confirmLabel = startMarkIdx == -1 ? tr(STR_SELECT) : tr(STR_DONE);
  const auto labels =
      mappedInput.mapLabels(mappedInput.withBackArrow(tr(STR_BACK)), confirmLabel, tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
  if (!mappedInput.hasTouchHardware() && !pageUsesButtonHintBand(renderer)) {
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, true);
  }

  renderer.displayBuffer();
}

bool ClipSelectionActivity::switchToPage(const int pageIdx) {
  const int oldPage = section.currentPage;
  section.currentPage = startPageInSection + pageIdx;
  auto page = section.loadPageFromSectionFile();
  if (!page) {
    section.currentPage = oldPage;
    LOG_ERR("CLIP", "Failed to load selection page %d", pageIdx);
    return false;
  }

  // The snapshot is almost a full framebuffer. Release it before SD-font
  // prewarming so its chunks do not crowd out the contiguous glyph bitmap.
  resetSavedBufferChunks();
  hasSavedBuffer = false;

  if (page->hasImages()) {
    GfxRenderer::FrameBufferLoan loan(renderer);
    page->prepareImageCaches();
  }

  const auto drawPage = [&]() {
    renderer.clearScreen(ReaderUtils::readerBackgroundColor());
    page->renderText(renderer, renderFontId, marginLeft, marginTop, ReaderUtils::readerForegroundBlack());
    ReaderRuling::drawSelectionPage(renderer, *page, renderFontId, marginLeft, marginTop);
    page->renderImages(renderer, renderFontId, marginLeft, marginTop, ReaderUtils::readerForegroundBlack());
  };
  if (auto* fcm = renderer.getFontCacheManager()) {
    bool renderWithFallback = false;
    {
      auto scope = fcm->createPrewarmScope();
      page->renderText(renderer, renderFontId, marginLeft, marginTop, ReaderUtils::readerForegroundBlack());
      if (!scope.endScanAndPrewarm() && renderer.isSdCardFont(renderFontId)) {
        useFallbackFont("page prewarm");
        renderWithFallback = true;
      } else {
        drawPage();
      }
    }
    if (renderWithFallback) {
      auto fallbackScope = fcm->createPrewarmScope();
      page->renderText(renderer, renderFontId, marginLeft, marginTop, ReaderUtils::readerForegroundBlack());
      fallbackScope.endScanAndPrewarm();
      drawPage();
    }
  } else {
    drawPage();
  }

  // The rendered page is now in the framebuffer, so its deserialized objects
  // no longer need to overlap with the snapshot allocation.
  page.reset();
  allocateSavedBuffer();
  storeCurrentBuffer();
  currentDisplayPage = pageIdx;
  return true;
}

ClippingHighlightGeometry::WordRect ClipSelectionActivity::wordHighlightRect(const WordRef& word) const {
  const auto textStyle = static_cast<EpdFontFamily::Style>(word.style & ~EpdFontFamily::UNDERLINE);
  const int skipX =
      hasEmSpacePrefix(wordStore.text(word)) ? renderer.getTextAdvanceX(renderFontId, "\xe2\x80\x83", textStyle) : 0;
  return {word.pageWordIndex, word.x + skipX, word.y, word.w - skipX, word.h};
}

void ClipSelectionActivity::applyHighlightStyle(const ClippingHighlightGeometry::WordRect& rect,
                                                const ClipWordStyle& style) const {
  if (rect.width <= 0) return;
  const bool fill = (style.flags & ClipWordStyle::FILL) != 0;
  if (fill) {
    // Build the highlight from the existing framebuffer instead of redrawing
    // the word, which avoids font-cache work on every selection step.
    for (int y = rect.y; y < rect.y + rect.height; y += 2) {
      for (int x = rect.x; x < rect.x + rect.width; x += 2) {
        renderer.drawPixel(x, y, true);
      }
    }
  }

  if ((style.flags & ClipWordStyle::BORDER) != 0) {
    renderer.drawRect(rect.x, rect.y, rect.width, rect.height, true);
  }
}

void ClipSelectionActivity::useFallbackFont(const char* reason) {
  if (usingFallbackFont) return;
  LOG_ERR("CLIP", "SD font %d failed during %s; using fallback font %d for clipping selection", renderFontId, reason,
          CLIP_SELECTION_FALLBACK_FONT_ID);
  renderFontId = CLIP_SELECTION_FALLBACK_FONT_ID;
  usingFallbackFont = true;
}

void ClipSelectionActivity::drawHighlights() {
  // An underline sits below the ascender and collides with descenders when
  // the reader's line height has no spare leading. The fill and cursor border
  // already distinguish the selected range and its active endpoint.
  static constexpr ClipWordStyle selectionStyle{ClipWordStyle::FILL};
  static constexpr ClipWordStyle initialCursorStyle{ClipWordStyle::FILL | ClipWordStyle::BORDER};
  static constexpr ClipWordStyle selectedCursorStyle{ClipWordStyle::BORDER};

  if (startMarkIdx != -1) {
    const int from = std::min(startMarkIdx, cursorIdx);
    const int to = std::max(startMarkIdx, cursorIdx);
    const uint16_t tableSelection = tableSelectionForRange(from, to);
    ClippingHighlightGeometry::WordRect previousRect;
    uint16_t previousTableSelection = UINT16_MAX;
    bool hasPreviousRect = false;
    for (int i = from; i <= to; i++) {
      const WordRef& word = wordStore.words[readingOrder[i]];
      if (word.pageIdx == currentDisplayPage &&
          (tableSelection == UINT16_MAX || word.tableSelection == tableSelection)) {
        const auto rect = wordHighlightRect(word);
        ClippingHighlightGeometry::GapRect gap;
        // Reading order can run backwards for RTL lines. Geometry expects
        // ascending page-word indexes, and table cells must stay separate.
        const auto& first = previousRect.pageWordIndex < rect.pageWordIndex ? previousRect : rect;
        const auto& second = previousRect.pageWordIndex < rect.pageWordIndex ? rect : previousRect;
        if (hasPreviousRect && previousTableSelection == word.tableSelection &&
            ClippingHighlightGeometry::gapBetweenAdjacentWords(first, second, gap)) {
          applyHighlightStyle({0, gap.x, gap.y, gap.width, gap.height}, selectionStyle);
        }
        applyHighlightStyle(rect, selectionStyle);
        previousRect = rect;
        previousTableSelection = word.tableSelection;
        hasPreviousRect = rect.width > 0;
      } else {
        hasPreviousRect = false;
      }
    }
  }

  const WordRef& cursorWord = wordStore.words[readingOrder[cursorIdx]];
  if (cursorWord.pageIdx == currentDisplayPage) {
    // Before the first endpoint, the cursor supplies its own fill. Afterwards
    // selectionStyle has already filled it, so only add the active border.
    applyHighlightStyle(wordHighlightRect(cursorWord), startMarkIdx == -1 ? initialCursorStyle : selectedCursorStyle);
  }
}

int ClipSelectionActivity::lineEndForward(const int orderIdx) const {
  const int total = static_cast<int>(readingOrder.size());
  const auto& words = wordStore.words;
  const WordRef& current = words[readingOrder[orderIdx]];
  for (int i = orderIdx + 1; i < total; ++i) {
    const WordRef& word = words[readingOrder[i]];
    if (word.pageIdx != current.pageIdx || word.y != current.y) return i;
  }
  return orderIdx;
}

int ClipSelectionActivity::lineEndBackward(const int orderIdx) const {
  const auto& words = wordStore.words;
  const WordRef& current = words[readingOrder[orderIdx]];
  int i = orderIdx - 1;
  for (; i >= 0; --i) {
    const WordRef& word = words[readingOrder[i]];
    if (word.pageIdx != current.pageIdx || word.y != current.y) break;
  }
  if (i < 0) return orderIdx;

  const WordRef& previous = words[readingOrder[i]];
  int first = i;
  for (; i >= 0; --i) {
    const WordRef& word = words[readingOrder[i]];
    if (word.pageIdx != previous.pageIdx || word.y != previous.y) break;
    first = i;
  }
  return first;
}
