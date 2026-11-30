// SPDX-License-Identifier: GPL-3.0-or-later
#include "pcl/parser.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace {

// Records what the parser delivers as a readable string:
// text as itself, commands as "<&lP=66>" and payloads as "[bytes]".
struct Recorder : pcl::Parser::Sink {
    std::string out;
    int diagnostics = 0;

    void text(uint8_t byte) override { out += static_cast<char>(byte); }
    void command(const pcl::Command& c) override {
        out += '<';
        if (c.parameterised)
            out += c.parameterised;
        if (c.group)
            out += c.group;
        out += c.letter;
        if (c.parameterised) {
            out += '=';
            if (c.sign && c.value >= 0)
                out += '+';
            out += std::to_string(c.value).substr(0, std::to_string(c.value).find('.') + 3);
        }
        if (c.data_size)
            out += "[" + std::string(reinterpret_cast<const char*>(c.data), c.data_size) + "]";
        out += '>';
    }
    void diagnostic(const std::string&) override { ++diagnostics; }
};

std::string parse(const std::string& input) {
    Recorder r;
    pcl::Parser p(r);
    for (unsigned char b : input)
        p.write(b);
    return r.out;
}

}  // namespace

TEST_CASE("pcl parser: text and two-character sequences") {
    CHECK(parse("AB\r\n") == "AB\r\n");
    CHECK(parse("\x1b" "E" "x\x1b" "9") == "<E>x<9>");
    CHECK(parse("\x1b=") == "<=>");
}

TEST_CASE("pcl parser: combined parameterised sequences") {
    CHECK(parse("\x1b&l66p2A") == "<&lP=66.00><&lA=2.00>");
    CHECK(parse("\x1b(s1p12v0s3b4101T") ==
          "<(sP=1.00><(sV=12.00><(sS=0.00><(sB=3.00><(sT=4101.00>");
    CHECK(parse("\x1b(8U\x1b(10U") == "<(U=8.00><(U=10.00>");
    CHECK(parse("\x1b&a+120h-0.5V") == "<&aH=+120.00><&aV=-0.50>");
    CHECK(parse("\x1b%-12345X") == "<%X=-12345.00>");
    CHECK(parse("\x1b&lO") == "<&lO=0.00>");  // empty value field is 0
}

TEST_CASE("pcl parser: data payloads, also mid-combination") {
    CHECK(parse("\x1b*b3W\x1b" "AZ" "x") == "<*bW=3.00[\x1b" "AZ]>x");
    CHECK(parse("\x1b*b2m2wAB1y0W") == "<*bM=2.00><*bW=2.00[AB]><*bY=1.00><*bW=0.00>");
    CHECK(parse("\x1b&p2XE\x1b") == "<&pX=2.00[E\x1b]>");
    // Font header download: skipped as a payload, not interpreted.
    CHECK(parse("\x1b)s4W\x1b" "E\r\nZ") == "<)sW=4.00[\x1b" "E\r\n]>Z");
}

TEST_CASE("pcl parser: in_sequence covers the escape and its payload") {
    Recorder r;
    pcl::Parser p(r);
    const std::string stream = "H\x1b*b2W\x01\x02" "E";
    std::string seen;
    for (unsigned char b : stream) {
        p.write(b);
        seen += p.in_sequence() ? '1' : '0';
    }
    CHECK(seen == "011111100");
    CHECK(r.out == "H<*bW=2.00[\x01\x02]>E");
}

TEST_CASE("pcl parser: malformed sequences are abandoned and the byte reprocessed") {
    Recorder r;
    pcl::Parser p(r);
    for (unsigned char b : std::string("\x1b&l1\rX"))
        p.write(b);
    CHECK(r.out == "\rX");
    CHECK(r.diagnostics == 1);
    r.out.clear();
    for (unsigned char b : std::string("\x1b&l\x1b" "E"))  // ESC inside a sequence starts a new one
        p.write(b);
    CHECK(r.out == "<E>");
}

TEST_CASE("pcl parser: display functions and HP-GL/2 modes") {
    Recorder r;
    pcl::Parser p(r);
    p.set_mode(pcl::Parser::Mode::DisplayFunctions);
    for (unsigned char b : std::string("a\x1b&\x1bZ"))
        p.write(b);
    CHECK(r.out == "a\x1b&\x1bZ");
    p.write('b');
    CHECK(r.out == "a\x1b&\x1bZb");
    CHECK(p.mode() == pcl::Parser::Mode::Pcl);

    r.out.clear();
    p.set_mode(pcl::Parser::Mode::HpGl2);
    for (unsigned char b : std::string("IN;PD100,100;\x1b%0A"))
        p.write(b);
    CHECK(r.out == "<%A=0.00>");
}
