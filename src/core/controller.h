// Session controller: the resident process that owns the toolkit overlay and
// answers the command line.
#pragma once

#include "engine.h"
#include "json_util.h"
#include "platform.h"

#include <atomic>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

// The search sources, in the order the overlay indexes them.
extern const std::vector<std::string> kModes;

// The overlay executable, overridable through GALANTIS_SEARCH_OVERLAY for tests.
std::string overlay_path();

// One result as the overlay draws it.
Json row(const SearchResult& result, std::string_view text, const SearchEngine* engine = nullptr);
// The excerpt the overlay shows on demand.
// Text for Ctrl+Y. `image` is true when a picture follows (see PreviewWorker).
Json preview(const SearchResult& result, const std::atomic<bool>* cancel = nullptr);
int run_overlay();
int controller_main(int argc, char** argv);

} // namespace search_core
