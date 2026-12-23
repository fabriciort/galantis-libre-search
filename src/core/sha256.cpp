#include "sha256.h"

#include <cstring>

namespace search_core {
namespace {

constexpr std::array<uint32_t, 64> round_constants = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

constexpr std::array<uint32_t, 8> initial_state = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                                    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

uint32_t rotate_right(uint32_t value, unsigned bits)
{
    return (value >> bits) | (value << (32 - bits));
}

} // namespace

Sha256Digest sha256(std::string_view data)
{
    std::array<uint32_t, 8> state = initial_state;
    std::array<unsigned char, 128> block {};
    uint64_t total = 0;

    const auto compress = [&](const unsigned char* chunk) {
        std::array<uint32_t, 64> words {};
        for (size_t i = 0; i < 16; ++i) {
            words[i] = (uint32_t{chunk[4 * i]} << 24) | (uint32_t{chunk[4 * i + 1]} << 16) | (uint32_t{chunk[4 * i + 2]} << 8)
                | uint32_t{chunk[4 * i + 3]};
        }
        for (size_t i = 16; i < words.size(); ++i) {
            const uint32_t s0 = rotate_right(words[i - 15], 7) ^ rotate_right(words[i - 15], 18) ^ (words[i - 15] >> 3);
            const uint32_t s1 = rotate_right(words[i - 2], 17) ^ rotate_right(words[i - 2], 19) ^ (words[i - 2] >> 10);
            words[i] = words[i - 16] + s0 + words[i - 7] + s1;
        }
        uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
        for (size_t i = 0; i < words.size(); ++i) {
            const uint32_t sum1 = rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
            const uint32_t choice = (e & f) ^ (~e & g);
            const uint32_t first = h + sum1 + choice + round_constants[i] + words[i];
            const uint32_t sum0 = rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
            const uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t second = sum0 + majority;
            h = g;
            g = f;
            f = e;
            e = d + first;
            d = c;
            c = b;
            b = a;
            a = first + second;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
        state[5] += f;
        state[6] += g;
        state[7] += h;
    };

    size_t offset = 0;
    while (offset + 64 <= data.size()) {
        compress(reinterpret_cast<const unsigned char*>(data.data()) + offset);
        offset += 64;
        total += 64;
    }
    const size_t rest = data.size() - offset;
    std::memcpy(block.data(), data.data() + offset, rest);
    block[rest] = 0x80;
    const size_t padding = rest + 9 <= 64 ? 64 : 128;
    const uint64_t bits = (total + rest) * 8;
    for (size_t i = 0; i < 8; ++i)
        block[padding - 1 - i] = static_cast<unsigned char>(bits >> (8 * i));
    compress(block.data());
    if (padding == 128)
        compress(block.data() + 64);

    Sha256Digest digest;
    for (size_t i = 0; i < state.size(); ++i) {
        digest.bytes[4 * i] = static_cast<uint8_t>(state[i] >> 24);
        digest.bytes[4 * i + 1] = static_cast<uint8_t>(state[i] >> 16);
        digest.bytes[4 * i + 2] = static_cast<uint8_t>(state[i] >> 8);
        digest.bytes[4 * i + 3] = static_cast<uint8_t>(state[i]);
    }
    return digest;
}

std::string Sha256Digest::hex() const
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const uint8_t byte : bytes) {
        out += digits[byte >> 4];
        out += digits[byte & 0x0F];
    }
    return out;
}

} // namespace search_core
