// The sound of the window that asks about an AppImage: reading it, and when it
// may begin. The way to the speakers is in chime.cpp.
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace chime {

inline constexpr uint32_t kRate = 48000;
// A device that sleeps, such as the speakers of a monitor, swallows the
// beginning of what wakes it. The sound waits until it has been awake for this.
inline constexpr double kWakeUp = 0.6;
// The device of a computer that is slow to wake. Later than this, the sound
// would be about nothing any more.
inline constexpr double kLate = 1.5;

// The samples of a WAV of 48 kHz, two channels and 16 or 24 bits, from -1 to 1.
// Nullopt for anything else.
inline std::optional<std::vector<float>> read_wav(std::string_view bytes)
{
    const auto number = [&](size_t at, size_t size) {
        uint32_t value = 0;
        for (size_t i = 0; i < size; ++i)
            value |= uint32_t(static_cast<unsigned char>(bytes[at + i])) << (8 * i);
        return value;
    };
    if (bytes.size() < 12 || bytes.substr(0, 4) != "RIFF" || bytes.substr(8, 4) != "WAVE")
        return std::nullopt;
    uint32_t bits = 0;
    for (size_t at = 12; bytes.size() - at >= 8;) {
        const std::string_view name = bytes.substr(at, 4);
        const uint32_t size = number(at + 4, 4);
        at += 8;
        if (size > bytes.size() - at)
            return std::nullopt;
        if (name == "fmt ") {
            if (size < 16 || number(at, 2) != 1 || number(at + 2, 2) != 2 || number(at + 4, 4) != kRate)
                return std::nullopt;
            bits = number(at + 14, 2);
            if (bits != 16 && bits != 24)
                return std::nullopt;
        } else if (name == "data") {
            const size_t step = bits / 8;
            if (step == 0 || size < 2 * step)
                return std::nullopt;
            std::vector<float> samples(size / (2 * step) * 2);
            for (size_t i = 0; i < samples.size(); ++i) {
                // In the top of the 32 bits, to keep the sign.
                const auto value = static_cast<int32_t>(number(at + i * step, step) << (32 - bits));
                samples[i] = float(double(value) / 2147483648.0);
            }
            return samples;
        }
        at += size + (size & 1);
        if (at > bytes.size())
            break;
    }
    return std::nullopt;
}

// Decides what is heard, in seconds of one clock.
struct Cue {
    std::optional<double> asked; // the window is on the screen
    std::optional<double> awake; // since when the device is, once it is known

    enum class Step { Wait, Begin, GiveUp };
    Step at(double now) const
    {
        if (!asked)
            return Step::Wait;
        if (now - *asked > kLate)
            return Step::GiveUp;
        return awake && now - *awake >= kWakeUp ? Step::Begin : Step::Wait;
    }
};

} // namespace chime
