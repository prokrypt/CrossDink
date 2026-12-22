#pragma once

#include <cstddef>
#include <cstdint>

// Copies the current global stats to /.crossdink-stats-backup/ using a dated or
// incrementing filename. Returns true on success. When outFileName is provided,
// it receives the written filename without the directory prefix.
bool backupGlobalStats(bool manual, char* outFileName = nullptr, size_t outFileNameLen = 0);

// Reads the newest backup `accept` takes into out. Returns its size, or 0.
size_t readNewestStatsBackup(bool (*accept)(const uint8_t* data, size_t size), uint8_t* out, size_t capacity);

// Deletes oldest backup files beyond the keep count. Returns the number removed.
int pruneBackups(int keep = 7);
