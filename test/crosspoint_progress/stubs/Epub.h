#pragma once
#include <string>

class Epub {
 public:
  int getSpineItemsCount() const { return 10; }
  const std::string& getPath() const { return path; }
  const std::string& getCachePath() const { return cachePath; }

 private:
  std::string path = "/book.epub";
  std::string cachePath = "/.crossdink/epub_1";
};
