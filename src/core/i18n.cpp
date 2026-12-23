#include "i18n.h"

#include "identity.h"

#include <libintl.h>
#include <locale.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <clocale>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>

extern char** environ;

#ifndef GALANTIS_SEARCH_CATALOGS
#define GALANTIS_SEARCH_CATALOGS ""
#endif

namespace search_core {
namespace {

using cutefish::base::Locale;
using cutefish::base::RegionalPreferences;

constexpr const char* kEnglish = "en_US";

struct State {
    std::mutex mutex;
    std::optional<LanguageVariables> session;
    std::string choice;
    // What Locale::system() was read from.
    std::optional<LanguageVariables> dates;
    std::string language = kEnglish;
    bool applied = false;
    // References given by ui_locale() stay valid, so the old ones are kept. The
    // language changes a few times in the life of a process at most.
    std::vector<std::unique_ptr<const Locale>> locales;
    std::atomic<const Locale*> locale{nullptr};
};

State& state()
{
    static State instance;
    return instance;
}

bool language_variable(std::string_view name)
{
    return name == "LANG" || name == "LANGUAGE" || name.starts_with("LC_");
}

LanguageVariables read_variables()
{
    LanguageVariables variables;
    for (char** entry = environ; entry && *entry; ++entry) {
        const std::string_view text(*entry);
        const size_t equal = text.find('=');
        if (equal != std::string_view::npos && language_variable(text.substr(0, equal)))
            variables.emplace(text.substr(0, equal), text.substr(equal + 1));
    }
    return variables;
}

const LanguageVariables& session(State& s)
{
    if (!s.session)
        s.session = read_variables();
    return *s.session;
}

std::string value_of(const LanguageVariables& variables, const char* name)
{
    const auto found = variables.find(name);
    return found == variables.end() ? std::string() : found->second;
}

// The locale of a category, by the precedence of the C library.
std::string category_locale(const LanguageVariables& variables, const char* category)
{
    for (const char* name : {"LC_ALL", category, "LANG"}) {
        if (std::string value = value_of(variables, name); !value.empty())
            return value;
    }
    return {};
}

// "pt_BR" for "pt_BR.UTF-8@euro".
std::string plain_name(std::string_view locale)
{
    return std::string(locale.substr(0, locale.find_first_of(".@")));
}

bool c_locale(std::string_view locale)
{
    const std::string name = plain_name(locale);
    return name.empty() || name == "C" || name == "POSIX";
}

std::optional<std::string> supported(std::string_view locale)
{
    const std::string name = plain_name(locale);
    const std::string language = name.substr(0, name.find('_'));
    if (language == "en")
        return kEnglish;
    const std::vector<std::string>& known = ui_languages();
    for (const std::string& candidate : {name, language}) {
        if (std::find(known.begin(), known.end(), candidate) != known.end())
            return candidate;
    }
    return std::nullopt;
}

std::string resolve(const std::string& choice, const LanguageVariables& variables)
{
    if (choice != kSystemLanguage)
        return supported(choice).value_or(kEnglish);
    const std::string messages = category_locale(variables, "LC_MESSAGES");
    if (c_locale(messages))
        return kEnglish;
    // LANGUAGE is a list by preference, separated by colons.
    const std::string list = value_of(variables, "LANGUAGE");
    for (size_t at = 0; at < list.size();) {
        const size_t end = std::min(list.find(':', at), list.size());
        if (const auto found = supported(std::string_view(list).substr(at, end - at)))
            return *found;
        at = end + 1;
    }
    return supported(messages).value_or(kEnglish);
}

void write_variables(const LanguageVariables& variables)
{
    for (const auto& [name, value] : read_variables()) {
        if (!variables.contains(name))
            ::unsetenv(name.c_str());
    }
    for (const auto& [name, value] : variables)
        ::setenv(name.c_str(), value.c_str(), 1);
}

// gettext ignores LANGUAGE in the C locale, and writes "?" for what the
// character set does not have.
void ensure_translatable(const std::string& language)
{
    const auto unusable = [](int category) {
        const char* name = std::setlocale(category, nullptr);
        return !name || c_locale(name);
    };
    if (unusable(LC_CTYPE))
        std::setlocale(LC_CTYPE, "C.UTF-8");
    if (language == kEnglish || !unusable(LC_MESSAGES))
        return;
    std::vector<std::string> candidates = {language + ".UTF-8", std::string(kEnglish) + ".UTF-8"};
    for (const std::string& known : ui_languages())
        candidates.push_back(known + ".UTF-8");
    for (const std::string& candidate : candidates) {
        if (std::setlocale(LC_MESSAGES, candidate.c_str()))
            return;
    }
}

bool locale_installed(const std::string& language)
{
    const locale_t found = ::newlocale(LC_TIME_MASK | LC_MESSAGES_MASK, (language + ".UTF-8").c_str(), nullptr);
    if (found)
        ::freelocale(found);
    return found != nullptr;
}

Locale make_locale(const std::string& choice, const std::string& language,
                   const LanguageVariables& variables)
{
    RegionalPreferences preferences = RegionalPreferences::read(RegionalPreferences::sessionPath());
    if (choice != kSystemLanguage) {
        // A chosen language brings its own formats; the clock stays the user's.
        RegionalPreferences own;
        own.twentyFourHour = preferences.twentyFourHour;
        return Locale::regional(language, own);
    }
    if (preferences.region.empty()) {
        const std::string name = plain_name(category_locale(variables, "LC_TIME"));
        if (const size_t at = name.find('_'); at != std::string::npos)
            preferences.region = name.substr(at + 1);
    }
    return Locale::regional(language, preferences);
}

void apply(State& s)
{
    const LanguageVariables variables = session(s);
    s.language = resolve(s.choice, variables);
    LanguageVariables own = variables;
    own.insert_or_assign("LANGUAGE", s.language);
    write_variables(own);
    Locale::setProcessLocale();
    ensure_translatable(s.language);
    // What the toolkit draws by itself, such as the weekday on the calendar
    // icon, follows LC_TIME. With a language chosen here it is read from there
    // instead, and the environment goes back right away: it is the session's.
    LanguageVariables dates = own;
    if (resolve(kSystemLanguage, variables) != s.language && locale_installed(s.language)) {
        dates.erase("LC_ALL");
        dates.insert_or_assign("LC_TIME", s.language + ".UTF-8");
        dates.insert_or_assign("LC_MESSAGES", s.language + ".UTF-8");
    }
    // The first reading takes 4 ms, too much for opening the panel. At the start
    // of a process that uses the session's, it is left for whoever needs it.
    if (s.applied ? s.dates != dates : dates != own) {
        write_variables(dates);
        Locale::reloadSystem();
        write_variables(own);
    }
    s.dates = std::move(dates);
    cutefish::i18n::setDomain(kPackage);
    if (const char* directory = std::getenv("GALANTIS_SEARCH_LOCALE_DIR"); directory && *directory)
        ::bindtextdomain(kPackage, directory);
    // Made by ui_locale() when it is needed, for the same reason.
    s.locale.store(nullptr);
    s.applied = true;
}

std::string replace_first(std::string text, std::string_view from, std::string_view to)
{
    if (const size_t at = text.find(from); at != std::string::npos)
        text.replace(at, from.size(), to);
    return text;
}

} // namespace

const std::vector<std::string>& ui_languages()
{
    static const std::vector<std::string> languages = [] {
        std::vector<std::string> list = {kEnglish};
        const std::string_view catalogs(GALANTIS_SEARCH_CATALOGS);
        for (size_t at = 0; at < catalogs.size();) {
            const size_t end = std::min(catalogs.find(',', at), catalogs.size());
            if (end > at)
                list.emplace_back(catalogs.substr(at, end - at));
            at = end + 1;
        }
        return list;
    }();
    return languages;
}

std::string language_title(const std::string& language)
{
    // The territory of the source language says nothing to the reader.
    return Locale::languageName(language == kEnglish ? "en" : language, language);
}

void use_language(std::string_view choice)
{
    State& s = state();
    const std::lock_guard<std::mutex> guard(s.mutex);
    if (s.applied && s.choice == choice)
        return;
    s.choice = choice;
    apply(s);
}

std::string ui_language()
{
    State& s = state();
    const std::lock_guard<std::mutex> guard(s.mutex);
    return s.language;
}

std::string content_language()
{
    State& s = state();
    const std::lock_guard<std::mutex> guard(s.mutex);
    if (s.choice != kSystemLanguage)
        return s.language;
    const LanguageVariables& variables = session(s);
    const std::string messages = category_locale(variables, "LC_MESSAGES");
    if (c_locale(messages))
        return s.language;
    const std::string list = value_of(variables, "LANGUAGE");
    const std::string first = plain_name(std::string_view(list).substr(0, list.find(':')));
    return first.empty() ? plain_name(messages) : first;
}

LanguageVariables session_variables()
{
    State& s = state();
    const std::lock_guard<std::mutex> guard(s.mutex);
    return session(s);
}

void capture_session_variables()
{
    State& s = state();
    const std::lock_guard<std::mutex> guard(s.mutex);
    s.session = read_variables();
    s.dates.reset(); // the toolkit has read it again
    if (s.applied)
        apply(s);
}

void set_session_variables(const LanguageVariables& variables)
{
    State& s = state();
    const std::lock_guard<std::mutex> guard(s.mutex);
    if (session(s) == variables && s.applied)
        return;
    s.session = variables;
    if (s.applied)
        apply(s);
}

std::vector<std::string> child_environment()
{
    State& s = state();
    const std::lock_guard<std::mutex> guard(s.mutex);
    std::vector<std::string> entries;
    for (char** entry = environ; entry && *entry; ++entry) {
        const std::string_view text(*entry);
        if (!language_variable(text.substr(0, text.find('='))))
            entries.emplace_back(text);
    }
    for (const auto& [name, value] : session(s))
        entries.push_back(name + "=" + value);
    return entries;
}

const Locale& ui_locale()
{
    State& s = state();
    if (const Locale* locale = s.locale.load())
        return *locale;
    const std::lock_guard<std::mutex> guard(s.mutex);
    if (const Locale* locale = s.locale.load())
        return *locale;
    // Before use_language(), the source language with its own formats.
    s.locales.push_back(std::make_unique<const Locale>(
        s.applied ? make_locale(s.choice, s.language, session(s)) : Locale::regional(kEnglish, {})));
    s.locale.store(s.locales.back().get());
    return *s.locales.back();
}

std::string trn(const char* singular, const char* plural, int64_t n)
{
    const auto count = static_cast<unsigned long>(n < 0 ? -n : n);
    return format(::dngettext(kPackage, singular, plural, count), {{"n", format_integer(n)}});
}

std::string format_integer(int64_t value)
{
    return ui_locale().toString(value);
}

std::string format_decimal(double value, int decimals)
{
    const Locale& locale = ui_locale();
    std::string text = locale.toString(value, decimals);
    const std::string point = locale.decimalPoint();
    if (decimals <= 0 || text.find(point) == std::string::npos)
        return text;
    const std::string zero = locale.zeroDigit();
    while (text.ends_with(zero))
        text.resize(text.size() - zero.size());
    if (text.ends_with(point))
        text.resize(text.size() - point.size());
    return text;
}

std::string format_size(int64_t bytes)
{
    constexpr double kKilo = 1024.0;
    const auto size = static_cast<double>(bytes);
    const Locale& locale = ui_locale();
    if (bytes < 0)
        return {};
    if (size < kKilo)
        return format(tr("{size} B"), {{"size", format_integer(bytes)}});
    if (size < kKilo * kKilo)
        return format(tr("{size} KB"), {{"size", locale.toString(size / kKilo, 0)}});
    if (size < kKilo * kKilo * kKilo)
        return format(tr("{size} MB"), {{"size", locale.toString(size / (kKilo * kKilo), 1)}});
    return format(tr("{size} GB"), {{"size", locale.toString(size / (kKilo * kKilo * kKilo), 1)}});
}

std::string format_moment(std::time_t moment, std::time_t now)
{
    using Type = Locale::FormatType;
    if (now == 0)
        now = std::time(nullptr);
    std::tm then{};
    std::tm today{};
    if (!::localtime_r(&moment, &then) || !::localtime_r(&now, &today))
        return {};
    const Locale& locale = ui_locale();
    const std::string clock =
        locale.toString(cutefish::base::ClockTime{then.tm_hour, then.tm_min, then.tm_sec, 0}, Type::Short);
    const auto same_day = [&](const std::tm& day) {
        return then.tm_year == day.tm_year && then.tm_yday == day.tm_yday;
    };
    if (same_day(today))
        return format(tr("Today, {time}"), {{"time", clock}});
    // The day before by the calendar: a day is not always 24 hours long.
    std::tm before = today;
    before.tm_mday -= 1;
    before.tm_isdst = -1;
    if (std::mktime(&before) != -1 && same_day(before))
        return format(tr("Yesterday, {time}"), {{"time", clock}});
    const std::string pattern = replace_first(locale.dateFormat(Type::Short), "yyyy", "yy");
    const std::string date = locale.toString(
        cutefish::base::CalendarDate{then.tm_year + 1900, then.tm_mon + 1, then.tm_mday}, pattern);
    return format(tr("{date}, {time}"), {{"date", date}, {"time", clock}});
}

} // namespace search_core
