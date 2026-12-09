// SPDX-License-Identifier: GPL-3.0-or-later
// A terminal's sound on the desktop: each time the alarm tone starts (the
// devices report it only when it changes), the front end's alert(), which
// plays the desktop's own alert sound once, whatever the tone's length or
// pitch. Keyboard clicks and the speaker gate (POST's beep codes) are not
// played. Starts closer together than min_interval (host time) are
// dropped, so a fast emulation speed or firmware toggling the alarm in a
// loop does not queue a train of desktop sounds on the UI thread.
#pragma once

#include "frontend/frontend.hpp"
#include "machine/peripherals.hpp"
#include "util/log.hpp"

#include <atomic>
#include <chrono>

namespace em34xx {

class DesktopAlertSink : public AudioSink {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::milliseconds kMinInterval{250};

    explicit DesktopAlertSink(Frontend& frontend, Clock::duration min_interval = kMinInterval)
        : frontend_(frontend), min_interval_(min_interval) {}

    // Off: the alarm makes no sound (--no-alarm, the Settings dialog). Any
    // thread.
    void set_enabled(bool on) { enabled_.store(on); }

    // Emulation thread, machine lock held (AudioSink).
    void tone(bool on, double) override {
        if (!on || !enabled_.load()) return;
        const Clock::time_point now = Clock::now();
        if (played_ && now - last_ < min_interval_) return;
        played_ = true;
        last_ = now;
        LOG_DEBUG("sound", "alarm: the desktop's alert sound");
        frontend_.alert();
    }
    void speaker(bool) override {}
    void click() override {}

private:
    Frontend& frontend_;
    const Clock::duration min_interval_;
    std::atomic<bool> enabled_{true};
    bool played_ = false;
    Clock::time_point last_{};
};

} // namespace em34xx
