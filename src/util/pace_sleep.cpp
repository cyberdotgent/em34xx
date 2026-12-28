// SPDX-License-Identifier: GPL-3.0-or-later
#include "util/pace_sleep.hpp"

#include <algorithm>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#else
#include <thread>
#endif

namespace em34xx {

#ifdef _WIN32

// Windows before 10 (1803) refuses the flag: no timer then.
PaceSleeper::PaceSleeper()
    : timer_(::CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                      SYNCHRONIZE | TIMER_MODIFY_STATE)) {}

PaceSleeper::~PaceSleeper() {
    if (timer_) ::CloseHandle(timer_);
}

std::chrono::microseconds PaceSleeper::shortest() const {
    return timer_ ? std::chrono::microseconds(250) : std::chrono::milliseconds(1);
}

void PaceSleeper::sleep(std::chrono::nanoseconds d) {
    if (d.count() <= 0) return;
    if (timer_) {
        LARGE_INTEGER due;
        due.QuadPart = -std::max<long long>(1, d.count() / 100);   // relative, in 100 ns units
        if (::SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE) &&
            ::WaitForSingleObject(timer_, INFINITE) == WAIT_OBJECT_0)
            return;
    }
    ::Sleep(DWORD(std::chrono::ceil<std::chrono::milliseconds>(d).count()));   // never 0, which only yields
}

#else

PaceSleeper::PaceSleeper() = default;
PaceSleeper::~PaceSleeper() = default;
std::chrono::microseconds PaceSleeper::shortest() const { return std::chrono::microseconds(250); }
void PaceSleeper::sleep(std::chrono::nanoseconds d) { std::this_thread::sleep_for(d); }

#endif

} // namespace em34xx
