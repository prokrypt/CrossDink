#include "PassageLocator.h"

#include <algorithm>
#include <cstring>

#include "../htmlEntities.h"

namespace {

template <size_t N>
bool isOneOf(const char* name, const char* const (&tags)[N]) {
  return std::any_of(tags, tags + N, [name](const char* tag) { return strcmp(name, tag) == 0; });
}

// Text the layout parser never counts as visible.
constexpr const char* SKIPPED[] = {"head", "style", "script", "title", "rp", "rt"};
constexpr const char* COMPLEX[] = {"table", "li", "ruby"};
constexpr const char* HEADINGS[] = {"h1", "h2", "h3", "h4", "h5", "h6"};

}  // namespace

PassageLocator::PassageLocator(const uint32_t latestOffset, const IsHiddenFn isHidden, const void* context)
    : parser_(XML_ParserCreate(nullptr)), latestOffset_(latestOffset), isHidden_(isHidden), context_(context) {
  if (!parser_) return;
  XML_SetUserData(parser_, this);
  XML_SetElementHandler(parser_, startElement, endElement);
  XML_SetCharacterDataHandler(parser_, characterData);
  XML_SetDefaultHandlerExpand(parser_, defaultHandler);
}

PassageLocator::~PassageLocator() {
  if (parser_) XML_ParserFree(parser_);
}

bool PassageLocator::feed(const char* data, const int len, const bool isFinal) {
  if (!parser_ || done_) return true;
  return XML_Parse(parser_, data, len, isFinal ? XML_TRUE : XML_FALSE) == XML_STATUS_OK ||
         XML_GetErrorCode(parser_) == XML_ERROR_ABORTED;  // stopped in startElement: done
}

void XMLCALL PassageLocator::startElement(void* userData, const XML_Char* name, const XML_Char** atts) {
  auto* self = static_cast<PassageLocator*>(userData);
  const int depth = self->depth_++;
  if (self->skipDepth_ != INT_MAX) return;

  const char* classes = "";
  const char* style = "";
  bool hidden = isOneOf(name, SKIPPED);
  for (int i = 0; atts && atts[i]; i += 2) {
    if (strcmp(atts[i], "class") == 0) classes = atts[i + 1];
    if (strcmp(atts[i], "style") == 0) style = atts[i + 1];
    if (strcmp(atts[i], "hidden") == 0) hidden = true;
  }
  const bool table = strcmp(name, "table") == 0;
  if (hidden || (table && self->inTable_) ||
      (self->isHidden_ && self->isHidden_(self->context_, name, classes, style))) {
    self->skipDepth_ = depth;
    return;
  }

  const auto position = static_cast<uint32_t>(XML_GetCurrentByteIndex(self->parser_));
  const auto length = static_cast<uint32_t>(XML_GetCurrentByteCount(self->parser_));
  if (strcmp(name, "body") == 0 && self->bodyDepth_ == INT_MAX) {
    self->bodyDepth_ = depth;
    self->openTags_[0] = {0, position + length};
    return;
  }
  if (self->bodyDepth_ == INT_MAX) return;

  const int openTags = depth - self->bodyDepth_;  // the ancestors, <body> included
  if (strcmp(name, "p") == 0) {
    if (self->visibleOffset_ > self->latestOffset_) {
      self->done_ = true;
      XML_StopParser(self->parser_, XML_FALSE);
      return;
    }
    if (self->complexDepth_ == INT_MAX && !self->afterHeading_ && openTags <= PassageStart::MAX_OPEN_TAGS) {
      self->start_ = {position, self->visibleOffset_, static_cast<uint8_t>(openTags), self->openTags_};
    }
    self->afterHeading_ = false;
  }
  if (openTags < PassageStart::MAX_OPEN_TAGS) self->openTags_[openTags] = {position, length};
  if (self->complexDepth_ == INT_MAX && isOneOf(name, COMPLEX)) {
    self->complexDepth_ = depth;
  }
  if (table) self->inTable_ = true;
}

void XMLCALL PassageLocator::endElement(void* userData, const XML_Char* name) {
  auto* self = static_cast<PassageLocator*>(userData);
  const int depth = --self->depth_;
  if (self->skipDepth_ != INT_MAX) {
    if (self->skipDepth_ == depth) self->skipDepth_ = INT_MAX;
    return;
  }
  if (self->complexDepth_ == depth) self->complexDepth_ = INT_MAX;
  if (strcmp(name, "table") == 0) self->inTable_ = false;
  if (isOneOf(name, HEADINGS)) self->afterHeading_ = true;
}

void XMLCALL PassageLocator::characterData(void* userData, const XML_Char* text, const int len) {
  auto* self = static_cast<PassageLocator*>(userData);
  if (self->skipDepth_ != INT_MAX) return;
  for (int i = 0; i < len; ++i) {
    self->visibleOffset_ += (static_cast<uint8_t>(text[i]) & 0xC0) != 0x80;
  }
}

// Entities the file does not define count as the text the layout parser puts in their place.
void XMLCALL PassageLocator::defaultHandler(void* userData, const XML_Char* text, const int len) {
  if (len < 3 || text[0] != '&' || text[len - 1] != ';') return;
  const char* value = lookupHtmlEntity(text, static_cast<size_t>(len));
  characterData(userData, value ? value : text, value ? static_cast<int>(strlen(value)) : len);
}
