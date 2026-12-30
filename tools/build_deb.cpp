// Debian 2.0 `.deb` builder. Compresses both tar members with liblzma and writes the ar
// archive by hand, so packaging does not need Python or a shell.
#include <lzma.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace {


struct PayloadEntry {
    std::string dest;
    std::string contents;
    unsigned mode = 0644;
};

std::string read_bytes(const fs::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        throw std::runtime_error("cannot read " + path.string());
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

// RFC 1321 MD5, because md5sums in a Debian control member use MD5.
class Md5
{
public:
    std::string hex(std::string_view data)
    {
        m_a = 0x67452301;
        m_b = 0xefcdab89;
        m_c = 0x98badcfe;
        m_d = 0x10325476;
        m_length = 0;
        m_buffer.clear();

        update(data);
        const uint64_t bits = m_length * 8;
        const unsigned char padding = 0x80;
        std::string tail(1, static_cast<char>(padding));
        const size_t remainder = (m_buffer.size() + 1) % 64;
        const size_t zeros = remainder <= 56 ? 56 - remainder : 120 - remainder;
        tail.append(zeros, '\0');
        for (int shift = 0; shift < 64; shift += 8)
            tail.push_back(static_cast<char>((bits >> shift) & 0xff));
        update(tail);

        char out[33];
        const uint32_t words[4] = {m_a, m_b, m_c, m_d};
        for (int i = 0; i < 4; ++i) {
            for (int byte = 0; byte < 4; ++byte)
                std::snprintf(out + i * 8 + byte * 2, 3, "%02x",
                              (words[i] >> (byte * 8)) & 0xff);
        }
        return std::string(out, 32);
    }

private:
    uint32_t m_a = 0, m_b = 0, m_c = 0, m_d = 0;
    uint64_t m_length = 0;
    std::string m_buffer;

    static uint32_t rotate(uint32_t value, uint32_t amount)
    {
        return (value << amount) | (value >> (32 - amount));
    }

    void transform(const unsigned char* block)
    {
        static const uint32_t shifts[64] = {
            7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
            5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
            4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
            6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
        };
        static const uint32_t constants[64] = {
            0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a,
            0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be,
            0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340,
            0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
            0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
            0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
            0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa,
            0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
            0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92,
            0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
            0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
        };

        uint32_t words[16];
        for (int i = 0; i < 16; ++i) {
            words[i] = static_cast<uint32_t>(block[i * 4])
                | (static_cast<uint32_t>(block[i * 4 + 1]) << 8)
                | (static_cast<uint32_t>(block[i * 4 + 2]) << 16)
                | (static_cast<uint32_t>(block[i * 4 + 3]) << 24);
        }

        uint32_t a = m_a, b = m_b, c = m_c, d = m_d;
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t function = 0;
            uint32_t index = 0;
            if (i < 16) {
                function = (b & c) | (~b & d);
                index = i;
            } else if (i < 32) {
                function = (d & b) | (~d & c);
                index = (5 * i + 1) % 16;
            } else if (i < 48) {
                function = b ^ c ^ d;
                index = (3 * i + 5) % 16;
            } else {
                function = c ^ (b | ~d);
                index = (7 * i) % 16;
            }
            const uint32_t previous = d;
            d = c;
            c = b;
            b = b + rotate(a + function + constants[i] + words[index], shifts[i]);
            a = previous;
        }

        m_a += a;
        m_b += b;
        m_c += c;
        m_d += d;
    }

    void update(std::string_view data)
    {
        m_length += data.size();
        m_buffer.append(data);
        size_t offset = 0;
        while (m_buffer.size() - offset >= 64) {
            transform(reinterpret_cast<const unsigned char*>(m_buffer.data() + offset));
            offset += 64;
        }
        m_buffer.erase(0, offset);
    }
};

void append_octal(std::string& header, size_t offset, size_t width, uint64_t value)
{
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%0*llo", static_cast<int>(width - 1),
                  static_cast<unsigned long long>(value));
    header.replace(offset, width - 1, buffer);
    header[offset + width - 1] = '\0';
}

void write_tar_header(std::string& out, const std::string& name, uint64_t size, unsigned mode,
                      char type, time_t mtime)
{
    if (name.size() >= 100)
        throw std::runtime_error("tar member name too long: " + name);
    std::string header(512, '\0');
    header.replace(0, name.size(), name);
    append_octal(header, 100, 8, mode);
    append_octal(header, 108, 8, 0);
    append_octal(header, 116, 8, 0);
    append_octal(header, 124, 12, size);
    append_octal(header, 136, 12, static_cast<uint64_t>(mtime));
    std::memset(header.data() + 148, ' ', 8);
    header[156] = type;
    std::memcpy(header.data() + 257, "ustar", 5);
    header[262] = '\0';
    std::memcpy(header.data() + 263, "00", 2);
    std::memcpy(header.data() + 265, "root", 4);
    std::memcpy(header.data() + 297, "root", 4);
    unsigned sum = 0;
    for (const unsigned char byte : header)
        sum += byte;
    char checksum[8];
    std::snprintf(checksum, sizeof checksum, "%06o", sum);
    std::memcpy(header.data() + 148, checksum, 6);
    header[154] = '\0';
    header[155] = ' ';
    out += header;
}

void pad_tar(std::string& out)
{
    const size_t remainder = out.size() % 512;
    if (remainder)
        out.append(512 - remainder, '\0');
}

class TarBuilder
{
public:
    explicit TarBuilder(time_t mtime)
        : m_mtime(mtime)
    {
        write_tar_header(m_buffer, "./", 0, 0755, '5', m_mtime);
    }

    void add_directory(const std::string& name)
    {
        if (!m_directories.insert(name).second)
            return;
        write_tar_header(m_buffer, name, 0, 0755, '5', m_mtime);
    }

    void add_file(const std::string& name, const std::string& contents, unsigned mode)
    {
        ensure_parents(name);
        write_tar_header(m_buffer, name, contents.size(), mode, '0', m_mtime);
        m_buffer += contents;
        pad_tar(m_buffer);
    }

    std::string finish()
    {
        m_buffer.append(1024, '\0');
        return m_buffer;
    }

private:
    time_t m_mtime;
    std::string m_buffer;
    std::set<std::string> m_directories;

    void ensure_parents(const std::string& name)
    {
        std::string relative = name;
        if (relative.rfind("./", 0) == 0)
            relative = relative.substr(2);
        std::string current = ".";
        size_t offset = 0;
        for (;;) {
            const size_t slash = relative.find('/', offset);
            if (slash == std::string::npos)
                break;
            const std::string part = relative.substr(offset, slash - offset);
            current += "/" + part;
            add_directory(current + "/");
            offset = slash + 1;
        }
    }
};

std::string compress_xz(const std::string& input)
{
    std::string output;
    output.resize(lzma_stream_buffer_bound(input.size()));
    size_t output_size = 0;
    const lzma_ret result = lzma_easy_buffer_encode(
        LZMA_PRESET_DEFAULT, LZMA_CHECK_CRC64, nullptr,
        reinterpret_cast<const uint8_t*>(input.data()), input.size(),
        reinterpret_cast<uint8_t*>(output.data()), &output_size, output.size());
    if (result != LZMA_OK)
        throw std::runtime_error("liblzma failed with " + std::to_string(result));
    output.resize(output_size);
    return output;
}

std::string ar_entry(const std::string& name, const std::string& data, time_t mtime)
{
    char header[61];
    std::snprintf(header, sizeof header, "%-16s%-12lld%-6s%-6s%-8s%-10zu`\n", name.c_str(),
                  static_cast<long long>(mtime), "0", "0", "100644", data.size());
    if (std::strlen(header) != 60)
        throw std::runtime_error("invalid ar header");
    std::string out(header, 60);
    out += data;
    if (data.size() % 2 == 1)
        out += '\n';
    return out;
}

std::vector<fs::path> sorted_files(const fs::path& base)
{
    std::vector<fs::path> files;
    if (!fs::is_directory(base))
        return files;
    for (const auto& entry : fs::recursive_directory_iterator(base)) {
        if (entry.is_regular_file())
            files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    return files;
}

void insert_installed_size(std::string& control, uint64_t kib)
{
    std::vector<std::string> lines;
    std::string current;
    for (const char character : control) {
        if (character == '\n') {
            lines.push_back(current);
            current.clear();
        } else {
            current += character;
        }
    }
    if (!current.empty())
        lines.push_back(current);

    std::vector<std::string> output;
    bool inserted = false;
    for (const std::string& line : lines) {
        output.push_back(line);
        if (!inserted && line.rfind("Architecture:", 0) == 0) {
            output.push_back("Installed-Size: " + std::to_string(kib));
            inserted = true;
        }
    }
    if (!inserted)
        output.push_back("Installed-Size: " + std::to_string(kib));

    control.clear();
    for (const std::string& line : output)
        control += line + "\n";
}

// The control file is the single source for the package name and version.
std::string control_field(const std::string& control, const std::string& name)
{
    const std::string prefix = "\n" + name + ": ";
    const std::string text = "\n" + control;
    const size_t start = text.find(prefix);
    if (start == std::string::npos)
        throw std::runtime_error("missing control field " + name);
    const size_t value = start + prefix.size();
    return text.substr(value, text.find('\n', value) - value);
}

} // namespace

int main(int argc, char** argv)
{
    try {
        fs::path build_dir = "build";
        fs::path output_dir = "dist";
        fs::path packaging;
        for (int i = 1; i < argc; ++i) {
            const std::string argument = argv[i];
            if (argument == "--build-dir" && i + 1 < argc)
                build_dir = argv[++i];
            else if (argument == "--output-dir" && i + 1 < argc)
                output_dir = argv[++i];
            else if (argument == "--packaging" && i + 1 < argc)
                packaging = argv[++i];
            else
                throw std::runtime_error("unknown argument: " + argument);
        }

        // Written by CMake, with the names of this edition.
        if (packaging.empty())
            packaging = build_dir / "package";

        const std::string overlay = read_bytes(build_dir / "overlay");
        if (overlay.size() < 20 || overlay.compare(0, 6, "\x7f" "ELF\x02\x01", 6) != 0
            || static_cast<unsigned char>(overlay[18]) != 0x3e
            || static_cast<unsigned char>(overlay[19]) != 0x00) {
            throw std::runtime_error("build/overlay for Linux amd64 is missing: build before packaging");
        }
        const std::string settings = read_bytes(build_dir / "settings");
        if (settings.size() < 20 || settings.compare(0, 6, "\x7f" "ELF\x02\x01", 6) != 0
            || static_cast<unsigned char>(settings[18]) != 0x3e
            || static_cast<unsigned char>(settings[19]) != 0x00) {
            throw std::runtime_error("build/settings for Linux amd64 is missing: build before packaging");
        }

        std::string control = read_bytes(packaging / "debian" / "control");
        const std::string name = control_field(control, "Package");
        std::vector<PayloadEntry> payload;
        payload.push_back({"usr/lib/" + name + "/overlay", overlay, 0755});
        payload.push_back({"usr/lib/" + name + "/settings", settings, 0755});
        payload.push_back({"usr/lib/" + name + "/permission",
                           read_bytes(build_dir / "permission"), 0755});
        payload.push_back({"usr/lib/" + name + "/chime",
                           read_bytes(build_dir / "chime"), 0755});
        payload.push_back({"usr/lib/" + name + "/thumbnailer",
                           read_bytes(build_dir / "thumbnailer"), 0755});
        payload.push_back({"usr/bin/" + name,
                           read_bytes(build_dir / name), 0755});
        payload.push_back({"usr/bin/" + name + "d",
                           read_bytes(build_dir / (name + "d")), 0755});

        // Only in an edition with the key that signs its releases.
        if (fs::exists(packaging / "usr/lib/systemd/user" / (name + "-update.timer"))) {
            for (const char* program : {"update", "update-install", "update-window"})
                payload.push_back({"usr/lib/" + name + "/" + program, read_bytes(build_dir / program), 0755});
        }

        for (const char* top : {"usr", "etc"}) {
            const fs::path base = packaging / top;
            for (const fs::path& file : sorted_files(base)) {
                const std::string dest = fs::relative(file, packaging).generic_string();
                const unsigned mode = dest.rfind("usr/bin/", 0) == 0 ? 0755 : 0644;
                payload.push_back({dest, read_bytes(file), mode});
            }
        }

        const std::vector<fs::path> catalogs = sorted_files(build_dir / "locale");
        if (catalogs.empty())
            throw std::runtime_error("build/locale has no catalogs: install gettext and build again");
        for (const fs::path& file : catalogs) {
            payload.push_back({"usr/share/locale/" + file.parent_path().filename().string() + "/LC_MESSAGES/" + name + ".mo",
                               read_bytes(file), 0644});
        }

        std::sort(payload.begin(), payload.end(),
                  [](const PayloadEntry& left, const PayloadEntry& right) {
                      return left.dest < right.dest;
                  });

        const time_t mtime = std::time(nullptr);
        TarBuilder data(mtime);
        std::vector<std::string> md5_lines;
        uint64_t total_bytes = 0;
        for (const PayloadEntry& entry : payload) {
            for (const char character : entry.dest) {
                if (character == '\0')
                    throw std::runtime_error("invalid payload destination");
            }
            data.add_file("./" + entry.dest, entry.contents, entry.mode);
            total_bytes += entry.contents.size();
            md5_lines.push_back(Md5().hex(entry.contents) + "  " + entry.dest);
        }
        const std::string data_tar = compress_xz(data.finish());

        std::string md5sums;
        for (const std::string& line : md5_lines)
            md5sums += line + "\n";

        const uint64_t installed_kib = std::max<uint64_t>(1, (total_bytes + 1023) / 1024);
        while (!control.empty() && (control.back() == '\n' || control.back() == '\r'))
            control.pop_back();
        insert_installed_size(control, installed_kib);

        TarBuilder control_tar(mtime);
        control_tar.add_file("./control", control, 0644);
        control_tar.add_file("./md5sums", md5sums, 0644);
        for (const auto& [member, mode] :
             std::vector<std::pair<std::string, unsigned>>{{"config", 0755},
                                                           {"conffiles", 0644},
                                                           {"postinst", 0755},
                                                           {"prerm", 0755},
                                                           {"templates", 0644},
                                                           {"postrm", 0755}}) {
            const fs::path source = packaging / "debian" / member;
            if (fs::is_regular_file(source))
                control_tar.add_file("./" + member, read_bytes(source), mode);
        }
        const std::string control_tar_xz = compress_xz(control_tar.finish());

        fs::create_directories(output_dir);
        const fs::path deb =
            output_dir / (control_field(control, "Package") + "_" + control_field(control, "Version") + "_"
                          + control_field(control, "Architecture") + ".deb");
        std::ofstream out(deb, std::ios::binary);
        if (!out)
            throw std::runtime_error("cannot write " + deb.string());
        out << "!<arch>\n";
        out << ar_entry("debian-binary", "2.0\n", mtime);
        out << ar_entry("control.tar.xz", control_tar_xz, mtime);
        out << ar_entry("data.tar.xz", data_tar, mtime);
        out.close();

        std::cout << "Built " << deb.string() << " (" << fs::file_size(deb)
                  << " bytes, Installed-Size: " << installed_kib << " KiB)\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "build_deb: " << error.what() << "\n";
        return 1;
    }
}
