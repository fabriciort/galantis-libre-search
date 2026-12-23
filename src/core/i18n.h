// The language of everything a person reads: text, numbers, dates and sizes.
//
// Text goes through the gettext catalogs in po/, the same way as in the other
// Cutefish programs. US English is the source and what remains when a
// translation is missing. Everything here follows one resolved language, so the
// text and the numbers of a process always agree.
#pragma once

#include <base/i18n.h>
#include <base/locale.h>

#include <cstdint>
#include <ctime>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

using cutefish::i18n::format;
using cutefish::i18n::tr;
using cutefish::i18n::trc;
using cutefish::i18n::trNoop;

// The value of ui_language that follows the session.
inline constexpr const char* kSystemLanguage = "system";

// "en_US" and every language with a catalog in po/.
const std::vector<std::string>& ui_languages();
// How a language is called in itself, such as "Português (Brasil)".
std::string language_title(const std::string& language);

// Resolves the choice of the user (kSystemLanguage or one of ui_languages())
// and applies it to the whole process. Cheap when nothing changed.
void use_language(std::string_view choice);
// The language in use, one of ui_languages().
std::string ui_language();

// The language for names that come from elsewhere, such as "Name[fr]" of an
// application: the session's own even without a catalog here, as in the dock.
std::string content_language();

// The LANG, LANGUAGE and LC_ variables of the session. The first ones are those
// the process started with.
using LanguageVariables = std::map<std::string, std::string>;
LanguageVariables session_variables();
// Reads them again after the toolkit followed a change of the session.
void capture_session_variables();
void set_session_variables(const LanguageVariables& variables);
// For the programs started from here: the session's own language, not the one
// chosen for the search. NAME=value strings.
std::vector<std::string> child_environment();

// Dates and numbers in the language in use. Valid until the process ends.
const cutefish::base::Locale& ui_locale();

// The plural form for n; "{n}" becomes n written in the language.
std::string trn(const char* singular, const char* plural, int64_t n);
// 1,234 or 1.234
std::string format_integer(int64_t value);
// Up to `decimals` places, without trailing zeros, with the digits grouped.
std::string format_decimal(double value, int decimals);
// "999 B", "12 KB", "3.8 MB", "1.2 GB"; empty for a negative count.
std::string format_size(int64_t bytes);
// "Today, 2:30 PM", "Yesterday, …" or the short date and the time.
std::string format_moment(std::time_t moment, std::time_t now = 0);

} // namespace search_core
