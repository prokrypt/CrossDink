#include "ChapterCss.h"

#include <FsHelpers.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <ZipFile.h>
#include <expat.h>
#include <strings.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string_view>
#include <vector>

#include "../Epub.h"
#include "HtmlInflateStream.h"
#include "css/CssParser.h"

namespace {
constexpr size_t MAX_SHEETS = 64;
constexpr size_t MAX_HREF_BYTES = 1024;
constexpr int PROBE_CHUNK_BYTES = 1024;

// The render task and the next-chapter worker may compile the same list at once.
std::mutex compileMutex;

std::string_view parentDir(const std::string_view path) {
  const auto slash = path.find_last_of('/');
  return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash + 1);
}

// Book-local path of a stylesheet reference; empty for external or unusable ones.
std::string resolveSheet(const std::string_view base, std::string_view href) {
  constexpr std::string_view spaces = " \r\n\t\f";
  const auto first = href.find_first_not_of(spaces);
  if (first == std::string_view::npos) return {};
  href = href.substr(first, href.find_last_not_of(spaces) - first + 1);
  href = href.substr(0, href.find_first_of("?#"));
  if (href.empty() || href.size() > MAX_HREF_BYTES || href.starts_with("//") ||
      href.find(':') != std::string_view::npos) {
    return {};
  }
  std::string path = href.front() == '/' ? std::string(href) : std::string(base) + std::string(href);
  path = FsHelpers::normalisePath(FsHelpers::decodeUriEscapes(path));
  return path.find('\0') == std::string::npos ? path : std::string{};
}

// Collects the <link rel="stylesheet"> paths of a chapter's <head>, in order.
struct LinkProbe {
  XML_Parser parser;
  std::string_view base;
  std::vector<std::string> paths;
  bool finished = false;

  void stop() {
    finished = true;
    XML_StopParser(parser, XML_FALSE);
  }

  static bool hasToken(std::string_view values, const std::string_view token) {
    while (!values.empty()) {
      const auto length = std::min(values.find_first_of(" \r\n\t"), values.size());
      if (length == token.size() && strncasecmp(values.data(), token.data(), length) == 0) return true;
      values.remove_prefix(std::min(length + 1, values.size()));
    }
    return false;
  }

  static void XMLCALL start(void* context, const char* tag, const char** attributes) {
    auto& self = *static_cast<LinkProbe*>(context);
    if (strcmp(tag, "body") == 0) self.stop();
    if (self.finished || strcmp(tag, "link") != 0) return;
    const char *rel = "", *href = "", *type = "";
    for (; attributes && *attributes; attributes += 2) {
      if (strcmp(attributes[0], "rel") == 0) rel = attributes[1];
      if (strcmp(attributes[0], "href") == 0) href = attributes[1];
      if (strcmp(attributes[0], "type") == 0) type = attributes[1];
    }
    if (!hasToken(rel, "stylesheet") || hasToken(rel, "alternate") || (*type && strcasecmp(type, "text/css") != 0)) {
      return;
    }
    if (self.paths.size() == MAX_SHEETS) {
      LOG_ERR("EBP", "Chapter links more than %u stylesheets", static_cast<unsigned>(MAX_SHEETS));
      self.stop();
      return;
    }
    // Repeats stay: A, B, A cascades differently from A, B.
    std::string path = resolveSheet(self.base, href);
    if (!path.empty()) self.paths.push_back(std::move(path));
  }

  static void XMLCALL end(void* context, const char* tag) {
    if (strcmp(tag, "head") == 0) static_cast<LinkProbe*>(context)->stop();
  }
};

// read(buffer, size) returns the bytes read, 0 at the end, or a negative number on failure.
template <typename Read>
bool findChapterSheets(const std::string& chapterHref, std::vector<std::string>& out, const Read& read) {
  LinkProbe probe{XML_ParserCreate(nullptr), parentDir(chapterHref), {}};
  if (!probe.parser) {
    LOG_ERR("EBP", "OOM: stylesheet link probe");
    return false;
  }
  XML_SetUserData(probe.parser, &probe);
  XML_SetElementHandler(probe.parser, LinkProbe::start, LinkProbe::end);
  bool ok = true;
  while (!probe.finished) {
    void* const buffer = XML_GetBuffer(probe.parser, PROBE_CHUNK_BYTES);
    const int length = buffer ? read(buffer, PROBE_CHUNK_BYTES) : -1;
    ok = length >= 0;
    if (!ok || length == 0) break;
    if (XML_ParseBuffer(probe.parser, length, XML_FALSE) == XML_STATUS_ERROR) {
      // Malformed markup keeps the links seen so far, as the layout pass keeps its text.
      ok = XML_GetErrorCode(probe.parser) != XML_ERROR_NO_MEMORY;
      break;
    }
  }
  XML_ParserFree(probe.parser);
  if (!ok) LOG_ERR("EBP", "Could not read stylesheet links: %s", chapterHref.c_str());
  out = std::move(probe.paths);
  return ok;
}
}  // namespace

bool Epub::parseChapterSheet(CssParser& parser, const std::string& cssPath, const std::string& tmpPath) const {
  HalFile file;
  if (!Storage.openFileForWrite("EBP", tmpPath, file)) return false;
  const bool extracted = readItemContentsToStream(cssPath, file, 1024);
  const bool closed = file.close();
  bool parsed = false;
  if (extracted && closed && Storage.openFileForRead("EBP", tmpPath, file)) {
    parsed = parser.loadFromStream(file, parentDir(cssPath));
    file.close();
  }
  Storage.remove(tmpPath.c_str());
  if (!parsed) LOG_ERR("EBP", "Could not use chapter stylesheet: %s", cssPath.c_str());
  return parsed;
}

std::unique_ptr<CssParser> Epub::loadChapterCss(const std::string& htmlPath, const std::string& chapterHref,
                                                HtmlInflateStream* stream) const {
  std::vector<std::string> sheets;
  bool found;
  if (stream) {
    found = findChapterSheets(chapterHref, sheets, [stream](void* buffer, const size_t size) {
      const auto length = static_cast<int>(stream->read(buffer, size));
      return stream->failed() ? -1 : length;
    });
    stream->rewind();
  } else {
    HalFile html;
    if (!Storage.openFileForRead("EBP", htmlPath, html)) return nullptr;
    found = findChapterSheets(chapterHref, sheets,
                              [&html](void* buffer, const size_t size) { return html.read(buffer, size); });
    html.close();
  }
  return found ? loadLinkedCss(std::move(sheets)) : nullptr;
}

std::unique_ptr<CssParser> Epub::loadSampleCss(std::string_view html, const std::string& chapterHref) const {
  std::vector<std::string> sheets;
  const bool found = findChapterSheets(chapterHref, sheets, [&html](void* buffer, const size_t size) {
    const size_t length = html.copy(static_cast<char*>(buffer), size);
    html.remove_prefix(length);
    return static_cast<int>(length);
  });
  return found ? loadLinkedCss(std::move(sheets)) : nullptr;
}

std::unique_ptr<CssParser> Epub::loadLinkedCss(std::vector<std::string> sheets) const {
  // Broken links and oversized sheets must not make the chapter unreadable.
  ChapterCssKey key;
  ZipFile::EntryIdentity id;
  const auto unusable = [this, &id](const std::string& path) {
    return !ZipFile(filepath).getFileIdentity(path.c_str(), id) || id.uncompressedSize > CssParser::maxSourceBytes();
  };
  std::vector<std::string> usable;
  for (auto& path : sheets) {
    if (unusable(path)) continue;
    key.add(id.crc32, id.uncompressedSize);
    usable.push_back(std::move(path));
  }
  sheets = std::move(usable);

  const auto makeParser = [](const std::string& path) {
    auto parser = makeUniqueNoThrow<CssParser>(path);
    if (!parser) LOG_ERR("EBP", "OOM: chapter CssParser");
    return parser;
  };
  // An empty parser still applies inline style attributes.
  if (sheets.empty()) return makeParser({});

  const std::lock_guard<std::mutex> lock(compileMutex);
  if (Storage.exists(key.bookMarker(cachePath).c_str())) {
    auto parser = makeParser(cachePath);
    if (!parser) return nullptr;
    if (parser->loadFromCache() && !parser->isCachePartial()) return parser;
  }
  const std::string dir = key.dir(cachePath);
  auto parser = makeParser(dir);
  if (!parser) return nullptr;
  // A partial cache is from a compile that ran short of memory or could not read a sheet: try again.
  if (parser->loadFromCache() && !parser->isCachePartial()) return parser;
  if (parser->inspectCache() == CssParser::CacheStatus::Complete) {
    LOG_ERR("EBP", "Could not load chapter CSS cache");
    return nullptr;
  }

  parser->clear();
  Storage.mkdir(dir.c_str());
  const std::string tmpPath = dir + "/.tmp.css";
  bool complete = true;
  for (size_t i = 0; i < sheets.size() && !parser->ruleLimitReached();) {
    if (!parseChapterSheet(*parser, sheets[i], tmpPath)) {
      // The rule cap is final for this content; anything else is worth another try later.
      if (!parser->ruleLimitReached()) complete = false;
    }
    std::vector<std::string> imports;
    for (const auto& href : parser->takeImports()) {
      std::string path = resolveSheet(parentDir(sheets[i]), href);
      // Already listed: found on an earlier round, or an import cycle.
      if (!path.empty() && std::find(sheets.begin(), sheets.end(), path) == sheets.end() && !unusable(path)) {
        imports.push_back(std::move(path));
      }
    }
    if (imports.empty() || sheets.size() + imports.size() > MAX_SHEETS) {
      ++i;
      continue;
    }
    // Imported rules rank below the importing sheet, so start over with them in front of it.
    sheets.insert(sheets.begin() + static_cast<std::ptrdiff_t>(i), std::make_move_iterator(imports.begin()),
                  std::make_move_iterator(imports.end()));
    parser->clear();
    complete = true;
    i = 0;
  }
  if (!parser->saveToCache(complete) || !parser->loadFromCache()) {
    LOG_ERR("EBP", "Could not store chapter CSS");
    return nullptr;
  }
  return parser;
}
