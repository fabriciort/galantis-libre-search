#include "release.h"

#include "identity.h"
#include "json_util.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <memory>

#include <fcntl.h>
#include <openssl/evp.h>
#include <sys/stat.h>
#include <unistd.h>

namespace search_core {
namespace {

constexpr size_t kMaxNotes = 12;
constexpr size_t kMaxPictures = 24;

std::string hex(const unsigned char* data, size_t size)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string text;
    for (size_t i = 0; i < size; ++i) {
        text += digits[data[i] >> 4];
        text += digits[data[i] & 15];
    }
    return text;
}

bool is_hash(std::string_view text)
{
    return text.size() == 64 && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::optional<std::array<int, 3>> numbers(std::string_view text)
{
    std::array<int, 3> parts {};
    const char* at = text.data();
    const char* const end = at + text.size();
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0 && (at == end || *at++ != '.'))
            return std::nullopt;
        if (at == end || *at < '0' || *at > '9' || (*at == '0' && at + 1 != end && at[1] != '.'))
            return std::nullopt;
        const auto [next, error] = std::from_chars(at, end, parts[i]);
        if (error != std::errc() || parts[i] > 9999)
            return std::nullopt;
        at = next;
    }
    return at == end ? std::optional(parts) : std::nullopt;
}

// A line that a person reads: valid, short and without control characters or
// marks that change the direction of the text around it.
std::optional<std::string> plain_text(const Json& object, std::string_view key, size_t limit)
{
    if (!object.isObject() || !object.contains(std::string(key)) || !object[key].isString())
        return std::nullopt;
    const std::string text = object[key].toString();
    if (text.size() > limit * 4 || utf8_sanitize(text, false) != text)
        return std::nullopt;
    const std::u32string letters = to_utf32(text);
    if (letters.size() > limit)
        return std::nullopt;
    for (const char32_t c : letters) {
        if (c < 0x20 || (c >= 0x7f && c < 0xa0) || (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069))
            return std::nullopt;
    }
    return text;
}

bool is_picture_name(std::string_view name)
{
    if (name.size() > 64 || name.empty() || name.front() == '.' || name.front() == '-')
        return false;
    if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-._ABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string_view::npos)
        return false;
    return name.ends_with(".webp") || name.ends_with(".png") || name.ends_with(".gif");
}

std::optional<UpdateFile> read_file_entry(const Json& entry, uint64_t limit)
{
    const auto name = plain_text(entry, "name", 128);
    if (!name || !entry["size"].isNumber() || !is_hash(json_string(entry, "sha256")))
        return std::nullopt;
    const int64_t size = entry["size"].toInt();
    if (size <= 0 || static_cast<uint64_t>(size) > limit)
        return std::nullopt;
    return UpdateFile{*name, static_cast<uint64_t>(size), json_string(entry, "sha256")};
}

std::optional<UpdateNews> read_news(const Json& entry, const std::vector<UpdateFile>& pictures)
{
    UpdateNews news;
    const auto title = plain_text(entry, "title", 80);
    if (!title || title->empty() || !entry["notes"].isArray())
        return std::nullopt;
    news.title = *title;
    const auto& notes = entry["notes"].toArray();
    if (notes.empty() || notes.size() > kMaxNotes)
        return std::nullopt;
    for (const Json& item : notes) {
        const auto name = plain_text(item, "title", 80);
        const auto text = plain_text(item, "text", 400);
        UpdateNote note{json_string(item, "kind"), name.value_or(""), text.value_or(""), json_string(item, "picture")};
        if (note.title.empty() || !text || (note.kind != "new" && note.kind != "better" && note.kind != "fixed"))
            return std::nullopt;
        if (!note.picture.empty() && std::ranges::find(pictures, note.picture, &UpdateFile::name) == pictures.end())
            return std::nullopt;
        news.notes.push_back(std::move(note));
    }
    return news;
}

bool right_signature(std::string_view message, std::string_view signature, std::string_view key)
{
    if (signature.size() != 64 || !is_hash(key))
        return false;
    std::array<unsigned char, 32> raw {};
    for (size_t i = 0; i < raw.size(); ++i)
        std::from_chars(key.data() + 2 * i, key.data() + 2 * i + 2, raw[i], 16);
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> public_key(
        EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, raw.data(), raw.size()), &EVP_PKEY_free);
    const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    return public_key && context
        && EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr, public_key.get()) == 1
        && EVP_DigestVerify(context.get(), reinterpret_cast<const unsigned char*>(signature.data()), signature.size(),
                            reinterpret_cast<const unsigned char*>(message.data()), message.size()) == 1;
}

} // namespace

const UpdateNews& Release::news_in(const std::string& language) const
{
    const auto exact = news.find(language);
    if (exact != news.end())
        return exact->second;
    for (const auto& [name, texts] : news) {
        if (name.substr(0, name.find('_')) == language.substr(0, language.find('_')))
            return texts;
    }
    return news.at("en_US");
}

bool is_version(std::string_view text) { return numbers(text).has_value(); }

bool is_newer(std::string_view candidate, std::string_view current)
{
    const auto left = numbers(candidate);
    const auto right = numbers(current);
    return left && right && *left > *right;
}

std::optional<Release> parse_release(std::string_view manifest)
{
    if (manifest.size() > kMaxManifest)
        return std::nullopt;
    const auto root = Json::parse(std::string(manifest));
    if (!root || !root->isObject() || (*root)["format"].toInt() != 1 || json_string(*root, "package") != kPackage)
        return std::nullopt;
    Release release;
    release.version = json_string(*root, "version");
    release.published = plain_text(*root, "published", 10).value_or("");
    const auto package = read_file_entry((*root)["file"], kMaxPackage);
    if (!is_version(release.version) || release.published.size() != 10 || !package
        || package->name != std::string(kPackage) + "_" + release.version + "_amd64.deb")
        return std::nullopt;
    release.package = *package;
    if (!(*root)["pictures"].isArray() || (*root)["pictures"].toArray().size() > kMaxPictures)
        return std::nullopt;
    for (const Json& entry : (*root)["pictures"].toArray()) {
        const auto picture = read_file_entry(entry, kMaxPicture);
        if (!picture || !is_picture_name(picture->name))
            return std::nullopt;
        release.pictures.push_back(*picture);
    }
    if (!(*root)["news"].isObject())
        return std::nullopt;
    for (const auto& [language, texts] : (*root)["news"].toObject()) {
        const auto news = read_news(texts, release.pictures);
        if (!news || language.empty() || language.size() > 16)
            return std::nullopt;
        release.news.emplace(language, *news);
    }
    if (!release.news.contains("en_US"))
        return std::nullopt;
    return release;
}

std::optional<Release> read_release(std::string_view manifest, std::string_view signature, std::string_view key)
{
    if (manifest.size() > kMaxManifest || !right_signature(manifest, signature, key))
        return std::nullopt;
    return parse_release(manifest);
}

std::string sha256_of(int file)
{
    const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    if (!context || EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) != 1)
        return {};
    std::array<char, 65536> block {};
    for (;;) {
        const ssize_t count = ::read(file, block.data(), block.size());
        if (count == 0)
            break;
        if (count < 0 || EVP_DigestUpdate(context.get(), block.data(), static_cast<size_t>(count)) != 1)
            return {};
    }
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest {};
    unsigned int size = 0;
    if (EVP_DigestFinal_ex(context.get(), digest.data(), &size) != 1)
        return {};
    return hex(digest.data(), size);
}

bool same_file(const fs::path& path, const UpdateFile& expected)
{
    const int file = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (file < 0)
        return false;
    struct stat info {};
    const bool same = ::fstat(file, &info) == 0 && S_ISREG(info.st_mode)
        && static_cast<uint64_t>(info.st_size) == expected.size && sha256_of(file) == expected.sha256;
    ::close(file);
    return same;
}

} // namespace search_core
