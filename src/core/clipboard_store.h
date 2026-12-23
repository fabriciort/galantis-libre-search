// Clipboard history store and the Wayland/X11 clipboard readers and writers.
#pragma once

#include "config.h"
#include "platform.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

struct ClipboardEntry {
    int64_t id = 0;
    std::string content;
    std::string preview;
    std::string content_hash;
    double created_at = 0;
    size_t char_count = 0;
};

// Reads the compositor's text entries in place, without mirroring history.
std::vector<ClipboardEntry> system_clipboard_history(std::string_view query, size_t limit,
                                             const fs::path& folder = {});
// Prunes Cutefish's native clipboard history directory to at most `max_items`
// newest entries atomically and deletes orphaned payload files. Returns the
// number of removed entries.
size_t prune_native_history(size_t max_items, const fs::path& folder = {});
void clear_native_history(const fs::path& folder = {});
bool native_history_active(const fs::path& folder = {});
size_t native_history_count(const fs::path& folder = {});

bool write_system_clipboard(std::string_view text);

class ClipboardStore
{
public:
    explicit ClipboardStore(const SearchConfig& config, const fs::path& db_path = {});
    ~ClipboardStore();
    ClipboardStore(const ClipboardStore&) = delete;
    ClipboardStore& operator=(const ClipboardStore&) = delete;

    void set_config(const SearchConfig& config);
    bool add_text(std::string_view text);
    std::vector<ClipboardEntry> search(std::string_view query = {}, size_t limit = 20) const;
    void prune();
    void clear();

    const fs::path& path() const { return m_path; }

private:
    SearchConfig m_config;
    fs::path m_path;
    void init_db() const;
};

} // namespace search_core
