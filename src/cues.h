// The sounds of the search when its card opens, closes or becomes another one.
// Another program (chime) plays them: it starts with the first opening, keeps
// the device awake while the search is open, and ends some time after that.
#pragma once

#include "chime.h"
#include "core/platform.h"

#include <sys/socket.h>
#include <unistd.h>

#include <string>
#include <utility>

class Cues {
public:
    Cues() = default;
    ~Cues() { drop(); }
    Cues(const Cues&) = delete;
    Cues& operator=(const Cues&) = delete;

    void setEnabled(bool enabled)
    {
        m_enabled = enabled;
        if (!enabled)
            drop();
    }
    // The search is on the screen, for the device to wake up before a sound.
    void opened()
    {
        if (!m_enabled || tell(chime::kOpened))
            return;
        drop();
        if (const auto player = search_core::spawn_listening({search_core::program_path("chime"), "--panel"}))
            m_player = *player;
        tell(chime::kOpened);
    }
    void closed() { tell(chime::kClosed); }

    // What the search shows, once per frame. Only what is different from the
    // frame before is heard, so a change in several steps has one sound.
    void show(bool card, int what)
    {
        const std::pair now{card, what};
        const char sound = chime::movement(std::exchange(m_shown, now), now);
        if (!sound)
            return;
        if (recorded)
            *recorded += sound;
        tell(sound);
    }
    std::string* recorded = nullptr; // for the tests

private:
    bool tell(char what) const
    {
        return m_player >= 0 && ::send(m_player, &what, 1, MSG_NOSIGNAL | MSG_DONTWAIT) == 1;
    }
    void drop()
    {
        if (m_player >= 0)
            ::close(std::exchange(m_player, -1));
    }

    bool m_enabled = false;
    int m_player = -1;
    std::pair<bool, int> m_shown{false, 0};
};
