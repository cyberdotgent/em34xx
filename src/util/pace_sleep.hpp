// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>

namespace em34xx {

// Short sleeps for pacing a thread to the wall clock. std::this_thread::
// sleep_for will not do on Windows: MinGW's returns at once for less than
// 1 ms, so a loop around it spins, and longer ones take up to 15.6 ms.
// Here Windows 10 (1803) and later use a high-resolution timer; older
// versions sleep whole milliseconds, late as ever, but never spin.
// Used by one thread at a time.
class PaceSleeper {
public:
    PaceSleeper();
    ~PaceSleeper();
    PaceSleeper(const PaceSleeper&) = delete;
    PaceSleeper& operator=(const PaceSleeper&) = delete;

    // The shortest sleep worth asking for.
    std::chrono::microseconds shortest() const;
    // Sleeps for about `d`; may take longer.
    void sleep(std::chrono::nanoseconds d);

private:
    void* timer_ = nullptr;   // Windows: the timer, or null without one
};

} // namespace em34xx
