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

TEST_CASE("FR 15-8, 15-17: a keyboard lock the host sets during an operator error survives Reset") {
    Host h;
    h.write(unlocked_field_screen());
    CHECK(h.e.key_function(Key::FieldMinus) == KeyResult::Error);   // alpha field: operator error
    REQUIRE(h.e.indicators().error == ErrorState::PreHelp);
    h.write({0x04, 0x11, 0x20, 0x00});                               // WTD, CC0 001: lock
    CHECK(h.out.empty());
    CHECK(h.e.key_function(Key::Reset) == KeyResult::Accepted);
    CHECK(h.e.indicators().error == ErrorState::None);
    CHECK(h.e.indicators().keyboard_locked);                         // the host's lock stands
}

TEST_CASE("FR 15-8: host text written to the error row during an error shows after Reset") {
    Host h;
    h.write(unlocked_field_screen());
    h.e.key_function(Key::FieldMinus);
    REQUIRE(h.e.indicators().error == ErrorState::PreHelp);
    const uint8_t code_digit = h.e.cell(23, 1).ch;
    h.write(cat({{0x04, 0x11, 0x00, 0x00, 0x11, 0x18, 0x0A}, eb("HOST")}));   // row 24 col 10
    CHECK(h.e.cell(23, 1).ch == code_digit);    // the error still shows
    CHECK(h.row(23).find("HOST") == std::string::npos);
    h.e.key_function(Key::Reset);
    CHECK(h.row(23) == "         HOST");
}

TEST_CASE("FR 15-8: an SOH does not move the error row while an error shows") {
    Host h;
    h.write(unlocked_field_screen());
    h.e.key_function(Key::FieldMinus);
    REQUIRE(h.e.error_row() == 23);
    // A new SOH selecting row 10 as the error row (and keeping the keyboard
    // as it is: CC0 0, CC1 0).
    h.write({0x04, 0x11, 0x00, 0x00, 0x01, 0x04, 0x00, 0x00, 0x00, 0x0A});
    CHECK(h.e.error_row() == 23);
    CHECK(h.e.cell(23, 0).ch == 0x21);          // the error is still on row 24
    h.e.key_function(Key::Reset);
    CHECK(h.row(23).empty());                   // row 24 restored, not row 10
    CHECK(h.e.error_row() == 9);                // from now on the SOH's row
}

TEST_CASE("FR 15-10 note 3: an unlock deferred by an error moves the cursor on Reset") {
    Host h;
    h.write(unlocked_field_screen());
    h.type("AB");
    h.e.key_function(Key::FieldMinus);
    REQUIRE(h.e.indicators().error == ErrorState::PreHelp);
    h.write({0x04, 0x11, 0x20, 0x08, 0x13, 0x05, 0x05});   // lock, IC 5,5, unlock (deferred)
    CHECK(h.e.indicators().error == ErrorState::PreHelp);
    h.e.key_function(Key::Reset);
    CHECK_FALSE(h.e.indicators().keyboard_locked);
    CHECK(h.e.cursor_row() == 4);
    CHECK(h.e.cursor_col() == 4);
}
