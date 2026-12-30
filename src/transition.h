#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <ui/application.h>
#include <ui/frame_client.h>
#include <ui/window.h>

namespace motion {

struct Tuning {
    double omega;
    double damping;
};

struct Spring {
    double x = 0;
    double v = 0;
    double target = 0;
    Tuning tuning{25, .81};

    explicit Spring(double value = 0) : x(value), target(value) {}
    void aim(double goal, Tuning params) {
        target = goal;
        tuning = params;
    }

    // Exact solution of x'' + 2ζω x' + ω²(x - target) = 0 over the elapsed
    // interval. Retargeting only changes the force, never displacement or speed.
    bool step(double dt, double tolerance = .01) {
        const auto [w, z] = tuning;
        const double a = z * w;
        const double d = x - target;
        const double b = w * std::sqrt(std::abs(1 - z*z));
        double c, s;
        if (z > 1) {
            const double slow = std::exp((-a + b) * dt);
            const double fast = std::exp((-a - b) * dt);
            c = (slow + fast) / 2;
            s = (slow - fast) / (2*b);
        } else {
            const double decay = std::exp(-a * dt);
            c = decay * std::cos(b * dt);
            s = decay * (b == 0 ? dt : std::sin(b * dt) / b);
        }
        x = target + d*c + (v + a*d)*s;
        v = v*c - (a*v + w*w*d)*s;
        if (std::abs(x - target) < tolerance && std::abs(v) < w*tolerance) {
            x = target;
            v = 0;
            return false;
        }
        return true;
    }
};

// Position relative to a fixed anchor. Each axis can start or reverse independently.
struct Shape {
    Spring width, height, y, radius;
    Shape(double w, double h, double offset, double r)
        : width(w), height(h), y(offset), radius(r) {}
    void aim(double w, double h, double offset, double r, Tuning horizontal, Tuning vertical) {
        width.aim(w, horizontal);
        height.aim(h, vertical);
        y.aim(offset, vertical);
        radius.aim(r, vertical);
    }
    bool step(double dt, double tolerance = .01) {
        bool moving = width.step(dt, tolerance);
        moving |= height.step(dt, tolerance);
        moving |= y.step(dt, tolerance);
        moving |= radius.step(dt, tolerance);
        return moving;
    }
};

class FrameLoop final : public cutefish::ui::FrameClient {
public:
    using FrameClient::FrameClient;
    std::function<bool(double)> advance;
    void start() {
        if (isTicking()) return;
        previous = 0;
        startTicking();
    }
    void stop() { stopTicking(); }
    // The time of the frame that is advancing, CLOCK_MONOTONIC.
    uint64_t now() const { return previous; }
    bool isLocked60() const { return false; }
private:
    // Submit on every compositor frame callback without locking to 60 Hz:
    // 3x interleaved measurements on 120 Hz DP-1 with official cutefish-compositor
    // 702ac6c showed the cross-stage 60 Hz lock strictly worsened >=25 ms frames
    // (15.9% vs 9.0% total) and stalled lightweight stages like searching
    // (17.3% vs 0.7% >=25 ms, dropping 59.9% -> 34.5% at 8.3 ms).
    uint64_t previous = 0;

    void tick(uint64_t now) override {
        const double dt = previous && now > previous ? (now - previous) * 1e-9 : 0;
        previous = now;
        if (!advance(dt)) stopTicking();
    }
};

}
