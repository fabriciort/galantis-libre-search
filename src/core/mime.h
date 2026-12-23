// MIME type lookup from a file name, with the behaviour of
// mimetypes.guess_type(name)[0].
#pragma once

#include <string>
#include <string_view>

namespace search_core {

// The MIME type for a file name, or empty when the suffix is unknown.
std::string guess_mime_type(std::string_view filename);

} // namespace search_core
