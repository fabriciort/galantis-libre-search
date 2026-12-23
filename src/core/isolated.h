// Reads untrusted files through the `thumbnailer` program (main_thumbnailer.cpp).
#pragma once

#include "platform.h"

#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace search_core {

// Runs one mode of the thumbnailer on `source`, writing to a new file. False
// when it fails, takes too long or `cancel` becomes true; no file is left then.
bool run_thumbnailer(const Argv& mode, const fs::path& source, const fs::path& output,
                     std::chrono::milliseconds timeout, const std::atomic<bool>* cancel = nullptr);

// The start of a text file, at most 4 KB. Nullopt when it cannot be read or is
// not text.
std::optional<std::string> isolated_text(const fs::path& source, const std::atomic<bool>* cancel = nullptr);

// Files prepared for one preview, in the runtime directory.
inline constexpr std::string_view kPreviewPrefix = "search-preview-";

} // namespace search_core
