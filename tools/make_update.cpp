// Writes update.json, which tells the installed copies about a release: the
// hash of the package, the news and their pictures. It is signed afterwards.
//   make_update --package FILE.deb --news updates/X.Y.Z.json --output-dir DIR
//   make_update --check DIR   update.json, its signature and the files of a release
#include "identity.h"
#include "json_util.h"
#include "platform.h"
#include "release.h"

#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <unistd.h>

using namespace search_core;

namespace {

std::string contents(const fs::path& path)
{
    const auto text = read_file(path);
    if (!text)
        throw std::runtime_error("cannot read " + path.string());
    return *text;
}

Json described(const fs::path& path)
{
    const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    const std::string hash = file < 0 ? "" : sha256_of(file);
    if (file >= 0)
        ::close(file);
    if (hash.empty())
        throw std::runtime_error("cannot read " + path.string());
    return Json::object({{"name", path.filename().string()},
                         {"size", static_cast<int64_t>(fs::file_size(path))}, {"sha256", hash}});
}

void make(const fs::path& package, const fs::path& news_file, const fs::path& output)
{
    const auto source = Json::parse(contents(news_file));
    if (!source || !source->isObject())
        throw std::runtime_error(news_file.string() + " is not a JSON object");
    const std::string version = json_string(*source, "version");
    if (version != kVersion || news_file.stem().string() != version)
        throw std::runtime_error("the news are of " + version + ", but this is " + kVersion);
    const std::string changes = contents("CHANGELOG.md");
    if (changes.find("\n## [" + version + "]") == std::string::npos && changes.find("\n## " + version + " ") == std::string::npos)
        throw std::runtime_error("CHANGELOG.md has nothing about " + version);

    std::set<std::string> names;
    for (const auto& [language, news] : (*source)["news"].toObject()) {
        for (const Json& note : news["notes"].toArray()) {
            if (const std::string name = json_string(note, "picture"); !name.empty())
                names.insert(name);
        }
    }
    Json pictures = Json(Json::Array{});
    for (const std::string& name : names) {
        const fs::path picture = news_file.parent_path() / version / name;
        pictures.append(described(picture));
        fs::copy_file(picture, output / name, fs::copy_options::overwrite_existing);
    }
    const std::string manifest = json_dump_line(Json::object(
        {{"format", 1}, {"package", kPackage}, {"version", version}, {"published", json_string(*source, "published")},
         {"file", described(package)}, {"pictures", pictures}, {"news", (*source)["news"]}})) + "\n";
    if (!parse_release(manifest))
        throw std::runtime_error("the installed copies would refuse these news: see src/core/release.cpp for the limits");
    if (!write_file(output / kUpdateManifest, manifest))
        throw std::runtime_error("cannot write in " + output.string());
}

void check(const fs::path& folder)
{
    const auto release = read_release(contents(folder / kUpdateManifest), contents(folder / kUpdateSignature), kUpdateKey);
    if (!release)
        throw std::runtime_error("update.json is not signed with the key of this edition");
    std::vector<UpdateFile> files = release->pictures;
    files.push_back(release->package);
    for (const UpdateFile& file : files) {
        if (!same_file(folder / file.name, file))
            throw std::runtime_error(file.name + " is not the one of update.json");
    }
    std::cout << "Signed release " << release->version << " with " << release->pictures.size() << " pictures\n";
}

} // namespace

int main(int argc, char** argv)
{
    fs::path package;
    fs::path news;
    fs::path output;
    fs::path checked;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string option = argv[i];
        (option == "--package" ? package : option == "--news" ? news : option == "--output-dir" ? output : checked) = argv[i + 1];
    }
    try {
        if (!checked.empty())
            check(checked);
        else if (!package.empty() && !news.empty() && !output.empty())
            make(package, news, output);
        else
            throw std::runtime_error("use --package, --news and --output-dir, or --check");
    } catch (const std::exception& error) {
        std::cerr << "make_update: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
