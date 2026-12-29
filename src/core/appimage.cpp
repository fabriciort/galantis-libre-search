#include "appimage.h"

#include <sqfs/compressor.h>
#include <sqfs/data_reader.h>
#include <sqfs/dir.h>
#include <sqfs/dir_reader.h>
#include <sqfs/error.h>
#include <sqfs/inode.h>
#include <sqfs/io.h>
#include <sqfs/super.h>

#include <elf.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

namespace search_core {
namespace {

constexpr size_t kMaxEntry = 256UL * 1024UL;
constexpr size_t kMaxIcon = 16UL * 1024UL * 1024UL;
constexpr int kMaxLinks = 16;
constexpr size_t kMaxParts = 64;
constexpr int kMaxNames = 4096;

bool read_at(int file, uint64_t offset, void* buffer, size_t size)
{
    auto* out = static_cast<char*>(buffer);
    while (size > 0) {
        const ssize_t got = ::pread(file, out, size, static_cast<off_t>(offset));
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            return false;
        out += got;
        offset += static_cast<uint64_t>(got);
        size -= static_cast<size_t>(got);
    }
    return true;
}

// Where the program ends and the squashfs begins: after the section headers.
template<typename Header>
std::optional<uint64_t> end_of_program(int file)
{
    Header header {};
    if (!read_at(file, 0, &header, sizeof header))
        return std::nullopt;
    return static_cast<uint64_t>(header.e_shoff)
        + static_cast<uint64_t>(header.e_shentsize) * static_cast<uint64_t>(header.e_shnum);
}

// The part of the file that has the squashfs, as libsquashfs reads it.
struct Slice {
    sqfs_file_t base {}; // first, because the library only knows this part
    int file = -1;
    uint64_t start = 0;
    uint64_t size = 0;
};

int slice_read(sqfs_file_t* self, sqfs_u64 offset, void* buffer, size_t size)
{
    const auto* slice = reinterpret_cast<const Slice*>(self);
    if (offset > slice->size || size > slice->size - offset)
        return SQFS_ERROR_OUT_OF_BOUNDS;
    return read_at(slice->file, slice->start + offset, buffer, size) ? 0 : SQFS_ERROR_IO;
}

struct Free {
    void operator()(sqfs_inode_generic_t* inode) const { sqfs_free(inode); }
    void operator()(sqfs_dir_entry_t* entry) const { sqfs_free(entry); }
};
struct Destroy {
    template<typename Object>
    void operator()(Object* object) const { sqfs_destroy(object); }
};
using Inode = std::unique_ptr<sqfs_inode_generic_t, Free>;

std::deque<std::string> parts_of(std::string_view path)
{
    std::deque<std::string> parts;
    while (!path.empty()) {
        const size_t end = std::min(path.find('/'), path.size());
        if (end > 0)
            parts.emplace_back(path.substr(0, end));
        path.remove_prefix(std::min(end + 1, path.size()));
    }
    return parts;
}

// "Icon=" of the shortcut, as a name without folder and extension.
std::string icon_name(std::string_view entry)
{
    while (!entry.empty()) {
        const size_t end = std::min(entry.find('\n'), entry.size());
        std::string_view line = entry.substr(0, end);
        entry.remove_prefix(std::min(end + 1, entry.size()));
        if (!line.starts_with("Icon="))
            continue;
        line.remove_prefix(5);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.remove_suffix(1);
        if (const size_t slash = line.rfind('/'); slash != std::string_view::npos)
            line.remove_prefix(slash + 1);
        for (const std::string_view extension : {".png", ".svg"}) {
            if (line.ends_with(extension))
                line.remove_suffix(extension.size());
        }
        return std::string(line);
    }
    return {};
}

} // namespace

struct AppImageReader::Image {
    Slice slice;
    sqfs_super_t super {};
    std::unique_ptr<sqfs_compressor_t, Destroy> compressor;
    std::unique_ptr<sqfs_dir_reader_t, Destroy> folders;
    std::unique_ptr<sqfs_data_reader_t, Destroy> files;

    bool open()
    {
        slice.base.base.destroy = [](sqfs_object_t*) {};
        slice.base.read_at = slice_read;
        slice.base.write_at = [](sqfs_file_t*, sqfs_u64, const void*, size_t) { return int {SQFS_ERROR_IO}; };
        slice.base.get_size = [](const sqfs_file_t* self) -> sqfs_u64 {
            return reinterpret_cast<const Slice*>(self)->size;
        };
        slice.base.truncate = [](sqfs_file_t*, sqfs_u64) { return int {SQFS_ERROR_IO}; };
        if (sqfs_super_read(&super, &slice.base) != 0)
            return false;

        sqfs_compressor_config_t config;
        sqfs_compressor_t* made = nullptr;
        if (sqfs_compressor_config_init(&config, static_cast<SQFS_COMPRESSOR>(super.compression_id),
                                        super.block_size, SQFS_COMP_FLAG_UNCOMPRESS) != 0
            || sqfs_compressor_create(&config, &made) != 0)
            return false;
        compressor.reset(made);
        folders.reset(sqfs_dir_reader_create(&super, compressor.get(), &slice.base, 0));
        files.reset(sqfs_data_reader_create(&slice.base, super.block_size, compressor.get(), 0));
        return folders && files && sqfs_data_reader_load_fragment_table(files.get(), &super) == 0;
    }

    Inode at(const std::string& path) const
    {
        sqfs_inode_generic_t* found = nullptr;
        const int error = path.empty()
            ? sqfs_dir_reader_get_root_inode(folders.get(), &found)
            : sqfs_dir_reader_find_by_path(folders.get(), nullptr, path.c_str(), &found);
        return Inode(error == 0 ? found : nullptr);
    }

    // Follows links, which stay inside the image.
    Inode follow(std::string_view path) const
    {
        std::deque<std::string> pending = parts_of(path);
        std::vector<std::string> done;
        Inode inode = at({});
        int links = 0;
        while (inode && !pending.empty()) {
            const std::string part = std::move(pending.front());
            pending.pop_front();
            if (part == ".")
                continue;
            if (part == "..") {
                if (!done.empty())
                    done.pop_back();
            } else {
                done.push_back(part);
            }
            std::string joined;
            for (const std::string& name : done)
                joined += (joined.empty() ? "" : "/") + name;
            inode = at(joined);
            if (!inode)
                return nullptr;
            const bool plain = inode->base.type == SQFS_INODE_SLINK;
            if (!plain && inode->base.type != SQFS_INODE_EXT_SLINK)
                continue;
            const size_t length = plain ? inode->data.slink.target_size : inode->data.slink_ext.target_size;
            const std::string target(reinterpret_cast<const char*>(inode->extra), length);
            std::deque<std::string> next = parts_of(target);
            if (++links > kMaxLinks || next.size() + pending.size() > kMaxParts)
                return nullptr;
            done.pop_back();
            if (target.starts_with('/'))
                done.clear();
            pending.insert(pending.begin(), next.begin(), next.end());
        }
        return inode;
    }

    std::vector<std::string> root_names() const
    {
        std::vector<std::string> names;
        const Inode root = at({});
        if (!root || sqfs_dir_reader_open_dir(folders.get(), root.get(), 0) != 0)
            return names;
        for (int i = 0; i < kMaxNames; ++i) {
            sqfs_dir_entry_t* next = nullptr;
            if (sqfs_dir_reader_read(folders.get(), &next) != 0)
                break;
            const std::unique_ptr<sqfs_dir_entry_t, Free> entry(next);
            names.emplace_back(reinterpret_cast<const char*>(entry->name), size_t {entry->size} + 1);
        }
        return names;
    }
};

AppImageReader::AppImageReader(int file)
{
    std::array<unsigned char, 11> start {};
    struct stat info {};
    if (::fstat(file, &info) != 0 || !S_ISREG(info.st_mode) || !read_at(file, 0, start.data(), start.size())
        || std::memcmp(start.data(), ELFMAG, SELFMAG) != 0 || start[8] != 'A' || start[9] != 'I'
        || (start[10] != 1 && start[10] != 2))
        return;
    m_marked = true;
    if (start[10] != 2 || start[EI_DATA] != ELFDATA2LSB)
        return;
    const auto end = start[EI_CLASS] == ELFCLASS64 ? end_of_program<Elf64_Ehdr>(file)
                                                   : end_of_program<Elf32_Ehdr>(file);
    const auto size = static_cast<uint64_t>(info.st_size);
    if (!end || *end >= size)
        return;
    auto image = std::make_unique<Image>();
    image->slice.file = file;
    image->slice.start = *end;
    image->slice.size = size - *end;
    if (image->open())
        m_image = std::move(image);
}

AppImageReader::~AppImageReader() = default;

std::optional<std::string> AppImageReader::read(const std::string& path, size_t limit) const
{
    const Inode inode = m_image ? m_image->follow(path) : nullptr;
    sqfs_u64 size = 0;
    if (!inode || (inode->base.type != SQFS_INODE_FILE && inode->base.type != SQFS_INODE_EXT_FILE)
        || sqfs_inode_get_file_size(inode.get(), &size) != 0 || size == 0 || size > limit)
        return std::nullopt;
    std::string data(static_cast<size_t>(size), '\0');
    size_t done = 0;
    while (done < data.size()) {
        const sqfs_s32 got = sqfs_data_reader_read(m_image->files.get(), inode.get(), done, data.data() + done,
                                                   static_cast<sqfs_u32>(data.size() - done));
        if (got <= 0)
            return std::nullopt;
        done += static_cast<size_t>(got);
    }
    return data;
}

std::optional<std::string> AppImageReader::desktop_entry() const
{
    if (!m_image)
        return std::nullopt;
    for (const std::string& name : m_image->root_names()) {
        if (!name.ends_with(".desktop"))
            continue;
        if (auto entry = read(name, kMaxEntry))
            return entry;
    }
    return std::nullopt;
}

bool AppImageReader::find_icon(const std::function<bool(std::string_view)>& accept) const
{
    if (!m_image)
        return false;
    std::vector<std::string> paths;
    if (const std::string name = icon_name(desktop_entry().value_or("")); !name.empty()) {
        for (const char* size : {"256x256", "512x512", "128x128", "192x192", "1024x1024"})
            paths.push_back("usr/share/icons/hicolor/" + std::string(size) + "/apps/" + name + ".png");
        paths.push_back("usr/share/icons/hicolor/scalable/apps/" + name + ".svg");
        paths.push_back(name + ".png");
        paths.push_back(name + ".svg");
    }
    paths.emplace_back(".DirIcon");
    return std::ranges::any_of(paths, [&](const std::string& path) {
        const auto picture = read(path, kMaxIcon);
        return picture && accept(*picture);
    });
}

} // namespace search_core
