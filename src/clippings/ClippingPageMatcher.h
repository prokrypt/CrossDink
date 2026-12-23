#pragma once

#include <Epub/Page.h>
#include <Epub/blocks/TextBlock.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <string>
#include <type_traits>

#include "ClippingHighlightGeometry.h"
#include "ClippingMatchTracker.h"
#include "ClippingTextMatcher.h"

// Finds a saved clipping's text among the words of laid-out pages.
// Pages is a Page or a view over several; it needs forEachTextLine().

inline bool hasEmSpacePrefix(const char* text) {
  return text && static_cast<unsigned char>(text[0]) == 0xE2 && static_cast<unsigned char>(text[1]) == 0x80 &&
         static_cast<unsigned char>(text[2]) == 0x83;
}

inline bool hasEmSpacePrefix(const std::string& text) { return text.size() >= 3 && hasEmSpacePrefix(text.c_str()); }

struct ClippingPageMatch {
  uint32_t sourceStart = UINT32_MAX;
  uint32_t sourceEnd = UINT32_MAX;
  uint16_t startWord = 0;
  uint16_t endWord = 0;
  uint16_t tableSelection = UINT16_MAX;
  bool startsAtClipStart = false;
  bool reachesClipEnd = false;
};

inline bool isUtf8SpaceAt(const char* cursor, size_t& advance) {
  const auto c = static_cast<unsigned char>(cursor[0]);
  if (c == 0xC2 && cursor[1] != '\0' && static_cast<unsigned char>(cursor[1]) == 0xA0) {
    advance = 2;
    return true;
  }
  if (c == 0xE2 && cursor[1] != '\0' && cursor[2] != '\0' && static_cast<unsigned char>(cursor[1]) == 0x80) {
    const auto c2 = static_cast<unsigned char>(cursor[2]);
    if (c2 == 0x83 || c2 == 0xAF) {
      advance = 3;
      return true;
    }
  }
  return false;
}

inline bool nextClipToken(const char*& cursor, const char*& tokenStart, size_t& tokenLen) {
  while (*cursor != '\0') {
    size_t advance = 0;
    if (std::isspace(static_cast<unsigned char>(*cursor)) || isUtf8SpaceAt(cursor, advance)) {
      cursor += advance > 0 ? advance : 1;
      continue;
    }
    break;
  }
  if (*cursor == '\0') {
    tokenStart = nullptr;
    tokenLen = 0;
    return false;
  }

  tokenStart = cursor;
  while (*cursor != '\0') {
    size_t advance = 0;
    if (std::isspace(static_cast<unsigned char>(*cursor)) || isUtf8SpaceAt(cursor, advance)) {
      break;
    }
    cursor++;
  }
  tokenLen = static_cast<size_t>(cursor - tokenStart);
  return true;
}

inline uint16_t countClipTokens(const std::string& text) {
  uint16_t count = 0;
  const char* cursor = text.c_str();
  const char* token = nullptr;
  size_t len = 0;
  while (nextClipToken(cursor, token, len) && count < UINT16_MAX) {
    count++;
  }
  return count;
}

inline bool advanceClipCursorToToken(const std::string& text, const uint16_t targetIndex, const char*& cursor,
                                     const char*& tokenStart, size_t& tokenLen) {
  cursor = text.c_str();
  uint16_t index = 0;
  while (nextClipToken(cursor, tokenStart, tokenLen)) {
    if (index == targetIndex) {
      return true;
    }
    index++;
  }
  tokenStart = nullptr;
  tokenLen = 0;
  return false;
}

inline ClippingTextMatcher::TokenFragmentResult matchPageWordToToken(const TextBlock& block, const uint16_t wordIndex,
                                                                     const char* token, const size_t tokenLen,
                                                                     const size_t tokenOffset = 0) {
  const char* word = block.wordText(wordIndex);
  const char* visibleWord = word + (hasEmSpacePrefix(word) ? 3 : 0);
  return ClippingTextMatcher::matchTokenFragmentWithLength(visibleWord, block.wordEndsWithInsertedHyphen(wordIndex),
                                                           token, tokenLen, tokenOffset);
}

template <typename Pages, typename Callback>
bool forEachPageTextLine(const Pages& page, Callback&& callback) {
  using CallbackType = std::remove_reference_t<Callback>;
  return page.forEachTextLine(
      [](const PageTextLine& line, void* context) { return (*static_cast<CallbackType*>(context))(line); }, &callback);
}

template <typename Pages, typename Callback>
bool forEachVisiblePageWord(const Pages& page, Callback&& callback) {
  uint16_t wordIndex = 0;
  return forEachPageTextLine(page, [&](const PageTextLine& line) {
    const auto& block = *line.block;
    const uint16_t count = block.wordCount();
    for (uint16_t i = 0; i < count; ++i) {
      const char* word = block.wordText(i);
      const char* visibleWord = word + (hasEmSpacePrefix(word) ? 3 : 0);
      bool hasVisibleText = false;
      for (const char* p = visibleWord; *p != '\0'; ++p) {
        if (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
          hasVisibleText = true;
          break;
        }
      }
      if (!hasVisibleText) continue;

      if (!callback(wordIndex, line, block, i)) {
        return false;
      }
      wordIndex++;
    }
    return true;
  });
}

template <typename Pages>
bool matchClipRunFromPageWord(const Pages& page, const std::string& clippingText, const uint16_t startPageWord,
                              const uint16_t startClipToken, const uint16_t minPartialMatch,
                              const uint8_t expectedTableColumn, ClippingPageMatch& match,
                              const bool allowShortBoundary = false) {
  const char* cursor = nullptr;
  const char* token = nullptr;
  size_t tokenLen = 0;
  if (!advanceClipCursorToToken(clippingText, startClipToken, cursor, token, tokenLen)) {
    return false;
  }

  uint16_t matchedTokens = 0;
  uint16_t lastWord = startPageWord;
  size_t tokenOffset = 0;
  bool reachedClipEnd = false;
  bool stoppedByMismatch = false;
  uint16_t tableSelection = UINT16_MAX;
  const bool tableColumnOnly = expectedTableColumn != UINT8_MAX;

  forEachVisiblePageWord(
      page, [&](const uint16_t wordIndex, const PageTextLine& line, const TextBlock& block, const size_t i) {
        if (wordIndex < startPageWord) {
          return true;
        }
        if (tableColumnOnly && wordIndex == startPageWord) {
          tableSelection = line.tableSelection;
          if (!ClippingHighlightGeometry::matchesTableColumn(
                  expectedTableColumn, static_cast<uint8_t>(tableSelection % TableFragmentRow::MAX_SERIALIZED_CELLS),
                  TableFragmentRow::MAX_SERIALIZED_CELLS)) {
            return false;
          }
        }
        if (tableColumnOnly && !ClippingHighlightGeometry::matchesTableSelection(tableSelection, line.tableSelection)) {
          return true;
        }

        const auto fragmentResult = matchPageWordToToken(block, static_cast<uint16_t>(i), token, tokenLen, tokenOffset);
        if (fragmentResult.match == ClippingTextMatcher::TokenFragmentMatch::MISMATCH) {
          stoppedByMismatch = true;
          return false;
        }

        lastWord = wordIndex;
        if (fragmentResult.match == ClippingTextMatcher::TokenFragmentMatch::CONTINUES_TOKEN) {
          tokenOffset += fragmentResult.tokenBytes;
          return true;
        }

        matchedTokens++;
        tokenOffset = 0;
        if (!nextClipToken(cursor, token, tokenLen)) {
          reachedClipEnd = true;
          return false;
        }
        return true;
      });

  if (matchedTokens == 0) {
    return false;
  }

  if (stoppedByMismatch) {
    return false;
  }

  if (!ClippingTextMatcher::isReliableRun(startClipToken, reachedClipEnd, matchedTokens, minPartialMatch) &&
      !(allowShortBoundary && (startClipToken == 0 || startPageWord == 0))) {
    return false;
  }

  match.startWord = startPageWord;
  match.endWord = lastWord;
  match.tableSelection = tableSelection;
  match.startsAtClipStart = startClipToken == 0;
  match.reachesClipEnd = reachedClipEnd;
  return true;
}

template <typename Pages>
bool findClippingTextInPages(const Pages& page, const std::string& clippingText, ClippingPageMatch& match,
                             bool* uniqueMatch = nullptr, const uint8_t expectedTableColumn = UINT8_MAX,
                             const bool allowShortBoundary = false, const uint16_t requiredBoundary = UINT16_MAX) {
  if (clippingText.empty()) return false;

  const uint16_t tokenCount = countClipTokens(clippingText);
  if (tokenCount == 0) return false;
  const uint16_t minPartialMatch = std::min<uint16_t>(tokenCount, 3);
  const bool tableColumnOnly = expectedTableColumn != UINT8_MAX;

  ClippingMatchTracker matches;

  forEachVisiblePageWord(
      page, [&](const uint16_t wordIndex, const PageTextLine& line, const TextBlock& block, const size_t i) {
        if (tableColumnOnly && (!ClippingHighlightGeometry::isTableColumnCandidate(line.tableSelection) ||
                                line.tableSelection % TableFragmentRow::MAX_SERIALIZED_CELLS != expectedTableColumn)) {
          return true;
        }
        const char* cursor = clippingText.c_str();
        const char* token = nullptr;
        size_t tokenLen = 0;
        uint16_t tokenIndex = 0;
        while (nextClipToken(cursor, token, tokenLen)) {
          if (tokenIndex >= tokenCount) {
            break;
          }
          ClippingPageMatch candidate;
          if (matchPageWordToToken(block, static_cast<uint16_t>(i), token, tokenLen).match !=
                  ClippingTextMatcher::TokenFragmentMatch::MISMATCH &&
              matchClipRunFromPageWord(page, clippingText, wordIndex, tokenIndex, minPartialMatch, expectedTableColumn,
                                       candidate, allowShortBoundary) &&
              (requiredBoundary == UINT16_MAX ||
               (candidate.startWord < requiredBoundary && candidate.endWord >= requiredBoundary))) {
            if (matches.record(candidate.startWord, candidate.endWord)) {
              match = candidate;
            }
            if (!uniqueMatch || !matches.unique()) {
              return false;
            }
          }
          tokenIndex++;
        }
        return true;
      });

  if (uniqueMatch) {
    *uniqueMatch = matches.unique();
  }
  return matches.found();
}

// A view over already-loaded consecutive pages; words are visited without copying text.
struct AdjacentClippingPages {
  std::array<const Page*, 3> pages{};

  bool forEachTextLine(bool (*callback)(const PageTextLine&, void*), void* context) const {
    return std::all_of(pages.begin(), pages.end(),
                       [&](const Page* page) { return !page || page->forEachTextLine(callback, context); });
  }
};

// The clipping's whole text, found at exactly one place. runsOffEnd: it may
// start here and go on after the last page.
template <typename Pages>
bool findWholeClippingInPages(const Pages& pages, const std::string& clippingText, const uint8_t expectedTableColumn,
                              ClippingPageMatch& match, bool& runsOffEnd) {
  runsOffEnd = false;
  const char* cursor = clippingText.c_str();
  const char* token = nullptr;
  size_t tokenLen = 0;
  if (!nextClipToken(cursor, token, tokenLen)) return false;

  ClippingMatchTracker matches;
  forEachVisiblePageWord(pages, [&](const uint16_t word, const PageTextLine&, const TextBlock& block, const size_t i) {
    ClippingPageMatch candidate;
    if (matchPageWordToToken(block, static_cast<uint16_t>(i), token, tokenLen).match ==
            ClippingTextMatcher::TokenFragmentMatch::MISMATCH ||
        !matchClipRunFromPageWord(pages, clippingText, word, 0, 1, expectedTableColumn, candidate)) {
      return true;
    }
    if (!candidate.reachesClipEnd) {
      runsOffEnd = true;
    } else if (matches.record(candidate.startWord, candidate.endWord)) {
      match = candidate;
    }
    return true;
  });
  return matches.unique();
}

// Chapter source positions covered by the matched words. False when a word has none.
template <typename Pages>
bool clippingMatchSourceRange(const Pages& pages, const ClippingPageMatch& match, uint32_t& start, uint32_t& end) {
  start = UINT32_MAX;
  end = 0;
  const bool complete = forEachVisiblePageWord(
      pages, [&](const uint16_t word, const PageTextLine& line, const TextBlock& block, const size_t i) {
        if (word < match.startWord || word > match.endWord ||
            !ClippingHighlightGeometry::matchesTableSelection(match.tableSelection, line.tableSelection)) {
          return true;
        }
        const auto source = block.wordSourceRange(static_cast<uint16_t>(i));
        if (!source.known()) return false;
        if (source.valid()) {
          start = std::min(start, source.start);
          end = std::max(end, source.end);
        }
        return true;
      });
  return complete && start < end;
}
