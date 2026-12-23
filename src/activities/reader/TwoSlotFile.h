#pragma once

#include <HalStorage.h>
#include <InPlaceFileWrite.h>
#include <Logging.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

#include "ProgressRecord.h"

// Two-slot in-place saves for small binary files (reading stats), the policy
// progress.bin uses (ProgressRecord.h): each save overwrites the older of
// `path` and `path.bak` in place, one write instead of the temp/backup/rename
// dance, and a torn write fails its CRC so the other slot, one save older, is
// read instead.
//
// A slot record is the payload followed by u32 sequence and u32 CRC-32 of
// payload + sequence (little endian). A file of any other size is a legacy
// payload from older firmware: it is returned as-is for the caller to validate
// and replaced by the first save.
namespace two_slot {

constexpr size_t TRAILER_BYTES = 8;
// Largest slot file: global stats v3 (159 B) plus the trailer. Callers static_assert their payload fits.
constexpr size_t MAX_FILE_BYTES = 168;
constexpr size_t MAX_PAYLOAD_BYTES = MAX_FILE_BYTES - TRAILER_BYTES;

struct SlotRead {
  progress_record::Slot slot;  // kind and seq only
  size_t size = 0;             // payload bytes; for a legacy file its full size (may exceed the buffer)
};

// Payload sizes the format grew from; records of these sizes are checked and ordered the same way.
using OlderSizes = std::initializer_list<size_t>;

// First sequence of a fresh pair. An older build that cannot order these longer records restarts
// at 1, so its first save never sits one step from the slot it leaves behind (see order()).
constexpr uint32_t FIRST_SEQ = 3;

struct Order {
  progress_record::SlotIndex newest;
  progress_record::SlotIndex target;  // slot the next save overwrites
  uint32_t nextSeq;
  bool olderBuildSavedLast;  // `newest` is the shorter record, saved after a rollback
};

// progress_record's order, except for a pair of records with different payload sizes. Records only
// grow, and an update writes its first longer one with the next sequence. Any other sequence means
// an older build took over: it sees the longer slots as legacy files and saves from sequence 1.
// shortcut: a pair last saved exactly once before that update can look updated; it reads one save old.
inline Order order(const SlotRead& primary, const SlotRead& backup) {
  using progress_record::SlotKind;
  const bool bothRecords = primary.slot.kind == SlotKind::Versioned && backup.slot.kind == SlotKind::Versioned;
  if (bothRecords && primary.size != backup.size) {
    const bool primaryShorter = primary.size < backup.size;
    const uint32_t shorterSeq = primaryShorter ? primary.slot.seq : backup.slot.seq;
    const uint32_t longerSeq = primaryShorter ? backup.slot.seq : primary.slot.seq;
    if (longerSeq != shorterSeq + 1) {
      return {primaryShorter ? progress_record::PRIMARY : progress_record::BACKUP,
              primaryShorter ? progress_record::BACKUP : progress_record::PRIMARY, shorterSeq + 1, true};
    }
  }
  const bool noRecord = primary.slot.kind != SlotKind::Versioned && backup.slot.kind != SlotKind::Versioned;
  return {progress_record::newest(primary.slot, backup.slot), progress_record::target(primary.slot, backup.slot),
          noRecord ? FIRST_SEQ : progress_record::nextSeq(primary.slot, backup.slot), false};
}

// Reads one slot file into buf (MAX_FILE_BYTES).
inline SlotRead readSlot(const char* tag, const char* path, size_t payloadSize, const OlderSizes olderPayloadSizes,
                         uint8_t* buf) {
  SlotRead read;
  // openFileForRead logs a failure for missing files; a missing slot is normal.
  if (!Storage.exists(path)) return read;
  HalFile file;
  if (!Storage.openFileForRead(tag, path, file)) return read;
  const size_t fileSize = file.fileSize();
  const size_t want = std::min(fileSize, MAX_FILE_BYTES);
  const int n = file.read(buf, want);
  file.close();
  if (n < 0 || static_cast<size_t>(n) != want) {
    LOG_ERR(tag, "Short read of %s", path);
    return read;
  }
  if (fileSize > TRAILER_BYTES && std::find(olderPayloadSizes.begin(), olderPayloadSizes.end(),
                                            fileSize - TRAILER_BYTES) != olderPayloadSizes.end())
    payloadSize = fileSize - TRAILER_BYTES;
  if (fileSize == payloadSize + TRAILER_BYTES) {
    if (progress_record::readU32(buf + payloadSize + 4) != progress_record::crc32(buf, payloadSize + 4)) {
      LOG_ERR(tag, "%s failed its CRC; using the other slot", path);
      return read;
    }
    read.slot.kind = progress_record::SlotKind::Versioned;
    read.slot.seq = progress_record::readU32(buf + payloadSize);
    read.size = payloadSize;
  } else if (fileSize > 0) {
    read.slot.kind = progress_record::SlotKind::Legacy;
    read.size = fileSize;
  }
  return read;
}

// Copies the newest slot that `accept` takes into out (MAX_PAYLOAD_BYTES) and
// returns its size, or 0 when neither slot is usable. `accept` sees the slot's
// bytes and size (a legacy size may exceed the bytes read). payloadSize is the
// current format's payload; only a file of that size (or one of olderPayloadSizes) plus the
// trailer is a slot record.
// Two buffers on the stack (336 B): reads run on the main or render task.
inline size_t read(const char* tag, const char* path, const char* backupPath, const size_t payloadSize,
                   bool (*accept)(const uint8_t* data, size_t size), uint8_t* out,
                   const OlderSizes olderPayloadSizes = {}) {
  uint8_t primaryBuf[MAX_FILE_BYTES];
  uint8_t backupBuf[MAX_FILE_BYTES];
  const SlotRead primary = readSlot(tag, path, payloadSize, olderPayloadSizes, primaryBuf);
  const SlotRead backup = readSlot(tag, backupPath, payloadSize, olderPayloadSizes, backupBuf);
  const Order slots = order(primary, backup);
  const bool backupFirst = slots.newest == progress_record::BACKUP;
  for (const bool useBackup : {backupFirst, !backupFirst}) {
    const SlotRead& slot = useBackup ? backup : primary;
    const uint8_t* data = useBackup ? backupBuf : primaryBuf;
    if (slot.slot.kind == progress_record::SlotKind::Invalid || !accept(data, slot.size)) continue;
    memcpy(out, data, std::min(slot.size, MAX_PAYLOAD_BYTES));
    if (slots.olderBuildSavedLast && useBackup == backupFirst) {
      // The fields the older build does not know are still in the slot it left.
      const SlotRead& longer = useBackup ? primary : backup;
      memcpy(out + slot.size, (useBackup ? primaryBuf : backupBuf) + slot.size, longer.size - slot.size);
      return longer.size;
    }
    return slot.size;
  }
  return 0;
}

// Saves payload into the older slot in place. Returns true without writing when
// the newest slot already holds these bytes.
inline bool write(const char* tag, const char* path, const char* backupPath, const uint8_t* payload,
                  const size_t payloadSize, const OlderSizes olderPayloadSizes = {}) {
  if (payloadSize > MAX_PAYLOAD_BYTES) {
    LOG_ERR(tag, "Slot payload too large: %u", static_cast<unsigned>(payloadSize));
    return false;
  }
  uint8_t primaryBuf[MAX_FILE_BYTES];
  uint8_t backupBuf[MAX_FILE_BYTES];
  const SlotRead primary = readSlot(tag, path, payloadSize, olderPayloadSizes, primaryBuf);
  const SlotRead backup = readSlot(tag, backupPath, payloadSize, olderPayloadSizes, backupBuf);
  const Order slots = order(primary, backup);
  if (slots.newest != progress_record::NONE) {
    const SlotRead& current = slots.newest == progress_record::PRIMARY ? primary : backup;
    const uint8_t* currentData = slots.newest == progress_record::PRIMARY ? primaryBuf : backupBuf;
    if (current.size == payloadSize && memcmp(currentData, payload, payloadSize) == 0) return true;
  }

  uint8_t* record = primaryBuf;  // reused: the comparison is done
  memcpy(record, payload, payloadSize);
  progress_record::writeU32(record + payloadSize, slots.nextSeq);
  progress_record::writeU32(record + payloadSize + 4, progress_record::crc32(record, payloadSize + 4));
  const char* target = slots.target == progress_record::PRIMARY ? path : backupPath;
  return writeFileInPlace(tag, target, record, payloadSize + TRAILER_BYTES);
}

}  // namespace two_slot
