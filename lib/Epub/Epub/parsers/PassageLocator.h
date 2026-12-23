#pragma once

#include <expat.h>

#include <array>
#include <climits>
#include <cstdint>

// Where a chapter layout can start without the text before it: the tags that are still
// open there are replayed from the file, then parsing goes on at the paragraph.
struct PassageStart {
  static constexpr uint8_t MAX_OPEN_TAGS = 12;
  struct Range {
    uint32_t pos;
    uint32_t len;
  };
  uint32_t paragraphByte = 0;  // the paragraph's '<'; 0 means "not found"
  uint32_t visibleOffset = 0;  // visible text before it, as ChapterHtmlSlimParser counts it
  uint8_t openTagCount = 0;
  std::array<Range, MAX_OPEN_TAGS> openTags{};  // [0] runs from the file start to the end of <body>
};

// Scans a chapter's XHTML, without layout, for the last paragraph that starts at or before a
// visible-text offset. Skips paragraphs whose layout depends on what surrounds them (tables,
// lists, right after a heading). The caller streams the file in, so this stays host-testable.
class PassageLocator {
 public:
  // True when the stylesheet hides the element: hidden text does not count.
  using IsHiddenFn = bool (*)(const void* context, const char* tag, const char* classes, const char* style);

  explicit PassageLocator(uint32_t latestOffset, IsHiddenFn isHidden = nullptr, const void* context = nullptr);
  ~PassageLocator();
  PassageLocator(const PassageLocator&) = delete;
  PassageLocator& operator=(const PassageLocator&) = delete;

  bool ok() const { return parser_ != nullptr; }
  // The scan has passed the offset: stop feeding.
  bool done() const { return done_; }
  // False on an XML error.
  bool feed(const char* data, int len, bool isFinal);
  const PassageStart& start() const { return start_; }

 private:
  static void XMLCALL startElement(void* userData, const XML_Char* name, const XML_Char** atts);
  static void XMLCALL endElement(void* userData, const XML_Char* name);
  static void XMLCALL characterData(void* userData, const XML_Char* text, int len);
  static void XMLCALL defaultHandler(void* userData, const XML_Char* text, int len);

  XML_Parser parser_ = nullptr;
  const uint32_t latestOffset_;
  const IsHiddenFn isHidden_;
  const void* const context_;
  PassageStart start_;
  std::array<PassageStart::Range, PassageStart::MAX_OPEN_TAGS> openTags_{};
  uint32_t visibleOffset_ = 0;
  int depth_ = 0;
  int bodyDepth_ = INT_MAX;
  int skipDepth_ = INT_MAX;     // inside text that does not count
  int complexDepth_ = INT_MAX;  // inside a table, list item or ruby
  bool inTable_ = false;
  bool afterHeading_ = false;
  bool done_ = false;
};
