// Updates: what is accepted from the network, how the state goes on, and the
// installer, with a key made here and without root, apt or internet.
#include "config.h"
#include "identity.h"
#include "test_main.h"
#include "update.h"
#include "update_install.h"

#include <fcntl.h>
#include <openssl/evp.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <memory>

using namespace search_core;

namespace {

fs::path folder;

void write_text(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

class Signer
{
public:
    Signer()
    {
        EVP_PKEY* key = nullptr;
        const std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> context(
            EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr), &EVP_PKEY_CTX_free);
        EVP_PKEY_keygen_init(context.get());
        EVP_PKEY_keygen(context.get(), &key);
        m_key.reset(key);
    }
    std::string public_key() const
    {
        unsigned char raw[32];
        size_t size = sizeof raw;
        EVP_PKEY_get_raw_public_key(m_key.get(), raw, &size);
        std::string text;
        char digits[3];
        for (const unsigned char byte : raw) {
            std::snprintf(digits, sizeof digits, "%02x", byte);
            text += digits;
        }
        return text;
    }
    std::string sign(const std::string& message) const
    {
        const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
        std::string signature(64, '\0');
        size_t size = signature.size();
        EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, m_key.get());
        EVP_DigestSign(context.get(), reinterpret_cast<unsigned char*>(signature.data()), &size,
                       reinterpret_cast<const unsigned char*>(message.data()), message.size());
        return signature;
    }

private:
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> m_key{nullptr, &EVP_PKEY_free};
};

std::string hash_of(const std::string& text)
{
    const fs::path path = folder / "hashed";
    write_text(path, text);
    const int file = ::open(path.c_str(), O_RDONLY);
    const std::string hash = sha256_of(file);
    ::close(file);
    return hash;
}

std::string package_name(const std::string& version) { return std::string(kPackage) + "_" + version + "_amd64.deb"; }

Json file_entry(const std::string& name, const std::string& text)
{
    return Json::object({{"name", name}, {"size", static_cast<int64_t>(text.size())}, {"sha256", hash_of(text)}});
}

Json manifest(const std::string& version)
{
    const auto news = [](const std::string& title) {
        return Json::object({{"title", title},
                             {"notes", Json(Json::Array{Json::object({{"kind", "new"}, {"title", "One"}, {"text", "Text"},
                                                                      {"picture", "one.webp"}})})}});
    };
    return Json::object({{"format", 1}, {"package", kPackage}, {"version", version}, {"published", "2026-12-29"},
                         {"file", file_entry(package_name(version), "package " + version)},
                         {"pictures", Json(Json::Array{file_entry("one.webp", "picture")})},
                         {"news", Json::object({{"en_US", news("News")}, {"pt_BR", news("Novidades")}})}});
}

// Puts a release where the fake network finds it.
void publish(const fs::path& site, const std::string& version, const Signer& signer, bool latest = true)
{
    const std::string text = json_dump_line(manifest(version));
    for (const std::string& place : {"download/v" + version, std::string(latest ? "latest/download" : "")}) {
        if (place.empty())
            continue;
        write_text(site / place / kUpdateManifest, text);
        write_text(site / place / kUpdateSignature, signer.sign(text));
        write_text(site / place / package_name(version), "package " + version);
        write_text(site / place / "one.webp", "picture");
    }
}

bool copy_fetch(const std::string& address, const fs::path& path, uint64_t limit)
{
    std::error_code error;
    const auto size = fs::file_size(address, error);
    return !error && size <= limit && fs::copy_file(address, path, error);
}

void test_versions()
{
    CHECK(is_newer("0.6.10", "0.6.9"));
    CHECK(is_newer("1.0.0", "0.99.99"));
    CHECK_FALSE(is_newer("0.6.3", "0.6.3"));
    CHECK_FALSE(is_newer("0.6.2", "0.6.3"));
    for (const char* text : {"", "1", "1.2", "1.2.3.4", "1.2.3-rc1", "01.2.3", "1.2.", " 1.2.3", "1.2.99999", "a.b.c", "1.-2.3"}) {
        CHECK_FALSE(is_version(text));
        CHECK_FALSE(is_newer(text, "0.0.1"));
    }
}

void test_manifest()
{
    const Signer signer;
    const std::string text = json_dump_line(manifest("9.0.0"));
    const auto release = read_release(text, signer.sign(text), signer.public_key());
    CHECK(release.has_value());
    if (!release)
        return;
    CHECK_EQ(release->news_in("pt_BR").title, std::string("Novidades"));
    CHECK_EQ(release->news_in("pt_PT").title, std::string("Novidades"));
    CHECK_EQ(release->news_in("fr").title, std::string("News"));

    // Another key, another text and no signature.
    CHECK_FALSE(read_release(text, signer.sign(text), Signer().public_key()).has_value());
    CHECK_FALSE(read_release(text + " ", signer.sign(text), signer.public_key()).has_value());
    CHECK_FALSE(read_release(text, "", signer.public_key()).has_value());
    CHECK_FALSE(read_release(text, signer.sign(text), "").has_value());

    // Signed, but with something that the program does not expect.
    const auto refused = [](auto change) {
        Json root = manifest("9.0.0");
        change(root);
        return !parse_release(json_dump_line(root)).has_value();
    };
    CHECK(refused([](Json& root) { root.insert("format", 2); }));
    CHECK(refused([](Json& root) { root.insert("package", "another"); }));
    CHECK(refused([](Json& root) { root.insert("version", "9.0"); }));
    CHECK(refused([](Json& root) { root.insert("file", file_entry("../x.deb", "a")); }));
    CHECK(refused([](Json& root) { root.insert("file", Json::object({{"name", package_name("9.0.0")}})); }));
    CHECK(refused([](Json& root) { root.insert("news", Json::object()); }));
    CHECK(refused([](Json& root) { root.insert("pictures", Json(Json::Array{})); })); // a note uses it
    for (const char* name : {"../one.webp", ".one.webp", "one.svg", "a/b.webp", ""})
        CHECK(refused([&](Json& root) { root.insert("pictures", Json(Json::Array{file_entry(name, "a")})); }));
    CHECK(refused([](Json& root) { root.insert("published", "today\n"); }));
}

void test_check()
{
    const Signer signer;
    const fs::path site = folder / "site";
    const Updater updater("0.6.3", site.string(), signer.public_key(), copy_fetch);

    CHECK_EQ(updater.check().phase, std::string("failed"));
    CHECK_EQ(UpdateState::load().error, std::string("offline"));
    CHECK(UpdateState::load().check_is_due(1));

    publish(site, "0.6.3", signer);
    CHECK_EQ(updater.check().phase, std::string("idle"));
    const int64_t checked = UpdateState::load().checked;
    CHECK(checked > 0);
    CHECK_FALSE(UpdateState::load().check_is_due(checked + 3600));
    CHECK(UpdateState::load().check_is_due(checked + kCheckEvery));
    CHECK(UpdateState::load().check_is_due(checked - 3600)); // the clock went back

    publish(site, "0.7.0", signer);
    std::string phases;
    CHECK_EQ(updater.check([&](const UpdateState& state) { phases += state.phase + " "; }).phase, std::string("ready"));
    CHECK_EQ(phases, std::string("checking downloading ready "));
    CHECK(updater.downloaded("0.7.0").has_value());
    CHECK(fs::exists(update_folder("0.7.0") / "previous" / package_name("0.6.3")));
    struct stat info {};
    CHECK_EQ(::stat(update_folder("0.7.0").c_str(), &info), 0);
    CHECK_EQ(static_cast<int>(info.st_mode & 0777), 0700);

    // It is offered once, then after a day, and not at all when refused.
    UpdateState state = UpdateState::load();
    CHECK(state.may_offer(1000));
    state.ask_after = 1000 + kAskAgain;
    CHECK_FALSE(state.may_offer(1000));
    CHECK(state.may_offer(1000 + kAskAgain));
    state.skipped = "0.7.0";
    CHECK_FALSE(state.may_offer(1000 + kAskAgain));

    // What was downloaded is not believed later, and a file that is not the
    // signed one is never kept.
    write_text(update_folder("0.7.0") / package_name("0.7.0"), "package 0.6.6");
    CHECK_FALSE(updater.downloaded("0.7.0").has_value());
    write_text(site / "download/v0.7.0" / package_name("0.7.0"), "package 0.6.6");
    CHECK_EQ(updater.check().error, std::string("untrusted"));
    CHECK_FALSE(updater.downloaded("0.7.0").has_value());
    CHECK_FALSE(updater.downloaded("../site").has_value());
    publish(site, "0.7.0", Signer());
    CHECK_EQ(updater.check().error, std::string("untrusted"));

    // Without internet, the version that is ready goes on ready.
    publish(site, "0.7.0", signer);
    CHECK_EQ(updater.check().phase, std::string("ready"));
    fs::remove_all(site);
    CHECK_EQ(updater.check().phase, std::string("ready"));
    CHECK_EQ(UpdateState::load().error, std::string("offline"));
}

void test_state()
{
    UpdateState state;
    state.phase = "installing";
    state.version = "0.7.0";
    CHECK(state.settle("0.7.0"));
    CHECK_EQ(state.phase, std::string("installed"));
    CHECK_FALSE(state.settle("0.7.0"));
    CHECK(state.settle("0.7.1")); // another one came in another way
    CHECK_EQ(state.phase, std::string("idle"));
    state.phase = "ready";
    CHECK(state.settle("0.7.0"));
    CHECK_EQ(state.phase, std::string("idle"));

    write_text(data_dir() / "update-state.json", "{\"phase\":\"dancing\",\"version\":\"../..\",\"checked\":\"x\"}");
    state = UpdateState::load();
    CHECK_EQ(state.phase, std::string("idle"));
    CHECK(state.version.empty());
    CHECK_EQ(install_error(0), std::string());
    for (const int code : {1, 10, 11, 12, 13, 14, 15, 126, 127, -9})
        CHECK_FALSE(update_error(install_error(code)).empty());

    SearchConfig config;
    CHECK_EQ(config.updates, std::string("download"));
}

// The computer that receives the package.
struct Machine {
    std::string version = "0.6.3";
    std::string broken; // this version does not open
    int simulate = 0;
    bool stops = false; // apt fails before changing anything
    std::string calls;

    InstallHost host(const Signer& signer, const fs::path& work)
    {
        InstallHost host;
        host.key = signer.public_key();
        host.work = work;
        host.owner = ::getuid();
        host.installed = [this] { return version; };
        host.opens = [this](const std::string& one) { return one == version && one != broken; };
        host.apt = [this](const Argv& arguments) {
            const auto has = [&](const char* text) { return std::ranges::find(arguments, text) != arguments.end(); };
            CHECK(has("--no-remove"));
            if (has("--simulate")) {
                calls += "try ";
                return simulate;
            }
            calls += has("--allow-downgrades") ? "back " : "install ";
            if (stops)
                return 100;
            const std::string name = fs::path(arguments.back()).filename().string();
            version = name.substr(std::string(kPackage).size() + 1);
            version = version.substr(0, version.find('_'));
            return 0;
        };
        return host;
    }
};

void test_install()
{
    const Signer signer;
    const fs::path site = folder / "site";
    const fs::path work = folder / "work";
    const auto download = [&](const std::string& from, const std::string& to) {
        fs::remove_all(site);
        fs::remove_all(update_folder());
        publish(site, from, signer);
        publish(site, to, signer);
        CHECK_EQ(Updater(from, site.string(), signer.public_key(), copy_fetch).check().phase, std::string("ready"));
    };
    download("0.6.3", "0.7.0");
    const fs::path ready = update_folder("0.7.0");
    const auto run = [&](Machine& machine) { return install_update(ready, machine.host(signer, work)); };

    Machine machine;
    CHECK(run(machine) == InstallResult::Done);
    CHECK_EQ(machine.version, std::string("0.7.0"));
    CHECK_EQ(machine.calls, std::string("try install "));
    CHECK_FALSE(fs::exists(work));
    CHECK(run(machine) == InstallResult::NotNewer);

    // The new one does not open: the previous one is back.
    Machine broken;
    broken.broken = "0.7.0";
    CHECK(run(broken) == InstallResult::Restored);
    CHECK_EQ(broken.version, std::string("0.6.3"));
    CHECK_EQ(broken.calls, std::string("try install back "));

    // It would not fit: nothing is changed.
    Machine conflict;
    conflict.simulate = 100;
    CHECK(run(conflict) == InstallResult::Conflict);
    CHECK_EQ(conflict.calls, std::string("try "));
    Machine stopped;
    stopped.stops = true;
    CHECK(run(stopped) == InstallResult::Failed);
    CHECK_EQ(stopped.calls, std::string("try install "));

    // Files of another person, links and a package that is not the signed one.
    Machine other;
    InstallHost host = other.host(signer, work);
    host.owner = ::getuid() + 1;
    CHECK(install_update(ready, host) == InstallResult::Untrusted);
    host = other.host(Signer(), work);
    CHECK(install_update(ready, host) == InstallResult::Untrusted);
    CHECK(install_update("relative", other.host(signer, work)) == InstallResult::Failed);
    const fs::path package = ready / package_name("0.7.0");
    fs::rename(package, folder / "moved.deb");
    fs::create_symlink(folder / "moved.deb", package);
    CHECK(run(other) == InstallResult::Untrusted);
    fs::remove(package);
    write_text(package, "package 9.9.9");
    CHECK(run(other) == InstallResult::Untrusted);
    CHECK(other.calls.empty());

    // Without the previous package there is no way back, and it says so.
    download("0.6.3", "0.7.0");
    fs::remove_all(ready / "previous");
    Machine alone;
    alone.broken = "0.7.0";
    CHECK(run(alone) == InstallResult::Failed);
}

} // namespace

int main()
{
    std::string pattern = (fs::temp_directory_path() / "search-update-XXXXXX").string();
    folder = ::mkdtemp(pattern.data());
    ::setenv("HOME", folder.c_str(), 1);
    for (const char* name : {"XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"})
        ::setenv(name, (folder / name).c_str(), 1);
    test_versions();
    test_manifest();
    test_check();
    test_state();
    test_install();
    // As root, opening the files as somebody else makes the process one that
    // cannot be inspected, and then LeakSanitizer cannot do its work.
    ::prctl(PR_SET_DUMPABLE, 1);
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    return search_test::report("test_update");
}
