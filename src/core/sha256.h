// SHA-256 (FIPS 180-4), used for clipboard entry hashes the way hashlib did.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace search_core {

struct Sha256Digest {
    std::array<uint8_t, 32> bytes {};

    // Lower-case hexadecimal, like hashlib.sha256().hexdigest().
    std::string hex() const;
};

Sha256Digest sha256(std::string_view data);

} // namespace search_core
