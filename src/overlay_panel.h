// Minimal interface shared by the classic panel and the golden-gate
// panel so overlay.cpp can instantiate either style without touching the
// classic rendering or interaction code.
#pragma once

#include "cues.h"
#include "placer.h"

#include <base/json.h>
#include <ui/view.h>

class OverlayPanel : public cutefish::ui::View {
public:
    ~OverlayPanel() override = default;

    // Handle an incoming JSON IPC message from the resident controller.
    virtual void receive(const cutefish::base::json::Value& msg) = 0;
    // Close the panel when the window loses focus or is closed externally.
    virtual void lostFocus() = 0;
    // What moves the window, from before it is shown until it closes.
    Placer* placer = nullptr;
    Cues* cues = nullptr;
    // Notify the panel about pointer movement inside the window.
    virtual void motion(bool moved) = 0;
    // Return whether the panel is still open and owns an active window.
    virtual bool isOpen() const = 0;
};
