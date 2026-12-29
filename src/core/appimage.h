// Reads the shortcut and the icon inside an AppImage of type 2, which is a
// program followed by a squashfs image. Only the `thumbnailer` uses this, after
// giving up the file system and the network. The AppImage is never executed.
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace search_core {

class AppImageReader
{
public:
    // `file` stays open and belongs to the caller.
    explicit AppImageReader(int file);
    ~AppImageReader();
    AppImageReader(const AppImageReader&) = delete;
    AppImageReader& operator=(const AppImageReader&) = delete;

    // Whether the file has the mark of an AppImage, of any type.
    bool is_appimage() const { return m_marked; }
    // The .desktop file of the first folder. Nullopt when it cannot be read.
    std::optional<std::string> desktop_entry() const;
    // Gives the pictures that may be the icon, the best first, until `accept`
    // returns true. False when none was accepted.
    bool find_icon(const std::function<bool(std::string_view)>& accept) const;

private:
    struct Image;
    std::optional<std::string> read(const std::string& path, size_t limit) const;

    bool m_marked = false;
    std::unique_ptr<Image> m_image; // null when the squashfs cannot be read
};

} // namespace search_core
