// Shows the pixels that the isolated thumbnailer prepared for Ctrl+Y. The
// interface never decodes the original file.
#pragma once

#include <ui/image_view.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// Deletes pixels that arrived after the user moved on.
inline void discardPreviewPixels(const std::string& file)
{
    if (file.find("/search-preview-") != std::string::npos)
        ::unlink(file.c_str());
}

// The file holds "CSP1", the width and the height (32 bits each) and then the
// premultiplied ARGB pixels. It is deleted as soon as it is open.
inline bool showPreviewPixels(cutefish::ui::ImageView& view, const std::string& file, double scale)
{
    constexpr uint32_t kMagic = 0x31505343; // "CSP1"
    constexpr uint32_t kMaxSide = 2048;
    if (file.find("/search-preview-") == std::string::npos)
        return false;
    const int fd = ::open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return false;
    ::unlink(file.c_str());

    std::array<uint32_t, 3> head {};
    std::vector<uint32_t> pixels;
    struct stat info {};
    bool ok = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode)
        && ::read(fd, head.data(), sizeof head) == static_cast<ssize_t>(sizeof head)
        && head[0] == kMagic && head[1] > 0 && head[2] > 0 && head[1] <= kMaxSide && head[2] <= kMaxSide;
    if (ok) {
        const size_t size = size_t(head[1]) * head[2] * sizeof(uint32_t);
        ok = info.st_size == static_cast<off_t>(sizeof head + size);
        if (ok) {
            pixels.resize(size / sizeof(uint32_t));
            ok = ::read(fd, pixels.data(), size) == static_cast<ssize_t>(size);
        }
    }
    ::close(fd);
    if (ok)
        view.setPixels(static_cast<int>(head[1]), static_cast<int>(head[2]), pixels.data(),
                       size_t(head[1]) * sizeof(uint32_t), true, scale);
    return ok;
}
