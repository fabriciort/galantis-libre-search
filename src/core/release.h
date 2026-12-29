// A release of Search: what the project publishes, checked before it is used.
// A release has update.json, with the version, the hash of the package, the news
// and their pictures, and update.json.sig, its Ed25519 signature. Nothing of
// update.json is read before the signature is right.
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

namespace fs = std::filesystem;

inline constexpr const char* kUpdateManifest = "update.json";
inline constexpr const char* kUpdateSignature = "update.json.sig";
inline constexpr uint64_t kMaxManifest = 256u << 10;
inline constexpr uint64_t kMaxPicture = 8u << 20;
inline constexpr uint64_t kMaxPackage = 64u << 20;

struct UpdateNote {
    std::string kind; // "new", "better" or "fixed"
    std::string title;
    std::string text;
    std::string picture; // one of the pictures, or empty
};
struct UpdateNews {
    std::string title;
    std::vector<UpdateNote> notes;
};
struct UpdateFile {
    std::string name;
    uint64_t size = 0;
    std::string sha256;
};
struct Release {
    std::string version;
    std::string published; // YYYY-MM-DD
    UpdateFile package;
    std::vector<UpdateFile> pictures;
    std::map<std::string, UpdateNews> news; // by language, always with en_US

    // In the language, in another one with the same name, or in English.
    const UpdateNews& news_in(const std::string& language) const;
};

// "1.2.3", without anything else. Anything else is not a version.
bool is_version(std::string_view text);
// True when both are versions and `candidate` is after `current`.
bool is_newer(std::string_view candidate, std::string_view current);

// `key` is the public key, 64 hexadecimal digits. Nullopt when the signature is
// wrong, or when anything in the manifest is missing, too long or not expected.
std::optional<Release> read_release(std::string_view manifest, std::string_view signature, std::string_view key);
// The same, without the signature: for the tool that makes the manifest.
std::optional<Release> parse_release(std::string_view manifest);

// The SHA-256 of the rest of an open file, or "".
std::string sha256_of(int file);
bool same_file(const fs::path& path, const UpdateFile& expected);

} // namespace search_core
