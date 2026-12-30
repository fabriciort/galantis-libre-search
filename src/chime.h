// The sounds of the search and of the window that asks about an AppImage:
// reading them, when they may begin, and how one gives way to the next. The way
// to the speakers is in chime.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace chime {

inline constexpr uint32_t kRate = 48000;
// A device that sleeps, such as the speakers of a monitor, swallows the
// beginning of what wakes it. The sound waits until it has been awake for this.
inline constexpr double kWakeUp = 0.6;
// The device of a computer that is slow to wake. Later than this, the sound
// would be about nothing any more.
inline constexpr double kLate = 1.5;
// The same for the sound of a movement, which is over sooner.
inline constexpr double kLateMovement = 0.2;
// The same sound again before this would be a stutter.
inline constexpr double kApart = 0.33;

// What the search writes to the program.
inline constexpr char kOpened = 'o', kClosed = 'x', kExpand = 'e', kCollapse = 'c', kSwitch = 's';

// What is heard when the search goes from one state to another: whether it has
// a card, and which one. 0 for nothing.
inline char movement(std::pair<bool, int> before, std::pair<bool, int> now)
{
    if (before.first != now.first)
        return now.first ? kExpand : kCollapse;
    return now.first && before.second != now.second ? kSwitch : 0;
}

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

    double late = kLate;

    enum class Step { Wait, Begin, GiveUp };
    Step at(double now) const
    {
        if (!asked)
            return Step::Wait;
        if (now - *asked > late)
            return Step::GiveUp;
        return awake && now - *awake >= kWakeUp ? Step::Begin : Step::Wait;
    }
};

// One sound at a time. The one that was being heard fades while the next begins.
class Mixer {
public:
    static constexpr size_t kFade = kRate * 55 / 1000; // frames

    void play(const std::vector<float>& sound)
    {
        m_voices[1] = m_voices[0];
        m_voices[1].fading = 0;
        m_voices[0] = {&sound, 0, -1};
    }
    bool isIdle() const
    {
        return std::ranges::none_of(m_voices, [](const Voice& voice) { return voice.sound; });
    }
    // Adds to `out`, two channels.
    void mix(float* out, size_t frames)
    {
        for (Voice& voice : m_voices) {
            for (size_t i = 0; voice.sound && i < frames; ++i) {
                const bool gone = voice.fading >= static_cast<int64_t>(kFade);
                if (gone || voice.place + 2 > voice.sound->size()) {
                    voice = {};
                    break;
                }
                const float gain = voice.fading < 0 ? 1.0f : 1.0f - float(voice.fading++) / float(kFade);
                out[2 * i] += gain * (*voice.sound)[voice.place];
                out[2 * i + 1] += gain * (*voice.sound)[voice.place + 1];
                voice.place += 2;
            }
        }
    }

private:
    struct Voice {
        const std::vector<float>* sound = nullptr;
        size_t place = 0;    // the next sample
        int64_t fading = -1; // frames since it began to
    };
    std::array<Voice, 2> m_voices;
};

} // namespace chime
