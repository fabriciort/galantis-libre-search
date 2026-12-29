// Languages: text, numbers, filters and keywords in every language offered.
#include "test_main.h"

#include "actions.h"
#include "apps.h"
#include "calculator.h"
#include "clipboard_store.h"
#include "config.h"
#include "engine.h"
#include "filters.h"
#include "i18n.h"
#include "indexer.h"
#include "text.h"

#include <clocale>
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace search_core;
namespace fs = std::filesystem;

namespace {

class TempDir
{
public:
    TempDir()
    {
        std::string pattern = (fs::temp_directory_path() / "search-lang-XXXXXX").string();
        m_path = ::mkdtemp(pattern.data());
    }
    ~TempDir()
    {
        std::error_code error;
        fs::remove_all(m_path, error);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    fs::path operator/(const char* name) const { return m_path / name; }

private:
    fs::path m_path;
};

std::string text(const char* source) { return tr(source); }

std::time_t at(int day, int hour, int minute)
{
    std::tm value {};
    value.tm_year = 2026 - 1900;
    value.tm_mon = 11;
    value.tm_mday = day;
    value.tm_hour = hour;
    value.tm_min = minute;
    value.tm_isdst = -1;
    return std::mktime(&value);
}

void test_choice_and_fallback()
{
    const std::vector<std::string>& languages = ui_languages();
    CHECK_EQ(languages.front(), std::string("en_US"));
    CHECK(std::ranges::find(languages, "pt_BR") != languages.end());
    CHECK_EQ(language_title("pt_BR"), std::string("Português (Brasil)"));
    CHECK_EQ(language_title("en_US"), std::string("English"));

    use_language("pt_BR");
    CHECK_EQ(ui_language(), std::string("pt_BR"));
    CHECK_EQ(text("Files"), std::string("Arquivos"));
    // What has no translation stays in English.
    const char* missing = "This text is in no catalog";
    CHECK_EQ(text(missing), std::string(missing));
    use_language("en_US");
    CHECK_EQ(text("Files"), std::string("Files"));
    // A language without a catalog.
    use_language("xx_XX");
    CHECK_EQ(ui_language(), std::string("en_US"));
}

void test_follows_the_session()
{
    const LanguageVariables original = session_variables();
    use_language(kSystemLanguage);
    set_session_variables({{"LANG", "pt_BR.UTF-8"}});
    CHECK_EQ(ui_language(), std::string("pt_BR"));
    CHECK_EQ(text("Files"), std::string("Arquivos"));
    set_session_variables({{"LANG", "en_US.UTF-8"}});
    CHECK_EQ(text("Files"), std::string("Files"));
    set_session_variables({{"LANG", "en_US.UTF-8"}, {"LANGUAGE", "pt_BR:en"}});
    CHECK_EQ(ui_language(), std::string("pt_BR"));
    // No catalog: English here, and still French for the names of applications.
    set_session_variables({{"LANG", "fr_FR.UTF-8"}});
    CHECK_EQ(ui_language(), std::string("en_US"));
    CHECK_EQ(content_language(), std::string("fr_FR"));

    // The programs opened from the search keep the language of the session.
    set_session_variables({{"LANG", "en_US.UTF-8"}});
    use_language("pt_BR");
    const std::vector<std::string> environment = child_environment();
    CHECK(std::ranges::find(environment, "LANG=en_US.UTF-8") != environment.end());
    CHECK(std::ranges::none_of(environment, [](const std::string& entry) { return entry.starts_with("LANGUAGE="); }));
    // What the toolkit writes by itself, such as the weekday on the calendar icon.
    if (std::setlocale(LC_TIME, "pt_BR.UTF-8")) {
        use_language("en_US");
        CHECK_EQ(cutefish::base::Locale::system().dayName(2), std::string("Tuesday"));
        use_language("pt_BR");
        CHECK_EQ(cutefish::base::Locale::system().dayName(2), std::string("terça-feira"));
        use_language(kSystemLanguage);
        CHECK_EQ(cutefish::base::Locale::system().dayName(2), std::string("Tuesday"));
    }
    set_session_variables(original);
}

void test_numbers_dates_and_plurals()
{
    const std::time_t now = at(20, 18, 0);
    use_language("en_US");
    CHECK_EQ(format_integer(1234567), std::string("1,234,567"));
    CHECK_EQ(format_decimal(1234.5, 8), std::string("1,234.5"));
    CHECK_EQ(format_size(1782579), std::string("1.7 MB"));
    CHECK_EQ(trn("{n} byte", "{n} bytes", 1), std::string("1 byte"));
    CHECK_EQ(trn("{n} byte", "{n} bytes", 1200), std::string("1,200 bytes"));
    CHECK(format_moment(at(20, 14, 30), now).starts_with("Today, 2:30"));
    CHECK(format_moment(at(19, 9, 5), now).starts_with("Yesterday, 9:05"));
    CHECK(format_moment(at(3, 9, 5), now).starts_with("12/3/26, "));

    use_language("pt_BR");
    CHECK_EQ(format_integer(1234567), std::string("1.234.567"));
    CHECK_EQ(format_decimal(1234.5, 8), std::string("1.234,5"));
    CHECK_EQ(format_size(1782579), std::string("1,7 MB"));
    CHECK_EQ(trn("Updated {n} day ago", "Updated {n} days ago", 1), std::string("Atualizado há 1 dia"));
    CHECK_EQ(trn("Updated {n} day ago", "Updated {n} days ago", 3), std::string("Atualizado há 3 dias"));
    CHECK_EQ(format_moment(at(20, 14, 30), now), std::string("Hoje, 14:30"));
    CHECK_EQ(format_moment(at(19, 9, 5), now), std::string("Ontem, 09:05"));
    CHECK_EQ(format_moment(at(3, 9, 5), now), std::string("03/12/26, 09:05"));
}

void test_preference()
{
    SearchConfig config;
    CHECK_EQ(config.ui_language, std::string("system"));
    config.ui_language = "pt_BR";
    CHECK(config.validate().empty());
    config.ui_language = "xx_XX";
    CHECK_EQ(config.validate().size(), size_t{1});
}

std::string shown(const std::optional<CalcResult>& result)
{
    return result ? result->formatted_value : std::string("nothing");
}

void test_calculator()
{
    use_language("en_US");
    CHECK_EQ(shown(evaluate_math("1,234 + 1")), std::string("1,235"));
    CHECK_EQ(shown(evaluate_math("1,234.5 * 2")), std::string("2,469"));
    CHECK_EQ(shown(evaluate_math("1.5 + 1")), std::string("2.5"));
    CHECK_EQ(shown(evaluate_math("15% of 200")), std::string("30"));
    CHECK_EQ(shown(evaluate_math("15% de 200")), std::string("30"));
    use_language("pt_BR");
    CHECK_EQ(shown(evaluate_math("1,5 + 1")), std::string("2,5"));
    CHECK_EQ(shown(evaluate_math("1.234,5 * 2")), std::string("2.469"));
    CHECK_EQ(shown(evaluate_math("15% of 200")), std::string("30"));
    // The value that other programs receive has no formatting.
    const auto large = evaluate_math("1000 * 1000 + 0,5");
    CHECK_EQ(shown(large), std::string("1.000.000,5"));
    CHECK_EQ(large ? large->raw_value : std::string(), std::string("1000000.5"));
    for (const char* language : {"en_US", "pt_BR"}) {
        use_language(language);
        CHECK(evaluate_conversion("2 polegadas em cm").has_value());
        CHECK(evaluate_conversion("2 inches to cm").has_value());
        CHECK(evaluate_conversion("3 libras para kg").has_value());
    }
}

void test_filters_in_both_languages()
{
    const std::vector<std::pair<const char*, const char*>> words = {
        {"image", "images"}, {"imagem", "images"}, {"fotos", "images"},      {"photo", "images"},
        {"folder", "folders"}, {"pasta", "folders"}, {"vídeo", "movies"},    {"videos", "movies"},
        {"música", "audio"}, {"music", "audio"},   {"texto", "text"},        {"text", "text"},
        {"app", "apps"},     {"aplicativos", "apps"}, {"pdf", "pdf"}};
    for (const char* language : {"en_US", "pt_BR"}) {
        use_language(language);
        for (const auto& [word, key] : words) {
            const FilterInfo* filter = filter_for_word(word);
            CHECK(filter && filter->key == key);
            for (const char* scope : {"kind:", "tipo:", "Kind:"}) {
                const auto typed = typed_filter(std::string(scope) + word + " Cat");
                CHECK(typed && typed->key == key && typed->rest == "Cat");
            }
        }
        for (const char* scope : {"name:", "nome:"}) {
            const auto typed = typed_filter(std::string(scope) + "Cat");
            CHECK(typed && typed->key == "name" && typed->rest == "Cat");
        }
        CHECK_FALSE(typed_filter("kind:image").has_value()); // still being typed
        CHECK_FALSE(typed_filter("https://example.org a").has_value());
    }
    CHECK_EQ(typed_filter("kind:image x")->label, std::string("Imagens"));
    CHECK_EQ(typed_filter("kind:image x", true)->label, std::string("Imagem"));
}

void test_search_in_both_languages()
{
    TempDir tmp;
    SearchConfig config;
    config.indexed_dirs = {};
    config.enable_plocate_fallback = false;
    config.enable_web_search = false;
    FileIndexStore index(config, tmp / "index.db");
    ClipboardStore clipboard(config, tmp / "clips.db");
    UsageStateStore usage(tmp / "usage.db");
    usage.assign_key("action:lock", "tr");
    SearchEngine engine(config, &index, &clipboard, &usage);

    const auto finds = [&](const char* query, const std::string& id) {
        const auto results = engine.search(query);
        return std::ranges::any_of(results, [&](const SearchResult& result) { return result.item_id == id; });
    };
    for (const char* language : {"en_US", "pt_BR"}) {
        use_language(language);
        engine.reload_config(config);
        engine.refresh_actions(std::chrono::seconds(0));
        for (const char* query : {"/help", "/ajuda", "/hel", "/aju"})
            CHECK(finds(query, "filter:help"));
        for (const char* query : {"/name", "/nome"})
            CHECK(finds(query, "filter:name"));
        for (const char* query : {"/image", "/imagem"})
            CHECK(finds(query, "filter:images"));
        for (const char* query : {"lock screen", "bloquear tela", "trancar"})
            CHECK(finds(query, "action:lock"));
        for (const char* query : {"empty trash", "esvaziar lixeira"})
            CHECK(finds(query, "action:empty_trash"));
        CHECK(finds("tr", "action:lock")); // the quick key, whatever the language
        const auto actions = get_actions();
        const auto lock = std::ranges::find(actions, "action:lock", &ActionItem::action_id);
        CHECK(lock != actions.end());
        if (lock != actions.end())
            CHECK_EQ(lock->name, text("Lock Screen"));
    }
    CHECK_EQ(text("Lock Screen"), std::string("Bloquear Tela"));
}

} // namespace

int main()
{
    using namespace search_test;
    const TempDir private_cache;
    ::setenv("XDG_CACHE_HOME", (private_cache / "cache").c_str(), 1);
    test_choice_and_fallback();
    test_follows_the_session();
    test_numbers_dates_and_plurals();
    test_preference();
    test_calculator();
    test_filters_in_both_languages();
    test_search_in_both_languages();
    return report("test_language");
}
