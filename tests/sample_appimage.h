// A small AppImage of type 2, made in memory: the header of a program and a
// squashfs 4.0 without compression. No test has to carry a real one.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace search_test {

class SampleAppImage
{
public:
    // Folders are made as needed. Files have at most one block, 128 KB.
    SampleAppImage& file(std::string_view path, std::string data)
    {
        Node& added = node(path);
        added.kind = Kind::File;
        added.data = std::move(data);
        return *this;
    }
    SampleAppImage& link(std::string_view path, std::string target)
    {
        Node& added = node(path);
        added.kind = Kind::Link;
        added.data = std::move(target);
        return *this;
    }

    std::string build(char type = 2)
    {
        m_blocks.assign(kSuper, '\0');
        m_inodes.clear();
        m_folders.clear();
        m_count = 0;
        const Place root = write(m_root, 1);

        const auto table = [](const std::string& content) {
            return little(content.size() | 0x8000, 2) + content; // not compressed
        };
        const uint64_t none = ~uint64_t {0};
        std::string image = m_blocks;
        const uint64_t inodes = image.size();
        image += table(m_inodes);
        const uint64_t folders = image.size();
        image += table(m_folders);
        const uint64_t id = image.size();
        image += table(little(0, 4));
        const uint64_t ids = image.size();
        image += little(id, 8);
        const std::string super = little(0x73717368, 4) + little(m_count, 4) + little(0, 4) + little(1U << 17, 4)
            + little(0, 4) + little(1, 2) + little(17, 2) + little(0x0010, 2) + little(1, 2) + little(4, 2)
            + little(0, 2) + little(root.offset, 8) + little(image.size(), 8) + little(ids, 8) + little(none, 8)
            + little(inodes, 8) + little(folders, 8) + little(none, 8) + little(none, 8);
        image.replace(0, kSuper, super);

        // An ELF of 64 bits with only its header, so that the image comes next.
        std::string program = "\x7f" "ELF\x02\x01\x01";
        program.resize(64, '\0');
        program[8] = 'A';
        program[9] = 'I';
        program[10] = type;
        program[40] = 64; // e_shoff
        return program + image;
    }

private:
    static constexpr size_t kSuper = 96;
    enum class Kind { Folder, File, Link };
    struct Node {
        Kind kind = Kind::Folder;
        std::string data;
        std::map<std::string, Node, std::less<>> children;
    };
    struct Place {
        size_t offset = 0;
        uint32_t number = 0;
    };

    static std::string little(uint64_t value, int bytes)
    {
        std::string out;
        for (int i = 0; i < bytes; ++i)
            out += static_cast<char>((value >> (8 * i)) & 0xff);
        return out;
    }

    Node& node(std::string_view path)
    {
        Node* at = &m_root;
        while (!path.empty()) {
            const size_t end = std::min(path.find('/'), path.size());
            at = &at->children[std::string(path.substr(0, end))];
            path.remove_prefix(std::min(end + 1, path.size()));
        }
        return *at;
    }

    Place write(const Node& entry, uint32_t parent)
    {
        const uint32_t number = ++m_count;
        const auto header = [&](int type) {
            return little(static_cast<uint64_t>(type), 2) + little(0755, 2) + little(0, 8) + little(number, 4);
        };
        std::string inode;
        if (entry.kind == Kind::File) {
            const size_t start = m_blocks.size();
            m_blocks += entry.data;
            inode = header(2) + little(start, 4) + little(0xffffffff, 4) + little(0, 4)
                + little(entry.data.size(), 4) + little(entry.data.size() | (1U << 24), 4);
        } else if (entry.kind == Kind::Link) {
            inode = header(3) + little(1, 4) + little(entry.data.size(), 4) + entry.data;
        } else {
            std::string list;
            for (const auto& [name, child] : entry.children) {
                const Place place = write(child, number);
                const int type = child.kind == Kind::Folder ? 1 : child.kind == Kind::File ? 2 : 3;
                // One header for each name keeps this simple.
                list += little(0, 4) + little(0, 4) + little(place.number, 4) + little(place.offset, 2)
                    + little(0, 2) + little(static_cast<uint64_t>(type), 2) + little(name.size() - 1, 2) + name;
            }
            const size_t start = m_folders.size();
            m_folders += list;
            inode = header(1) + little(0, 4) + little(2, 4) + little(list.size() + 3, 2) + little(start, 2)
                + little(parent, 4);
        }
        const Place place {m_inodes.size(), number};
        m_inodes += inode;
        return place;
    }

    Node m_root;
    std::string m_blocks;
    std::string m_inodes;
    std::string m_folders;
    uint32_t m_count = 0;
};

} // namespace search_test
