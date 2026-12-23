// Shared file metadata formatting and lightweight image header inspection
// used by both visual styles.
#pragma once

#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>

namespace search_core {

struct ImageDimensions {
    int width = 0;
    int height = 0;
};

// Reads pixel dimensions directly from PNG/GIF/BMP/JPEG/WebP file headers
// without decoding the image payload.
std::optional<ImageDimensions> read_image_dimensions(const std::string& path,
                                                     std::string_view mime = {});

// Plain Portuguese type label (e.g. "Imagem PNG", "Documento PDF", "Pasta").
std::string friendly_file_type(std::string_view mime, std::string_view path, bool is_dir);

// Compact parent directory label ("Pasta pessoal", "~/Imagens/Capturas", ...).
std::string compact_folder_label(std::string_view path);

// Standardized detail line: "tipo · [L × A px · ]tamanho · data · pasta[ · trecho]".
std::string format_file_detail_line(const std::string& path, bool is_dir, int64_t size,
                                    double mtime, std::string_view mime,
                                    std::string_view snippet = {},
                                    std::optional<ImageDimensions> dims = std::nullopt,
                                    std::time_t now = 0);

} // namespace search_core
