// Installs a version that was already downloaded. It runs as root, so it does
// not believe in what the user sends: it copies the files, checks the signature
// again on its copy and only accepts a version after the installed one.
#pragma once

#include "platform.h"

#include <functional>
#include <string>
#include <sys/types.h>

namespace search_core {

// Also the exit status of the program.
enum class InstallResult {
    Done = 0,
    Untrusted = 10,
    NotNewer = 11,
    Busy = 12, // apt or dpkg is being used
    Conflict = 13, // the system cannot receive the package; nothing changed
    Failed = 14,
    Restored = 15, // the new version did not open, and the previous one is back
};

struct InstallHost {
    std::string key; // public key of the project
    // The version installed at this moment, or "" when it is not whole.
    std::function<std::string()> installed;
    fs::path work; // private to root, emptied at the end
    uid_t owner = 0; // of the files that were downloaded
    // Runs apt with these arguments and returns its exit status.
    std::function<int(const Argv& arguments)> apt;
    // True when the programs of this version start.
    std::function<bool(const std::string& version)> opens;
};

InstallResult install_update(const fs::path& folder, const InstallHost& host);

} // namespace search_core
