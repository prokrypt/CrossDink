#include "ClipTextBuilder.h"

#include <Logging.h>
#include <Utf8.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string_view>

namespace ClipTextBuilder {
namespace {

bool hasEmSpace(const char* word) { return word[0] == '\xe2' && word[1] == '\x80' && word[2] == '\x83'; }

size_t spaceLength(std::string_view text) {
  if (text.empty()) return 0;
  const auto c = static_cast<unsigned char>(text[0]);
  if (c == ' ' || c == '\r' || c == '\n' || c == '\t') return 1;
  if (c == 0xC2 && text.size() >= 2 && static_cast<unsigned char>(text[1]) == 0xA0) return 2;
  if (c == 0xE2 && text.size() >= 3 && static_cast<unsigned char>(text[1]) == 0x80) {
    const auto last = static_cast<unsigned char>(text[2]);
    if (last == 0x83 || last == 0xAF) return 3;
  }
  return 0;
}

std::string_view trimWordSpaces(std::string_view word) {
  while (const size_t length = spaceLength(word)) word.remove_prefix(length);
  while (!word.empty()) {
    const size_t size = word.size();
    if (spaceLength(word.substr(size - 1)) == 1) {
      word.remove_suffix(1);
    } else if (size >= 2 && spaceLength(word.substr(size - 2)) == 2) {
      word.remove_suffix(2);
    } else if (size >= 3 && spaceLength(word.substr(size - 3)) == 3) {
      word.remove_suffix(3);
    } else {
      break;
    }
  }
  return word;
}

// Append straight into the reserved clipping, retaining authored ASCII spaces
// and collapsing other whitespace only within this word. The caller passes
// a nonempty, trimmed fragment, so a text run is emitted before the first gap.
void appendWordText(std::string& output, std::string_view word) {
  size_t run = 0;
  for (size_t i = 0; i < word.size();) {
    const size_t length = spaceLength(word.substr(i));
    if (length == 0) {
      ++i;
      continue;
    }
    output.append(word.data() + run, i - run);
    if (word[i] == ' ' || output.back() != ' ') output += ' ';
    i += length;
    run = i;
  }
  output.append(word.data() + run, word.size() - run);
}

bool areWordsVisuallyAttached(const WordRef& previousWord, const WordRef& word) {
  if (word.pageIdx != previousWord.pageIdx || word.y != previousWord.y) return false;

  int tolerance = 2;
  // Positive tracking adds space between style fragments as well as within them.
  // Only relax the tolerance for consecutive words of the same layout block.
  if (previousWord.pageWordIndex + 1 == word.pageWordIndex && word.followsWordInBlock) {
    tolerance += word.trackingJoinSlack;
  } else if (word.pageWordIndex + 1 == previousWord.pageWordIndex && previousWord.followsWordInBlock) {
    tolerance += previousWord.trackingJoinSlack;
  }

  if (word.x >= previousWord.x) {
    return word.x <= previousWord.x + previousWord.w + tolerance;
  }
  return previousWord.x <= word.x + word.w + tolerance;
}

bool hasLayoutSpaceBetween(const WordRef& previousWord, const WordRef& word) {
  // Layout ordinals remain consecutive across line wraps on the same page.
  if (word.pageIdx != previousWord.pageIdx) return false;

  // Selection traverses RTL rows in reverse, but the space flag follows layout order.
  if (previousWord.pageWordIndex + 1 == word.pageWordIndex) return word.hasSpaceBefore;
  return word.pageWordIndex + 1 == previousWord.pageWordIndex && previousWord.hasSpaceBefore;
}

std::string_view selectedWordText(const ClipWordStore& wordStore, const WordRef& word,
                                  const SelectionBounds* selectionBounds, bool& includesWordEnd) {
  const bool isFirstBound = selectionBounds && word.pageIdx == selectionBounds->firstPageIdx &&
                            word.pageWordIndex == selectionBounds->firstPageWordOrdinal;
  const bool isLastBound = selectionBounds && word.pageIdx == selectionBounds->lastPageIdx &&
                           word.pageWordIndex == selectionBounds->lastPageWordOrdinal;
  if (!selectionBounds || (!isFirstBound && !isLastBound)) {
    includesWordEnd = word.textLength != 0;
    return {wordStore.text(word), word.textLength};
  }

  const size_t textLength = word.textLength;
  const size_t begin = isFirstBound ? std::min<size_t>(selectionBounds->firstWordByteOffset, textLength) : 0;
  const size_t end = isLastBound ? std::min<size_t>(selectionBounds->lastWordByteEndOffset, textLength) : textLength;
  if (end <= begin) return {};
  includesWordEnd = end == textLength;
  return {wordStore.text(word) + begin, end - begin};
}

uint32_t countCharacters(const char* text, const size_t begin, const size_t end) {
  uint32_t count = 0;
  for (size_t i = begin; i < end; ++i)
    if ((static_cast<uint8_t>(text[i]) & 0xC0) != 0x80) ++count;
  return count;
}

bool selectedSourceRange(const ClipWordStore& store, const WordRef& word, const SelectionBounds* bounds,
                         uint32_t& start, uint32_t& end) {
  start = word.sourceStart;
  end = word.sourceEnd;
  if (!bounds) return true;
  const bool first = word.pageIdx == bounds->firstPageIdx && word.pageWordIndex == bounds->firstPageWordOrdinal;
  const bool last = word.pageIdx == bounds->lastPageIdx && word.pageWordIndex == bounds->lastPageWordOrdinal;
  const size_t begin = first ? std::min<size_t>(bounds->firstWordByteOffset, word.textLength) : 0;
  const size_t finish = last ? std::min<size_t>(bounds->lastWordByteEndOffset, word.textLength) : word.textLength;
  if (begin == 0 && finish == word.textLength) return true;
  const char* text = store.text(word);
  if (start >= end || end == UINT32_MAX || finish < begin || (static_cast<uint8_t>(text[begin]) & 0xC0) == 0x80 ||
      (static_cast<uint8_t>(text[finish]) & 0xC0) == 0x80)
    return false;
  const uint32_t indent = hasEmSpace(text) ? 1 : 0;
  const uint32_t insertedHyphen = word.endsWithInsertedHyphen ? 1 : 0;
  // Whole-word source ranges survive NFC composition. An interior byte bound
  // needs a one-to-one character map; never expand an ambiguous fragment.
  if (end - start != countCharacters(text, 0, word.textLength) - indent - insertedHyphen) return false;
  start += countCharacters(text, 0, begin) - (indent && begin >= 3 ? 1 : 0);
  end -= countCharacters(text, finish, word.textLength) - (insertedHyphen && finish < word.textLength ? 1 : 0);
  return start < end;
}

bool isSelectedTableWord(const WordRef& word, const uint16_t tableSelection) {
  return tableSelection == UINT16_MAX || word.tableSelection == tableSelection;
}

bool isQuoteAt(const char* text) {
  return text[0] == '\xE2' && text[1] == '\x80' && (text[2] == '\x9C' || text[2] == '\x9D');
}

// Byte length of a double quote (" or a curly one) ending at text[end - 1], else 0.
size_t quoteLengthBefore(const char* text, const size_t end) {
  if (end >= 1 && text[end - 1] == '"') return 1;
  return end >= 3 && isQuoteAt(text + end - 3) ? 3 : 0;
}

size_t quoteLengthAt(const char* text, const size_t begin, const size_t end) {
  if (begin < end && text[begin] == '"') return 1;
  return begin + 3 <= end && isQuoteAt(text + begin) ? 3 : 0;
}

// A sentence starts with an uppercase letter (after any opening quotes) at a word start, right after
// .?! or the start of the loaded text. shortcut: ASCII capitals only, upgrade for non-Latin scripts.
bool isSentenceStart(const ClipWordStore& wordStore, const uint16_t* wordOrder, const int fromOrder, const int toOrder,
                     const size_t firstOffset) {
  const auto& words = wordStore.words;
  if (firstOffset != 0) return false;
  if (fromOrder > 0) {
    const WordRef& previous = words[wordOrder[fromOrder - 1]];
    const char* text = wordStore.text(previous);
    size_t end = previous.textLength;
    while (const size_t q = quoteLengthBefore(text, end)) end -= q;
    if (end == 0 || !strchr(".?!", text[end - 1])) return false;
  }
  for (int order = fromOrder; order <= toOrder; ++order) {
    const WordRef& word = words[wordOrder[order]];
    const char* text = wordStore.text(word);
    size_t i = 0;
    while (const size_t q = quoteLengthAt(text, i, word.textLength)) i += q;
    if (i < word.textLength) return text[i] >= 'A' && text[i] <= 'Z';
  }
  return false;
}

}  // namespace

void fitBoundsToPunctuation(const ClipWordStore& wordStore, const uint16_t* wordOrder, const int orderCount,
                            int& fromOrder, int& toOrder, SelectionBounds& bounds) {
  const auto& words = wordStore.words;
  const auto isAttachedPunctuation = [&](const WordRef& anchor, const WordRef& word) {
    return areWordsVisuallyAttached(anchor, word) && !utf8ContainsLookupCharacter(wordStore.text(word));
  };
  if (bounds.lastWordByteEndOffset >= words[wordOrder[toOrder]].textLength) {
    while (toOrder + 1 < orderCount &&
           isAttachedPunctuation(words[wordOrder[toOrder]], words[wordOrder[toOrder + 1]])) {
      const WordRef& word = words[wordOrder[++toOrder]];
      bounds.lastPageIdx = static_cast<uint8_t>(word.pageIdx);
      bounds.lastPageWordOrdinal = word.pageWordIndex;
      bounds.lastWordByteEndOffset = word.textLength;
    }
  }
  if (bounds.firstWordByteOffset == 0) {
    while (fromOrder > 0 && isAttachedPunctuation(words[wordOrder[fromOrder]], words[wordOrder[fromOrder - 1]])) {
      const WordRef& word = words[wordOrder[--fromOrder]];
      bounds.firstPageIdx = static_cast<uint8_t>(word.pageIdx);
      bounds.firstPageWordOrdinal = word.pageWordIndex;
    }
  }

  // Text after `?` stays only when the selection is a sentence; a double quote at
  // either end stays only when the selection holds another one.
  if (bounds.lastWordByteEndOffset > words[wordOrder[toOrder]].textLength) {
    bounds.lastWordByteEndOffset = words[wordOrder[toOrder]].textLength;
  }
  const auto setLast = [&](const int order, const size_t end) {
    const WordRef& word = words[wordOrder[order]];
    toOrder = order;
    bounds.lastPageIdx = static_cast<uint8_t>(word.pageIdx);
    bounds.lastPageWordOrdinal = word.pageWordIndex;
    bounds.lastWordByteEndOffset = static_cast<uint16_t>(end);
  };
  // Widened words are punctuation-only, so a trim that empties one steps back to the full previous word.
  // Returns whether it stepped back.
  const auto trimLastTo = [&](const size_t end) {
    if (end == 0 && toOrder > fromOrder) {
      setLast(toOrder - 1, words[wordOrder[toOrder - 1]].textLength);
      return true;
    }
    bounds.lastWordByteEndOffset = static_cast<uint16_t>(end);
    return false;
  };

  if (!isSentenceStart(wordStore, wordOrder, fromOrder, toOrder, bounds.firstWordByteOffset)) {
    // Drop the first `?` of the trailing ?/quote run and everything after it.
    for (bool trimmed = true; trimmed;) {
      const char* text = wordStore.text(words[wordOrder[toOrder]]);
      const size_t end = bounds.lastWordByteEndOffset;
      size_t i = end;
      size_t questionAt = SIZE_MAX;
      while (i > 0) {
        if (text[i - 1] == '?') {
          questionAt = --i;
        } else if (const size_t q = quoteLengthBefore(text, i)) {
          i -= q;
        } else {
          break;
        }
      }
      // Stepped back: the previous word may end in ? too.
      trimmed = questionAt != SIZE_MAX && trimLastTo(questionAt);
    }
  }

  int quotes = 0;
  for (int order = fromOrder; order <= toOrder; ++order) {
    const WordRef& word = words[wordOrder[order]];
    const char* text = wordStore.text(word);
    const size_t begin = order == fromOrder ? std::min<size_t>(bounds.firstWordByteOffset, word.textLength) : 0;
    const size_t end = order == toOrder ? bounds.lastWordByteEndOffset : word.textLength;
    for (size_t i = end; i > begin;) {
      if (const size_t q = quoteLengthBefore(text, i); q && i - q >= begin) {
        ++quotes;
        i -= q;
      } else {
        --i;
      }
    }
  }
  if (quotes >= 2) return;

  if (const size_t q = quoteLengthBefore(wordStore.text(words[wordOrder[toOrder]]), bounds.lastWordByteEndOffset)) {
    if (fromOrder < toOrder || bounds.lastWordByteEndOffset - q >= bounds.firstWordByteOffset) {
      trimLastTo(bounds.lastWordByteEndOffset - q);
      return;
    }
  }
  const WordRef& first = words[wordOrder[fromOrder]];
  if (const size_t q = quoteLengthAt(wordStore.text(first), bounds.firstWordByteOffset, first.textLength)) {
    if (bounds.firstWordByteOffset + q >= first.textLength && fromOrder < toOrder) {
      const WordRef& next = words[wordOrder[++fromOrder]];
      bounds.firstPageIdx = static_cast<uint8_t>(next.pageIdx);
      bounds.firstPageWordOrdinal = next.pageWordIndex;
      bounds.firstWordByteOffset = 0;
    } else {
      bounds.firstWordByteOffset = static_cast<uint16_t>(bounds.firstWordByteOffset + q);
    }
  }
}

ClippingResult build(const ClipWordStore& wordStore, const uint16_t* wordOrder, const int fromOrder, const int toOrder,
                     const int startPageInSection, const int sectionPageCount, const SelectionBounds* selectionBounds,
                     const uint16_t tableSelection) {
  const auto& words = wordStore.words;
  std::string text;
  // Reserve once for the complete selection instead of repeatedly growing and
  // copying the result. The activity checks this same budget before assembly.
  text.reserve(allocationBudget(wordStore, wordOrder, fromOrder, toOrder, tableSelection).textCapacity);

  const WordRef& firstWord = words[wordOrder[fromOrder]];
  const WordRef& lastWord = words[wordOrder[toOrder]];
  uint16_t startPageWordIndex = firstWord.pageWordIndex;
  uint16_t endPageWordIndex = lastWord.pageWordIndex;
  uint16_t selectedWordCount = 0;
  uint32_t sourceStart = UINT32_MAX, sourceEnd = 0;
  bool allSourceRangesKnown = true;
  bool sourceMappingBlocked = false;
  for (int orderIdx = fromOrder; orderIdx <= toOrder; ++orderIdx) {
    const WordRef& word = words[wordOrder[orderIdx]];
    if (!isSelectedTableWord(word, tableSelection)) continue;
    selectedWordCount++;
    uint32_t selectedStart, selectedEnd;
    if (!selectedSourceRange(wordStore, word, selectionBounds, selectedStart, selectedEnd)) {
      allSourceRangesKnown = false;
      sourceMappingBlocked = true;
    } else if (selectedStart > selectedEnd || selectedEnd == UINT32_MAX) {
      allSourceRangesKnown = false;
    } else if (selectedStart < selectedEnd) {
      sourceStart = std::min(sourceStart, selectedStart);
      sourceEnd = std::max(sourceEnd, selectedEnd);
    }
    if (word.pageIdx == firstWord.pageIdx) {
      startPageWordIndex = std::min(startPageWordIndex, word.pageWordIndex);
    }
    if (word.pageIdx == lastWord.pageIdx) {
      endPageWordIndex = std::max(endPageWordIndex, word.pageWordIndex);
    }
  }

  const WordRef* previousWord = nullptr;
  bool previousEndsWithHyphen = false;
  bool previousInsertedHyphen = false;

  for (int orderIdx = fromOrder; orderIdx <= toOrder; ++orderIdx) {
    const WordRef& word = words[wordOrder[orderIdx]];
    if (!isSelectedTableWord(word, tableSelection)) continue;
    bool includesWordEnd = false;
    auto wordText = trimWordSpaces(selectedWordText(wordStore, word, selectionBounds, includesWordEnd));
    // A partial selection can itself end at an authored hyphen. The layout
    // hyphen is present only when the selected bytes reach the token's end.
    const bool endsWithHyphen = !wordText.empty() && wordText.back() == '-';
    const bool insertedHyphen = word.endsWithInsertedHyphen && includesWordEnd && endsWithHyphen;
    if (insertedHyphen) wordText.remove_suffix(1);

    if (!wordText.empty()) {
      if (!previousInsertedHyphen) {
        const bool yGap =
            previousWord && word.pageIdx == previousWord->pageIdx && word.y > previousWord->y + previousWord->h;
        const bool paragraphStart = previousWord && (hasEmSpace(wordStore.text(word)) || word.paragraphStart || yGap);
        const bool hasLayoutSpace = previousWord && hasLayoutSpaceBetween(*previousWord, word);
        const bool joinsAuthoredHyphen = previousEndsWithHyphen && !hasLayoutSpace &&
                                         !std::isspace(static_cast<unsigned char>(wordText.front())) &&
                                         !std::ispunct(static_cast<unsigned char>(wordText.front()));

        if (paragraphStart) {
          text += '\n';
        } else if (!text.empty() && !joinsAuthoredHyphen) {
          const bool attached = previousWord && areWordsVisuallyAttached(*previousWord, word);
          if (hasLayoutSpace || !attached) text += ' ';
        }
      }
      appendWordText(text, wordText);
    }

    previousWord = &word;
    previousEndsWithHyphen = endsWithHyphen;
    previousInsertedHyphen = insertedHyphen;
  }

  ClippingResult result{std::move(text),
                        static_cast<uint16_t>(startPageInSection + firstWord.pageIdx),
                        static_cast<uint16_t>(startPageInSection + lastWord.pageIdx),
                        static_cast<uint16_t>(std::max(1, sectionPageCount)),
                        startPageWordIndex,
                        endPageWordIndex,
                        UINT16_MAX,
                        tableSelection,
                        selectedWordCount};
  if (allSourceRangesKnown && sourceStart < sourceEnd) {
    result.sourceStart = sourceStart;
    result.sourceEnd = sourceEnd;
  } else if (sourceMappingBlocked) {
    result.sourceEnd = 0;  // Explicitly unresolvable: do not migrate to the whole outer word.
  }
  return result;
}

AllocationBudget allocationBudget(const ClipWordStore& wordStore, const uint16_t* wordOrder, const int fromOrder,
                                  const int toOrder, const uint16_t tableSelection) {
  AllocationBudget budget;
  for (int i = fromOrder; i <= toOrder; ++i) {
    const auto& word = wordStore.words[wordOrder[i]];
    if (!isSelectedTableWord(word, tableSelection)) continue;
    // Cleaning only removes bytes; allow one separator per selected word.
    budget.textCapacity += word.textLength + 1U;
  }
  return budget;
}

}  // namespace ClipTextBuilder
