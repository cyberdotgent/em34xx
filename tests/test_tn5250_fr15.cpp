// SPDX-License-Identifier: GPL-3.0-or-later
// The engine against the 5494 Functions Reference (SC30-3533-04) chapter
// 15, one case per point where an audit found the engine differing from it.
// Page numbers are the manual's.
#include "tn5250_test_util.hpp"

#include <doctest/doctest.h>

using namespace tn5250_test;

namespace {

uint32_t sense_of(const Record& r) {
    REQUIRE(r.data.size() == 4);
    return (uint32_t(r.data[0]) << 24) | (uint32_t(r.data[1]) << 16) | (uint32_t(r.data[2]) << 8) | r.data[3];
}

// Clear Unit, then a WTD with an SOH and one input field of 5 at row 2
// column 2 (1-based), FFW 4000 (alpha shift), and CC1 08: the keyboard is
// unlocked and no read is outstanding.
Bytes unlocked_field_screen(uint16_t ffw = 0x4000) {
    return {0x04, 0x40,
            0x04, 0x11, 0x00, 0x08,
            0x01, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x11, 0x02, 0x01, 0x1D, uint8_t(ffw >> 8), uint8_t(ffw), 0x20, 0x00, 0x05};
}

} // namespace

TEST_CASE("FR 15-105/106: a read's control characters act after the held AID is answered") {
    Host h;
    h.write(unlocked_field_screen());
    REQUIRE(h.out.empty());
    REQUIRE_FALSE(h.e.read_pending());
    h.type("ABC");
    CHECK(h.e.key_aid(Aid::Enter) == KeyResult::Accepted);   // held: no read yet
    CHECK(h.out.empty());
    // Read MDT with CC0 = reset MDT of non-bypass fields and null them
    // (110) and CC1 = alarm.
    h.write({0x04, 0x52, 0xC0, 0x04});
    REQUIRE(h.out.size() == 1);
    // The reply still carries the field as the operator typed it.
    CHECK(h.take().data == cat({{0x02, 0x05, 0xF1}, {0x11, 0x02, 0x02}, eb("ABC")}));
    // Then CC0 nulled the field and reset its MDT, and CC1 sounded the alarm.
    CHECK(h.e.cell(1, 1).ch == 0x00);
    CHECK_FALSE(h.e.fields()[0].mdt());
    CHECK(h.e.take_alarms() == 1);
}
