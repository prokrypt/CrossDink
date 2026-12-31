#pragma once

#include <Print.h>
#include <fcntl.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct HostFileData {
  std::vector<uint8_t> bytes;
  uint32_t modified = 0;
};

class HalFile : public Print {
 public:
  HalFile() = default;
  explicit HalFile(std::shared_ptr<HostFileData> data) : data_(std::move(data)) {}

  int read(void* output, const size_t length) {
    if (!data_) return 0;
    const size_t readable = std::min(length, data_->bytes.size() - std::min(cursor_, data_->bytes.size()));
    if (readable > 0) std::copy_n(data_->bytes.data() + cursor_, readable, static_cast<uint8_t*>(output));
    cursor_ += readable;
    return static_cast<int>(readable);
  }

  size_t write(const uint8_t value) override { return write(&value, 1); }
  size_t write(const uint8_t* input, const size_t length) override {
    if (!data_) return 0;
    if (cursor_ + length > data_->bytes.size()) data_->bytes.resize(cursor_ + length);
    std::copy_n(input, length, data_->bytes.begin() + static_cast<std::ptrdiff_t>(cursor_));
    cursor_ += length;
    return length;
  }
  size_t write(const void* input, const size_t length) { return write(static_cast<const uint8_t*>(input), length); }

  bool seekSet(const size_t position) {
    cursor_ = position;
    return static_cast<bool>(data_);
  }
  void flush() {}
  bool sync() const { return static_cast<bool>(data_); }
  bool close() {
    data_.reset();
    cursor_ = 0;
    return true;
  }
  size_t fileSize() const { return data_ ? data_->bytes.size() : 0; }
  uint64_t fileSize64() const { return fileSize(); }
  uint32_t modificationTime() const { return data_ ? data_->modified : 0; }
  // Directory listing is not modelled: synced-stats scans see an empty folder.
  bool isDirectory() const { return false; }
  HalFile openNextFile() { return {}; }
  size_t getName(char*, size_t) const { return 0; }
  explicit operator bool() const { return static_cast<bool>(data_); }

 private:
  std::shared_ptr<HostFileData> data_;
  size_t cursor_ = 0;
};

using FsFile = HalFile;

class HalStorage {
 public:
  void reset() {
    files_.clear();
    failRenameFrom_.clear();
    failRemovePath_.clear();
    twinOnly_.clear();
  }

  bool exists(const char* path) const { return files_.contains(path); }
  bool remove(const char* path) {
    if (failRemovePath_ == path) {
      failRemovePath_.clear();
      return false;
    }
    return files_.erase(path) > 0;
  }

  bool rename(const char* from, const char* to) {
    if (failRenameFrom_.erase(from) > 0) {
      return false;
    }
    const auto source = files_.find(from);
    if (source == files_.end() || files_.contains(to)) return false;
    files_[to] = source->second;
    files_.erase(source);
    return true;
  }

  template <typename Path>
  bool openFileForReadIfPresent(const char* moduleName, const Path& path, HalFile& file) {
    return openFileForRead(moduleName, path, file);
  }
  bool openFileForRead(const char*, const std::string& path, HalFile& file) {
    const auto found = files_.find(path);
    if (found == files_.end()) return false;
    file = HalFile(found->second);
    return true;
  }

  bool openFileForWrite(const char*, const std::string& path, HalFile& file) {
    auto data = std::make_shared<HostFileData>();
    files_[path] = data;
    file = HalFile(std::move(data));
    return true;
  }

  // In-place open (O_RDWR | O_CREAT): keeps existing bytes.
  HalFile open(const char* path, int = 0) {
    auto& data = files_[path];
    if (!data) data = std::make_shared<HostFileData>();
    return HalFile(data);
  }

  void setModified(const std::string& path, const uint32_t modified) { files_.at(path)->modified = modified; }

  // A /.crossdink path whose file stands for its /.crosspoint twin (HalStorage read-through).
  bool isTwinOnly(const char* path) const { return twinOnly_.contains(path); }
  void markTwinOnly(std::string path) { twinOnly_.insert(std::move(path)); }
  // Folder moves (StatsStorage::adoptFolder) are not exercised by these tests.
  void hideTwin(const char*) {}
  bool rmdir(const char*) { return true; }
  std::vector<std::string> paths() const {
    std::vector<std::string> out;
    // cppcheck-suppress useStlAlgorithm ; a plain copy of the keys
    for (const auto& entry : files_) out.push_back(entry.first);
    std::sort(out.begin(), out.end());
    return out;
  }

  void failNextRenameFrom(std::string path) { failRenameFrom_.insert(std::move(path)); }
  void failNextRemove(std::string path) { failRemovePath_ = std::move(path); }

 private:
  std::unordered_map<std::string, std::shared_ptr<HostFileData>> files_;
  std::unordered_set<std::string> failRenameFrom_;
  std::string failRemovePath_;
  std::unordered_set<std::string> twinOnly_;
};

inline HalStorage Storage;
