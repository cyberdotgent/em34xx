// SPDX-License-Identifier: GPL-3.0-or-later
// The Universal Exit Language and PJL lines around PCL jobs.
#include "pcl/printer.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace {

struct Harness {
    pcl::Printer printer;
    std::vector<pcl::Page> pages;
    std::vector<std::string> diagnostics;

    Harness() {
        printer.set_page_handler([this](pcl::Page&& p) { pages.push_back(std::move(p)); });
        printer.set_diagnostic_handler([this](const std::string& m) { diagnostics.push_back(m); });
    }
    void send(const std::string& s) {
        printer.write(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    }
    double x() const { return printer.cursor().x; }
};

}  // namespace

TEST_CASE("pcl pjl: Universal Exit Language resets like ESC E") {
    Harness h;
    h.send("\x1b&l1OA\x1b%-12345X");
    CHECK(h.pages.size() == 1);  // the marked page is printed
    CHECK(h.printer.logical_width() == 2400);
}

TEST_CASE("pcl pjl: PJL lines are consumed, ENTER LANGUAGE=PCL starts PCL") {
    Harness h;
    h.send("\x1b%-12345X@PJL\r\n@PJL JOB NAME=\"x\"\r\n@PJL SET COPIES=2\n"
           "@PJL enter language = pcl\r\n");
    CHECK(h.x() == 0);
    CHECK_FALSE(h.printer.page_pending());
    CHECK(h.diagnostics.size() == 2);  // JOB and SET are ignored
    h.send("AB\x1b%-12345X");
    CHECK(h.pages.size() == 1);
    CHECK_FALSE(h.printer.page_pending());
}

TEST_CASE("pcl pjl: anything but @PJL after a UEL is PCL") {
    Harness h;
    h.send("\x1b%-12345X@PA");
    CHECK(h.x() == 90);  // "@PA" printed
    h.send("\x1b%-12345X@PJL\n\x1b&a2C");
    CHECK(h.x() == 60);
    h.send("\x1b%-12345X@pjl");  // the prefix is upper case
    CHECK(h.x() == 120);
}

TEST_CASE("pcl pjl: another language is skipped to the next UEL") {
    Harness h;
    h.send("\x1b%-12345X@PJL ENTER LANGUAGE=POSTSCRIPT\n%!PS\n/x 1 def\x1b" "E showpage\n");
    CHECK_FALSE(h.printer.page_pending());
    CHECK(h.diagnostics.size() == 1);
    h.send("\x1b%-12345XA");
    CHECK(h.x() == 30);
}
