#include "file_meta.h"

#include "i18n.h"
#include "platform.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace search_core {
namespace {

uint16_t read_le16(const uint8_t* b)
{
    return static_cast<uint16_t>(b[0] | (static_cast<uint16_t>(b[1]) << 8));
}

uint16_t read_be16(const uint8_t* b)
{
    return static_cast<uint16_t>((static_cast<uint16_t>(b[0]) << 8) | b[1]);
}

uint32_t read_le24(const uint8_t* b)
{
    return static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8)
        | (static_cast<uint32_t>(b[2]) << 16);
}

uint32_t read_le32(const uint8_t* b)
{
    return static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8)
        | (static_cast<uint32_t>(b[2]) << 16) | (static_cast<uint32_t>(b[3]) << 24);
}

uint32_t read_be32(const uint8_t* b)
{
    return (static_cast<uint32_t>(b[0]) << 24) | (static_cast<uint32_t>(b[1]) << 16)
        | (static_cast<uint32_t>(b[2]) << 8) | static_cast<uint32_t>(b[3]);
}

std::optional<ImageDimensions> valid_dims(int64_t w, int64_t h)
{
    if (w <= 0 || h <= 0 || w > 65536 || h > 65536)
        return std::nullopt;
    return ImageDimensions{static_cast<int>(w), static_cast<int>(h)};
}

std::optional<ImageDimensions> parse_jpeg_dims(const uint8_t* data, size_t n)
{
    if (n < 4 || data[0] != 0xff || data[1] != 0xd8)
        return std::nullopt;
    size_t pos = 2;
    while (pos + 4 <= n) {
        if (data[pos] != 0xff) {
            ++pos;
            continue;
        }
        while (pos < n && data[pos] == 0xff)
            ++pos;
        if (pos >= n)
            break;
        const uint8_t marker = data[pos++];
        if (marker == 0xd9 || marker == 0xda) // EOI / SOS
            break;
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7))
            continue;
        if (pos + 2 > n)
            break;
        const size_t seg_len = read_be16(data + pos);
        if (seg_len < 2 || pos + seg_len > n)
            break;
        const bool is_sof = (marker >= 0xc0 && marker <= 0xc3)
            || (marker >= 0xc5 && marker <= 0xc7)
            || (marker >= 0xc9 && marker <= 0xcb)
            || (marker >= 0xcd && marker <= 0xcf);
        if (is_sof && seg_len >= 7) {
            const int h = read_be16(data + pos + 3);
            const int w = read_be16(data + pos + 5);
            return valid_dims(w, h);
        }
        pos += seg_len;
    }
    return std::nullopt;
}

std::optional<ImageDimensions> parse_webp_dims(const uint8_t* data, size_t n)
{
    if (n < 30 || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WEBP", 4) != 0)
        return std::nullopt;
    const uint8_t* chunk = data + 12;
    if (std::memcmp(chunk, "VP8X", 4) == 0 && n >= 30) {
        const uint32_t w = read_le24(data + 24) + 1;
        const uint32_t h = read_le24(data + 27) + 1;
        return valid_dims(w, h);
    }
    if (std::memcmp(chunk, "VP8L", 4) == 0 && n >= 25 && data[20] == 0x2f) {
        const uint32_t bits = read_le32(data + 21);
        const uint32_t w = (bits & 0x3fffu) + 1;
        const uint32_t h = ((bits >> 14) & 0x3fffu) + 1;
        return valid_dims(w, h);
    }
    if (std::memcmp(chunk, "VP8 ", 4) == 0 && n >= 30) {
        if (data[23] == 0x9d && data[24] == 0x01 && data[25] == 0x2a) {
            const uint32_t w = read_le16(data + 26) & 0x3fffu;
            const uint32_t h = read_le16(data + 28) & 0x3fffu;
            return valid_dims(w, h);
        }
    }
    return std::nullopt;
}

std::string lowercase_ext(std::string_view path)
{
    const size_t slash = path.find_last_of('/');
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot == std::string_view::npos || dot == 0)
        return {};
    return lower(name.substr(dot));
}

} // namespace

std::optional<ImageDimensions> read_image_dimensions(const std::string& path,
                                                     std::string_view mime)
{
    const std::string ext = lowercase_ext(path);
    const bool maybe_image = starts_with(mime, "image/")
        || ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp"
        || ext == ".gif" || ext == ".bmp";
    if (!maybe_image || mime == "image/svg+xml" || ext == ".svg")
        return std::nullopt;

    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::nullopt;
    // Read initial header chunk (enough for PNG/GIF/BMP/WebP and most JPEG SOF markers).
    std::array<uint8_t, 65536> buf{};
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    const auto n = static_cast<size_t>(in.gcount());
    if (n < 10)
        return std::nullopt;

    // PNG: 8-byte signature + IHDR chunk length/type + width/height (big-endian)
    static constexpr std::array<uint8_t, 8> kPngSig{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (n >= 24 && std::memcmp(buf.data(), kPngSig.data(), 8) == 0
        && std::memcmp(buf.data() + 12, "IHDR", 4) == 0) {
        return valid_dims(read_be32(buf.data() + 16), read_be32(buf.data() + 20));
    }
    // GIF: GIF87a / GIF89a
    if (n >= 10 && (std::memcmp(buf.data(), "GIF87a", 6) == 0 || std::memcmp(buf.data(), "GIF89a", 6) == 0)) {
        return valid_dims(read_le16(buf.data() + 6), read_le16(buf.data() + 8));
    }
    // BMP: BM + DIB header width/height
    if (n >= 26 && buf[0] == 'B' && buf[1] == 'M') {
        const int32_t w = static_cast<int32_t>(read_le32(buf.data() + 18));
        const int32_t h = static_cast<int32_t>(read_le32(buf.data() + 22));
        return valid_dims(w, h < 0 ? -static_cast<int64_t>(h) : static_cast<int64_t>(h));
    }
    if (auto dims = parse_webp_dims(buf.data(), n))
        return dims;
    if (auto dims = parse_jpeg_dims(buf.data(), n))
        return dims;
    return std::nullopt;
}

std::string friendly_file_type(std::string_view mime, std::string_view path, bool is_dir)
{
    if (is_dir)
        return tr("Folder");
    const std::string ext = lowercase_ext(path);

    if (mime == "image/png" || ext == ".png") return format(tr("{format} image"), {{"format", "PNG"}});
    if (mime == "image/jpeg" || ext == ".jpg" || ext == ".jpeg") return format(tr("{format} image"), {{"format", "JPEG"}});
    if (mime == "image/webp" || ext == ".webp") return format(tr("{format} image"), {{"format", "WebP"}});
    if (mime == "image/gif" || ext == ".gif") return format(tr("{format} image"), {{"format", "GIF"}});
    if (mime == "image/svg+xml" || ext == ".svg") return format(tr("{format} image"), {{"format", "SVG"}});
    if (mime == "image/bmp" || ext == ".bmp") return format(tr("{format} image"), {{"format", "BMP"}});
    if (starts_with(mime, "image/")) return tr("Image");

    if (mime == "application/pdf" || ext == ".pdf") return tr("PDF document");

    if (mime == "audio/mpeg" || ext == ".mp3") return format(tr("{format} audio"), {{"format", "MP3"}});
    if (mime == "audio/flac" || ext == ".flac") return format(tr("{format} audio"), {{"format", "FLAC"}});
    if (mime == "audio/ogg" || ext == ".ogg" || ext == ".opus") return format(tr("{format} audio"), {{"format", "OGG"}});
    if (mime == "audio/wav" || mime == "audio/x-wav" || ext == ".wav") return format(tr("{format} audio"), {{"format", "WAV"}});
    if (starts_with(mime, "audio/")) return tr("Audio");

    if (mime == "video/mp4" || ext == ".mp4" || ext == ".m4v") return format(tr("{format} video"), {{"format", "MP4"}});
    if (mime == "video/x-matroska" || ext == ".mkv") return format(tr("{format} video"), {{"format", "MKV"}});
    if (mime == "video/webm" || ext == ".webm") return format(tr("{format} video"), {{"format", "WebM"}});
    if (starts_with(mime, "video/")) return tr("Video");

    if (ext == ".md" || mime == "text/markdown") return "Markdown";
    if (ext == ".json" || mime == "application/json") return "JSON";
    if (ext == ".html" || ext == ".htm" || mime == "text/html") return tr("HTML page");
    if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".h" || ext == ".hpp") return tr("C++ source code");
    if (ext == ".py") return tr("Python script");
    if (ext == ".js" || ext == ".ts" || ext == ".mjs") return tr("JS/TS source code");
    if (ext == ".sh") return tr("Shell script");
    if (ext == ".txt" || mime == "text/plain") return tr("Text");
    if (starts_with(mime, "text/")) return tr("Text");

    if (ext == ".zip" || ext == ".tar" || ext == ".gz" || ext == ".xz" || ext == ".7z"
        || ext == ".rar" || mime == "application/zip" || mime == "application/gzip"
        || mime == "application/x-tar" || mime == "application/x-xz"
        || mime == "application/x-7z-compressed") {
        return tr("Archive");
    }
    if (ext == ".odt" || ext == ".doc" || ext == ".docx" || ext == ".rtf") return tr("Document");
    if (ext == ".ods" || ext == ".xls" || ext == ".xlsx" || ext == ".csv") return tr("Spreadsheet");
    if (ext == ".odp" || ext == ".ppt" || ext == ".pptx") return tr("Presentation");
    if (ext == ".deb") return tr("Debian package");

    return tr("File");
}

std::string compact_folder_label(std::string_view path)
{
    const std::string parent = path_parent(std::string(path));
    const std::string& home = home_directory();
    if (parent.empty())
        return {};
    if (parent == home)
        return tr("Home folder");
    if (starts_with(parent, home + "/"))
        return "~" + parent.substr(home.size());
    return parent;
}

std::string format_file_detail_line(const std::string& path, bool is_dir, int64_t size,
                                    double mtime, std::string_view mime,
                                    std::string_view snippet,
                                    std::optional<ImageDimensions> dims,
                                    std::time_t now)
{
    std::vector<std::string> parts;
    parts.push_back(friendly_file_type(mime, path, is_dir));
    if (!is_dir && dims && dims->width > 0 && dims->height > 0) {
        parts.push_back(format(tr("{width} × {height} px"),
                               {{"width", std::to_string(dims->width)}, {"height", std::to_string(dims->height)}}));
    }
    if (!is_dir && size >= 0) {
        const std::string sz = format_size(size);
        if (!sz.empty())
            parts.push_back(sz);
    }
    if (mtime > 1.0) {
        const std::string dt = format_moment(static_cast<std::time_t>(mtime), now);
        if (!dt.empty())
            parts.push_back(dt);
    }
    const std::string folder = compact_folder_label(path);
    if (!folder.empty())
        parts.push_back(folder);
    if (!snippet.empty())
        parts.push_back(std::string(snippet));
    return join(parts, " · ");
}

} // namespace search_core
