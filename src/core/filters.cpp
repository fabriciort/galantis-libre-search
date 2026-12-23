#include "filters.h"

#include "i18n.h"
#include "text.h"

#include <algorithm>

namespace search_core {
namespace {

// The words that the catalog in use adds.
std::vector<std::string> translated_words(const FilterInfo& filter)
{
    std::string_view words;
    if (filter.key == "images")
        // TRANSLATORS: Words that select the filter when typed after "/" or
        // "kind:", separated by semicolons, in lower case.
        words = trc("filter words", "image;images;photo;photos");
    else if (filter.key == "folders")
        words = trc("filter words", "folder;folders");
    else if (filter.key == "movies")
        words = trc("filter words", "movie;movies;video;videos");
    else if (filter.key == "audio")
        words = trc("filter words", "audio;music");
    else if (filter.key == "text")
        words = trc("filter words", "text;texts");
    else if (filter.key == "apps")
        words = trc("filter words", "app;apps;application;applications");
    std::vector<std::string> list;
    for (const std::string& word : split(words, ";")) {
        if (std::string clean = casefold(strip(word)); !clean.empty())
            list.push_back(std::move(clean));
    }
    return list;
}

template <typename Predicate>
bool any_word(const FilterInfo& filter, Predicate matches)
{
    if (matches(filter.key) || std::any_of(filter.words.begin(), filter.words.end(), matches))
        return true;
    const std::vector<std::string> more = translated_words(filter);
    return std::any_of(more.begin(), more.end(), matches);
}

} // namespace

const std::vector<FilterInfo>& filters()
{
    static const std::vector<FilterInfo> table = {
        {"pdf", "PDF", "PDF", "application/pdf", {"pdfs"}},
        {"images", trNoop("Images"), trNoop("Image"), "image/%",
         {"image", "photo", "photos", "imagem", "imagens", "foto", "fotos"}},
        {"folders", trNoop("Folders"), trNoop("Folder"), "inode/directory", {"folder", "pasta", "pastas"}},
        {"movies", trNoop("Videos"), trNoop("Video"), "video/%",
         {"movie", "video", "videos", "vídeo", "vídeos"}},
        {"audio", trNoop("Audio"), trNoop("Audio"), "audio/%", {"music", "áudio", "música", "musica"}},
        {"text", trNoop("Text"), trNoop("Text"), "text/%", {"texts", "texto", "textos"}},
        {"apps", trNoop("Applications"), trNoop("Application"), "",
         {"app", "application", "applications", "aplicativo", "aplicativos"}},
    };
    return table;
}

const FilterInfo* find_filter(std::string_view key)
{
    for (const FilterInfo& filter : filters()) {
        if (filter.key == key)
            return &filter;
    }
    return nullptr;
}

const FilterInfo* filter_for_word(std::string_view word)
{
    for (const FilterInfo& filter : filters()) {
        if (any_word(filter, [&](std::string_view candidate) { return candidate == word; }))
            return &filter;
    }
    return nullptr;
}

bool filter_word_starts(const FilterInfo& filter, std::string_view beginning)
{
    return any_word(filter, [&](std::string_view word) { return word.starts_with(beginning); });
}

bool is_kind_scope(std::string_view name)
{
    // TRANSLATORS: The scope typed before a colon, as in "kind:image". One word, in lower case.
    return name == "kind" || name == "tipo" || name == trc("search scope", "kind");
}

bool is_name_scope(std::string_view name)
{
    // TRANSLATORS: The scope typed before a colon, as in "name:report". One word, in lower case.
    return name == "name" || name == "nome" || name == "title" || name == "título"
        || name == trc("search scope", "name");
}

std::optional<TypedFilter> typed_filter(std::string_view text, bool singular_label)
{
    const size_t colon = text.find(':');
    if (colon == std::string_view::npos)
        return std::nullopt;
    const std::string scope = casefold(text.substr(0, colon));
    if (is_name_scope(scope) && scope != "title" && scope != "título")
        return TypedFilter{"name", tr("Name"), "name:", std::string(text.substr(colon + 1))};
    const size_t space = text.find(' ', colon);
    if (!is_kind_scope(scope) || space == std::string_view::npos)
        return std::nullopt;
    const FilterInfo* filter = filter_for_word(casefold(text.substr(colon + 1, space - colon - 1)));
    if (!filter)
        return std::nullopt;
    return TypedFilter{std::string(filter->key), tr(singular_label ? filter->singular : filter->label),
                       "kind:" + std::string(filter->key) + " ", std::string(text.substr(space + 1))};
}

} // namespace search_core
