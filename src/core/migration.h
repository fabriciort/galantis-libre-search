// First-run migration from cutefish-search, the previous name of this program.
//
// The old directories are only read, never changed or removed. Each file is
// copied to a temporary name and renamed into place, so an interrupted run can
// simply be repeated. A marker in the data directory records the end.
#pragma once

#include <string>
#include <vector>

namespace search_core {

enum class MigrationStatus {
    NotNeeded, // no old data, or already migrated
    Completed,
    Failed, // may succeed later (disk full, I/O error): do not create new data
};

struct MigrationReport {
    MigrationStatus status = MigrationStatus::NotNeeded;
    std::vector<std::string> copied;
    std::vector<std::string> kept;    // already in the new directory
    std::vector<std::string> skipped; // damaged, or can be rebuilt
    std::string error;                // user-facing
};

// True when there is old data and no completed migration.
bool legacy_data_pending();
// Copies configuration, databases and thumbnails. Safe to run concurrently.
MigrationReport migrate_legacy_data();
// Stops the old service and resident of this user and disables the old
// autostart entry, so that nothing writes to the old directories any more.
void retire_legacy_session();
// True while something of the old package, already removed, still runs.
bool legacy_session_running();
// Everything, in order, and the global shortcut too. Returns false when the
// program must not go on.
bool migrate_from_legacy();

} // namespace search_core
