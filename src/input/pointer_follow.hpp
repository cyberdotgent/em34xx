// SPDX-License-Identifier: GPL-3.0-or-later
// Absolute pointing with the terminal's relative mouse. The host side works
// out the movement that puts the terminal's pointer on the screen cell under
// the host's pointer; the terminal still only sees PS/2 movement packets.
//
// The 3486/3487 firmware keeps the pointer's position in counts from the top
// left of the screen: 6 counts a column and 9 a row, clamped at the first
// count of the last column and of the last row of the main window (so the
// status row is out of reach) [observed: 3487 mono, 54g0010.bin, 80x24 with a
// status row; docs/bringup-3486.md]. Other screen sizes are assumed to work
// the same way [hypothesis].
//
// The follower keeps an estimate of that position. It does not know it at
// first, after the host's pointer has left the screen, when the screen size
// changes or after a relative movement: it then homes the pointer (a movement
// past the top left clamp, so the position is 0,0 whatever it was) before it
// moves on. Homing on every return to the screen corrects drift, e.g. from a
// movement the firmware used only to wake the screen.
#pragma once

namespace em34xx {

struct ScreenCells {
    int cols = 0;
    int rows = 0;         // main window: the pointer's range
    int total_rows = 0;   // rows in the raster, the status row included
    bool operator==(const ScreenCells& o) const {
        return cols == o.cols && rows == o.rows && total_rows == o.total_rows;
    }
    bool operator!=(const ScreenCells& o) const { return !(*this == o); }
};

class PointerFollower {
public:
    static constexpr int kCountsPerCol = 6;   // [observed]
    static constexpr int kCountsPerRow = 9;   // [observed]

    struct Step {
        bool home = false;          // first jump(home_dx, home_dy)
        int home_dx = 0, home_dy = 0;
        int dx = 0, dy = 0;         // then this movement (dy positive down)
    };

    // The host's pointer is at fx, fy: fractions [0, 1) of the raster's width
    // and height. False when the screen size is not known.
    bool follow(double fx, double fy, const ScreenCells& screen, Step& out);
    // The terminal's pointer may have moved without the follower (or the
    // host's pointer left the screen): home it next time.
    void lost() { known_ = false; }

    // The counts that put the pointer on col, row (for tests).
    static int count_x(double col);
    static int count_y(double row);

private:
    bool known_ = false;
    int x_ = 0, y_ = 0;   // the estimate, counts
    ScreenCells homed_{};
};

} // namespace em34xx
