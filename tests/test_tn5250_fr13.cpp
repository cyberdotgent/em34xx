// SPDX-License-Identifier: GPL-3.0-or-later
// The engine's negative responses against the 5494 Functions Reference
// (SC30-3533-04) chapter 13, Table 13-26 (the 5250 data stream sense codes,
// FR 13-30 to 13-34), and the chapter 15 conditions that raise them: one
// case per point where an audit found the engine differing, and one for
// each code no other test pinned.
#include "tn5250_test_util.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace tn5250_test;

namespace {

uint32_t sense_of(const Record& r) {
    REQUIRE((r.flags & kFlagErr) != 0);
    REQUIRE(r.data.size() == 4);
    return (uint32_t(r.data[0]) << 24) | (uint32_t(r.data[1]) << 16) | (uint32_t(r.data[2]) << 8) | r.data[3];
}

// Clear Unit, then a WTD of these orders, unlocking the keyboard.
Bytes wtd(const Bytes& orders) {
    return cat({{0x04, 0x40, 0x04, 0x11, 0x00, 0x08}, orders});
}

// SF at row 2, column c (the attribute position), length 5.
Bytes sf(uint8_t c, uint16_t ffw, std::initializer_list<uint16_t> fcws = {}, uint16_t len = 5) {
    Bytes b{0x11, 0x02, c, 0x1D, uint8_t(ffw >> 8), uint8_t(ffw)};
    for (uint16_t w : fcws) {
        b.push_back(uint8_t(w >> 8));
        b.push_back(uint8_t(w));
    }
    b.insert(b.end(), {0x24, uint8_t(len >> 8), uint8_t(len)});
    return b;
}

} // namespace

TEST_CASE("FR 13-32 10050111: a WDSF is refused, as no GUI construct is claimed") {
    // Class 00, which no table lists, and Create Window (D9 51), which a
    // 5494 with GUI support would draw (FR 15-34, Table 15-11).
    for (uint8_t cls : {uint8_t(0x00), uint8_t(0xD9)}) {
        CAPTURE(int(cls));
        Host h;
        h.write(wtd(cat({{0x11, 0x01, 0x01}, eb("A"), {0x15, 0x00, 0x06, cls, 0x51, 0x00, 0x00}})));
        REQUIRE(h.out.size() == 1);
        CHECK(sense_of(h.take()) == kSenseSfClassType);
        CHECK(h.e.cell(0, 0).ch == 0xC1);                  // what came before it stays
        CHECK(h.e.indicators().keyboard_locked);           // its CC1 is not applied (FR 15-8)
    }
    Host a;                                                 // nothing after it is done
    a.write(wtd(cat({{0x15, 0x00, 0x04, 0xD9, 0x51}, {0x11, 0x01, 0x01}, eb("B")})));
    REQUIRE(a.out.size() == 1);
    CHECK(sense_of(a.take()) == kSenseSfClassType);
    CHECK(a.e.cell(0, 0).ch == 0x00);
    Host s;                                                 // the length is checked first
    s.write(wtd({0x15, 0x00, 0x03, 0xD9}));
    REQUIRE(s.out.size() == 1);
    CHECK(sense_of(s.take()) == kSenseSfLength);
}

TEST_CASE("FR 15-133: a QUERY is answered only when its whole WSF is valid") {
    Host h;
    // QUERY, then a WTD: the WSF runs to the end of the record, so 04 11 is
    // read as a length that overruns it.
    h.write({0x04, 0xF3, 0x00, 0x05, 0xD9, 0x70, 0x00, 0x04, 0x11, 0x00, 0x08});
    REQUIRE(h.out.size() == 1);
    CHECK(sense_of(h.take()) == kSensePrematureEnd);
    // QUERY, then a structured field that is not claimed.
    h.write({0x04, 0xF3, 0x00, 0x05, 0xD9, 0x70, 0x00, 0x00, 0x04, 0xD9, 0x72});
    REQUIRE(h.out.size() == 1);
    CHECK(sense_of(h.take()) == kSenseSfClassType);
    h.write({0x04, 0xF3, 0x00, 0x05, 0xD9, 0x70, 0x00});
    REQUIRE(h.out.size() == 1);
    CHECK(h.take().data == h.e.query_reply());
}

TEST_CASE("FR 15-17/18, 15-21: an SF that modifies a field ignores its FCWs and length") {
    Host h;
    h.write(wtd(sf(0x01, 0x4000)));
    REQUIRE(h.e.fields().size() == 1);
    // Same address: a length past the end of the screen, and more FCWs than
    // a new field may carry.
    Bytes many{0x11, 0x02, 0x01, 0x1D, 0x41, 0x00};
    for (int k = 0; k < 40; ++k) many.insert(many.end(), {0x84, 0x00});
    many.insert(many.end(), {0x22, 0xFF, 0xFF});
    h.write(cat({{0x04, 0x11, 0x00, 0x00}, many}));
    CHECK(h.out.empty());
    REQUIRE(h.e.fields().size() == 1);
    CHECK(h.e.fields()[0].ffw == 0x4100);
    CHECK(h.e.fields()[0].attr == 0x22);
    CHECK(h.e.fields()[0].length == 5);
    CHECK(h.e.fields()[0].fcws.empty());

    // The new FFW is still checked against the kept length (FR 15-20).
    Host one;
    one.write(wtd(sf(0x01, 0x4000, {}, 1)));
    one.write({0x04, 0x11, 0x00, 0x00, 0x11, 0x02, 0x01, 0x1D, 0x47, 0x00, 0x24, 0x00, 0x05});
    REQUIRE(one.out.size() == 1);
    CHECK(sense_of(one.take()) == kSenseFieldLength);

    // A new field is still checked.
    Host n;
    n.write(wtd(cat({many})));
    REQUIRE(n.out.size() == 1);
    CHECK(sense_of(n.take()) == kSenseFormatOverflow);
}

TEST_CASE("FR 15-25 10050135: continued entry field segments that are not valid") {
    auto refused = [](const Bytes& orders) {
        Host h;
        h.write(wtd(orders));
        return h.out.size() == 1 && sense_of(h.out.front()) == kSenseContinuedEntry;
    };
    CHECK(refused(sf(0x01, 0x4000, {0x8600})));            // segment bits B'00'
    // A first segment that is signed numeric, right adjust, mandatory
    // fill, self-check, MSR, selector light pen or I/O attention.
    CHECK(refused(sf(0x01, 0x4700, {0x8601})));
    CHECK(refused(sf(0x01, 0x4005, {0x8601})));
    CHECK(refused(sf(0x01, 0x4007, {0x8601})));
    for (uint16_t w : std::initializer_list<uint16_t>{0xB1A0, 0x8101, 0x8102, 0x8103, 0x8106}) {
        CAPTURE(w);
        CHECK(refused(sf(0x01, 0x4000, {0x8601, w})));
    }
    // Resequencing on the screen, before or after the continued field.
    CHECK(refused(cat({sf(0x01, 0x4000, {0x8002}), sf(0x0A, 0x4000, {0x8601})})));
    CHECK(refused(cat({sf(0x01, 0x4000, {0x8601}), sf(0x0A, 0x4000, {0x8603}), sf(0x14, 0x4000, {0x8001})})));

    // Any segment on a resequenced screen: SOH resequencing, or an 80nn FCW.
    const Bytes soh_reseq{0x01, 0x07, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00};
    CHECK(refused(cat({soh_reseq, sf(0x01, 0x4000, {0x8602})})));
    CHECK(refused(cat({sf(0x01, 0x4000, {0x8602}), sf(0x0A, 0x4000, {0x8001})})));
    // Only the first type-86 FCW counts: word wrap first, continued entry
    // ignored; continued entry first, word wrap ignored.
    {
        Host w;
        w.write(wtd(cat({sf(0x01, 0x4000, {0x8680, 0x8601}), sf(0x0A, 0x4000, {0x8001})})));
        CHECK(w.out.empty());
    }
    {
        Host w;                                             // so a signed numeric field is fine
        w.write(wtd(sf(0x01, 0x4700, {0x8680, 0x8601})));
        CHECK(w.out.empty());
    }
    CHECK(refused(cat({sf(0x01, 0x4000, {0x8601, 0x8680}), sf(0x0A, 0x4000, {0x8001})})));
    // The segment is bits 6-7 alone: 8605 is a first segment, 8681 word wrap.
    CHECK(refused(sf(0x01, 0x4700, {0x8605})));
    {
        Host w;
        w.write(wtd(sf(0x01, 0x4700, {0x8681})));
        CHECK(w.out.empty());
    }
    // An SF that modifies a first segment is checked with its new FFW.
    {
        Host m;
        m.write(wtd(sf(0x01, 0x4000, {0x8601})));
        REQUIRE(m.out.empty());
        m.write({0x04, 0x11, 0x00, 0x00, 0x11, 0x02, 0x01, 0x1D, 0x47, 0x00, 0x24, 0x00, 0x05});
        REQUIRE(m.out.size() == 1);
        CHECK(sense_of(m.take()) == kSenseContinuedEntry);
        CHECK(m.e.fields()[0].ffw == 0x4000);
        m.write({0x04, 0x11, 0x00, 0x00, 0x11, 0x02, 0x01, 0x1D, 0x41, 0x00, 0x24, 0x00, 0x05});
        CHECK(m.out.empty());
        CHECK(m.e.fields()[0].ffw == 0x4100);
    }

    // Valid: first and last segments, a middle one, word wrap (8680), and
    // a later segment that carries what the first may not.
    Host ok;
    ok.write(wtd(cat({sf(0x01, 0x4000, {0x8601}), sf(0x0A, 0x4000, {0x8603}),
                      sf(0x14, 0x4700, {0x8602}), sf(0x1E, 0x4000, {0x8680})})));
    CHECK(ok.out.empty());
    CHECK(ok.e.fields().size() == 4);
}

TEST_CASE("FR 13-33/34: codes no other test pins") {
    SUBCASE("10050128: a field that extends past the end of the display") {
        Host h;
        h.write(wtd({0x11, 0x18, 0x46, 0x1D, 0x40, 0x00, 0x24, 0x00, 0x14}));   // 24,70 + 20
        REQUIRE(h.out.size() == 1);
        CHECK(sense_of(h.take()) == kSenseFieldPastEnd);
    }
    SUBCASE("10050130: a field attribute that is not valid") {
        Host h;
        h.write(wtd({0x11, 0x02, 0x01, 0x1D, 0x40, 0x00, 0x10, 0x00, 0x05}));
        REQUIRE(h.out.size() == 1);
        CHECK(sense_of(h.take()) == kSenseFieldAttr);
    }
    SUBCASE("10050132: WRITE ERROR CODE TO WINDOW columns that are not valid (FR 15-104)") {
        for (Bytes cols : {Bytes{0x00, 0x05}, Bytes{0x05, 0x05}, Bytes{0x05, 0x51}}) {
            CAPTURE(int(cols[0]));
            Host h;
            h.write(signon_stream());
            h.write(cat({{0x04, 0x22}, cols, eb("X")}));
            REQUIRE(h.out.size() == 1);
            CHECK(sense_of(h.take()) == kSenseWecwRowCol);
        }
    }
    SUBCASE("10050142: X'FF' written to the screen") {
        Host h;
        h.write(wtd({0x11, 0x01, 0x01, 0xC1, 0xFF}));
        REQUIRE(h.out.size() == 1);
        CHECK(sense_of(h.take()) == kSenseWriteFF);
        CHECK(h.e.cell(0, 0).ch == 0xC1);
    }
}

namespace {

Bytes hex(const char* s) {
    Bytes b;
    for (; s[0] && s[1]; s += 2) b.push_back(uint8_t(std::stoi(std::string(s, 2), nullptr, 16)));
    return b;
}

} // namespace

TEST_CASE("OS/400 V4R5 to a 5251-11: re-sent SFs and its fallback for CNTFLD are accepted") {
    // Records seen from the host, without their GDS headers: a display file
    // with two fields, written again with PUTOVR/OVRATR and DSPATR(RI/PC/HI)
    // on, then off; then a format with SNGCHCFLD, MLTCHCFLD and CNTFLD(20).
    Host h;
    h.write(hex("04400411002801070000001800000411011d20c6d9f1f340c6d4e3c12011030120d5c1d4c57a20"
                "11030d1d402024000a0000000000000000000011040120d8e3e87a2011040d1d4300240005f0f0"
                "f0f0f011170120c6f37ec5a789a32004520000"));
    REQUIRE(h.e.fields().size() == 2);
    // The second and third writes send SF orders to both fields again.
    h.write(hex("0411002811030d1d402025000a11040d1d430026000513040e04520000"));
    CHECK(h.out.empty());
    REQUIRE(h.e.fields().size() == 2);
    CHECK(h.e.fields()[0].start == 2 * 80 + 13);
    CHECK(h.e.fields()[0].attr == 0x25);
    CHECK(h.e.fields()[0].length == 10);
    CHECK(h.e.fields()[1].attr == 0x26);
    h.write(hex("0411002811030d1d402024000a11040d1d430024000504520000"));
    CHECK(h.out.empty());
    CHECK(h.e.fields()[0].attr == 0x24);
    CHECK(h.e.fields()[1].attr == 0x24);

    // No WDSF and no 86xx: the choices are characters and one-position
    // fields, and each CNTFLD row is a field with FCW 8100, which Table
    // 15-8 does not list (FR 15-20).
    h.write(hex("0440041100280107000000180000041103011d430024000111030320f14b40d9858440402011040320"
                "f24b40c7998585952011050320f34b40c293a48540201108011d40002400011109011d40002400"
                "01110a011d400024000111080320c381a3402011090320c496874020110a0320c689a28820110e"
                "011d40208100240014110f011d4020810024001411011d20c6d9f1f340c6d4e3e220110d0120c3"
                "d5e3c6d3c440f4f040899540f2f060a6898485409996a6a27a20110e0124020e1500110f012402"
                "0f150011170120c6f37ec5a789a32004520000"));
    CHECK(h.out.empty());
    REQUIRE(h.e.fields().size() == 6);
    for (int i : {4, 5}) {
        CAPTURE(i);
        CHECK(h.e.fields()[i].length == 20);
        CHECK(h.e.fields()[i].fcws == std::vector<uint16_t>{0x8100});
    }
    CHECK(h.e.fields()[4].start == 13 * 80 + 1);
    CHECK(h.e.fields()[5].start == 14 * 80 + 1);
}
