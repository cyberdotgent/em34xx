// SPDX-License-Identifier: GPL-3.0-or-later
// The output tray: jobs stored per folder, cut from the printer port's
// bytes, replayed into pages, and shown as list rows.
#include "pcl/font.hpp"
#include "tray/host_fonts.hpp"
#include "tray/job_recorder.hpp"
#include "tray/output_tray.hpp"
#include "tray/paper.hpp"
#include "tray/tray_render.hpp"
#include "tray/tray_view.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>

using namespace em34xx;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    TempDir() {
        std::random_device rd;
        path = fs::temp_directory_path() / ("em34xx-tray-" + std::to_string(rd()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string str() const { return path.string(); }
};

std::vector<uint8_t> bytes(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

TrayJobData job(const std::string& text, int64_t created) {
    TrayJobData d;
    d.data = bytes(text);
    d.created = created;
    d.title = text.substr(0, 5);
    d.pages = 1;
    d.source = "Session 2";
    return d;
}

// The 3477's on-line setup (docs/pcl.md, "The 3477's initialisation"):
// Proprinter commands, a one-line form; prints nothing.
const std::string k3477Init("\x1b[T\x05\x00\x00\x00\x03\x52\x00"
                            "\x1b\x41\x12\x1b\x32"
                            "\x1b[@\x03\x00\x00\x00\x01"
                            "\x1b\x57\x01"
                            "\x12\x0f"
                            "\x1b\x49\x01"
                            "\x1b\x43\x01"
                            "\x1b\x36",
                            36);

int black(const pcl::Page& p) {
    int n = 0;
    for (uint8_t v : p.pixels) n += v == 0;
    return n;
}

} // namespace

TEST_CASE("tray: jobs are stored, listed newest first, and survive a reopen") {
    TempDir dir;
    std::string a, b, error;
    {
        OutputTray tray(dir.str());
        REQUIRE(tray.open(error));
        CHECK(tray.jobs().empty());
        const uint64_t g = tray.generation();
        TrayJobData first = job("FIRST JOB\f", 1764580000);
        first.setup = bytes("\x1b" "E");
        REQUIRE(tray.add(first, a, error));
        REQUIRE(tray.add(job("SECOND JOB\f", 1764580000), b, error));   // same second
        CHECK(a != b);
        CHECK(tray.generation() != g);
        CHECK(tray.unread_count() == 2);
    }
    OutputTray tray(dir.str());
    REQUIRE(tray.open(error));
    const auto jobs = tray.jobs();
    REQUIRE(jobs.size() == 2);
    CHECK(jobs[0].id == b);   // newest first
    CHECK(jobs[1].id == a);
    CHECK(jobs[1].bytes == 10);
    CHECK(jobs[1].setup_bytes == 2);
    CHECK(jobs[1].source == "Session 2");
    CHECK(jobs[1].pages == 1);
    std::vector<uint8_t> out;
    uint64_t setup = 0;
    REQUIRE(tray.read_output(a, out, setup, error));
    CHECK(setup == 2);
    CHECK(std::string(out.begin(), out.end()) == "\x1b" "EFIRST JOB\f");
    REQUIRE(tray.read_job_bytes(a, out, error));
    CHECK(std::string(out.begin(), out.end()) == "FIRST JOB\f");
}

TEST_CASE("tray: read and unread, delete several, clear") {
    TempDir dir;
    OutputTray tray(dir.str());
    std::string error, a, b, c;
    REQUIRE(tray.open(error));
    REQUIRE(tray.add(job("A\f", 1764580001), a, error));
    REQUIRE(tray.add(job("B\f", 1764580002), b, error));
    REQUIRE(tray.add(job("C\f", 1764580003), c, error));
    REQUIRE(tray.set_unread({a, c, "nonsense"}, false, error));
    CHECK(tray.unread_count() == 1);
    {
        OutputTray again(dir.str());   // stored, not only in memory
        REQUIRE(again.open(error));
        CHECK(again.unread_count() == 1);
    }
    REQUIRE(tray.remove({a, b}, error));
    REQUIRE(tray.jobs().size() == 1);
    CHECK(tray.jobs()[0].id == c);
    CHECK_FALSE(fs::exists(dir.path / a));
    REQUIRE(tray.clear(error));
    CHECK(tray.jobs().empty());
}

TEST_CASE("tray: an unsaved session's jobs move to the profile it is saved as") {
    TempDir dir;
    OutputTray unsaved((dir.path / "unsaved").string()), work((dir.path / "work").string());
    std::string error, a, b, c;
    REQUIRE(unsaved.open(error));
    REQUIRE(work.open(error));
    REQUIRE(unsaved.add(job("A\f", 1764580001), a, error));
    REQUIRE(unsaved.add(job("B\f", 1764580002), b, error));
    REQUIRE(work.add(job("C\f", 1764580001), c, error));   // same id as A
    REQUIRE(unsaved.move_all_to(work, error));
    CHECK(unsaved.jobs().empty());
    REQUIRE(work.jobs().size() == 3);
    OutputTray again((dir.path / "work").string());
    REQUIRE(again.open(error));
    CHECK(again.jobs().size() == 3);
}

TEST_CASE("tray: a folder without job.toml or with a broken one is skipped, not deleted") {
    TempDir dir;
    fs::create_directories(dir.path / "half-written");
    fs::create_directories(dir.path / "broken");
    std::ofstream(dir.path / "broken" / "job.toml") << "this is = = not toml";
    OutputTray tray(dir.str());
    std::string error;
    REQUIRE(tray.open(error));
    CHECK(tray.jobs().empty());
    CHECK(fs::exists(dir.path / "broken"));
}

TEST_CASE("tray: profiles and unsaved sessions have their own folders") {
    const fs::path root = "/u";
    CHECK(fs::path(output_tray_dir("/u", "Work")) == root / "output" / "profiles" / "Work");
    CHECK(fs::path(output_tray_dir("/u", "")) == root / "output" / "unsaved");
}

TEST_CASE("tray: replaying a job gives its pages; the setup prints nothing") {
    const std::string setup = "SETUP TEXT\f";   // would be a page of its own
    const std::string job = "HELLO\f";
    std::vector<uint8_t> all = bytes(setup + job);
    const auto pages = render_job(all, setup.size(), nullptr);
    REQUIRE(pages.size() == 1);
    CHECK(black(pages[0]) > 0);
    // Without a form feed the page still comes out.
    CHECK(render_job(bytes("NO FORM FEED"), 0, nullptr).size() == 1);
    CHECK(render_job(bytes(""), 0, nullptr).empty());
}

TEST_CASE("tray: a page scaled for a preview keeps its aspect and its ink") {
    pcl::Page p;
    p.width = 2550;
    p.height = 3300;
    p.pixels.assign(size_t(p.width) * p.height, 255);
    for (int y = 0; y < 300; ++y)
        for (int x = 0; x < 300; ++x) p.pixels[size_t(y) * p.width + x] = 0;   // a black square inch
    const GreyImage img = scale_page(p, 255, 1000);
    CHECK(img.width == 255);
    CHECK(img.height == 330);
    CHECK(img.pixels[0] == 0);                           // inside the square
    CHECK(img.pixels[size_t(100) * img.width + 100] == 255);
    const GreyImage same = scale_page(p, 10000, 10000);  // never scaled up
    CHECK(same.width == 2550);
}

// Where the first ink of a page is: the top-left corner of its bounding box.
static void first_ink(const pcl::Page& p, int& x0, int& y0) {
    x0 = p.width;
    y0 = p.height;
    for (int y = 0; y < p.height; ++y)
        for (int x = 0; x < p.width; ++x)
            if (p.at(x, y) == 0) {
                x0 = std::min(x0, x);
                y0 = std::min(y0, y);
            }
}

TEST_CASE("tray: a page is turned upright for the screen and the print dialog") {
    // Text at the top left of the logical page, in each orientation: once
    // upright, landscape pages are wider than tall and the text is at the
    // top left again.
    for (int o = 0; o < 4; ++o) {
        const std::string job = "\x1b&l" + std::to_string(o) + "OHELLO\f";
        auto pages = render_job(bytes(job), 0, nullptr);
        REQUIRE(pages.size() == 1);
        CHECK(pages[0].orientation == o);
        CHECK(pages[0].width < pages[0].height);       // the sheet as it leaves the printer
        const pcl::Page up = upright(pages[0]);
        CHECK(up.orientation == 0);
        CHECK(is_landscape(up) == (o == 1 || o == 3));
        CHECK(black(up) == black(pages[0]));
        int x0, y0;
        first_ink(up, x0, y0);
        INFO("orientation " << o);
        CHECK(x0 < up.width / 4);
        CHECK(y0 < up.height / 4);
    }
}

// The colour of (x, y) in sheet dots of a full-size paper image.
static std::array<int, 3> at(const RgbImage& img, int x, int y) {
    const uint8_t* p = &img.rgb[(size_t(y) * img.width + x) * 3];
    return {p[0], p[1], p[2]};
}

TEST_CASE("tray paper: styles by name") {
    for (PaperStyle s : {PaperStyle::Plain, PaperStyle::GreenBar, PaperStyle::BlueBar}) {
        PaperStyle back = PaperStyle::Plain;
        CHECK(parse_paper_style(paper_style_name(s), back));
        CHECK(back == s);
    }
    PaperStyle x;
    CHECK_FALSE(parse_paper_style("pink", x));
}

TEST_CASE("tray paper: a fanfold page gets its form under the toner; a cut sheet stays white") {
    auto pages = render_job(bytes("\x1b" "6" "HELLO\f"), 0, nullptr);   // Proprinter: fanfold
    REQUIRE(pages.size() == 1);
    const pcl::Page& page = pages[0];
    REQUIRE(page.fanfold);
    const RgbImage green = page_on_paper(page, PaperStyle::GreenBar, 1, nullptr, 1 << 20, 1 << 20);
    REQUIRE(green.width == page.width);
    CHECK(at(green, 2000, 370) == std::array<int, 3>{219, 240, 219});   // first band: lines 1-3
    CHECK(at(green, 2000, 520) == std::array<int, 3>{255, 255, 255});   // lines 4-6: white
    CHECK(at(green, 2000, 297) == std::array<int, 3>{99, 182, 99});     // the frame's top rule
    CHECK(at(green, 83, 524) == std::array<int, 3>{230, 230, 230});     // a tractor hole
    CHECK(at(green, 4379, 524) == std::array<int, 3>{230, 230, 230});
    const RgbImage blue = page_on_paper(page, PaperStyle::BlueBar, 1, nullptr, 1 << 20, 1 << 20);
    CHECK(at(blue, 2000, 370) == std::array<int, 3>{214, 239, 255});
    const RgbImage plain = page_on_paper(page, PaperStyle::Plain, 1, nullptr, 1 << 20, 1 << 20);
    CHECK(at(plain, 2000, 370) == std::array<int, 3>{255, 255, 255});   // no bands
    CHECK(at(plain, 83, 524) == std::array<int, 3>{230, 230, 230});     // the holes are there
    // The toner stays black on the bands.
    int black_on_paper = 0;
    for (int y = 0; y < page.height; ++y)
        for (int x = 0; x < page.width; ++x)
            if (page.at(x, y) == 0) {
                CHECK(at(green, x, y) == std::array<int, 3>{0, 0, 0});
                ++black_on_paper;
            }
    CHECK(black_on_paper > 0);

    auto letter = render_job(bytes("HELLO\f"), 0, nullptr);   // PCL text: a Letter sheet
    REQUIRE(letter.size() == 1);
    CHECK_FALSE(letter[0].fanfold);
    const RgbImage cut = page_on_paper(letter[0], PaperStyle::GreenBar, 1, nullptr, 1 << 20, 1 << 20);
    CHECK(at(cut, 1200, 370) == std::array<int, 3>{255, 255, 255});
}

TEST_CASE("tray paper: scaled down, the form is still drawn") {
    auto pages = render_job(bytes("\x1b" "6" "HELLO\f"), 0, nullptr);
    REQUIRE(pages.size() == 1);
    const RgbImage small = page_on_paper(pages[0], PaperStyle::GreenBar, 3, nullptr, 446, 1000);
    CHECK(small.width == 446);
    CHECK(small.height == 330);
    CHECK(at(small, 200, 37) == std::array<int, 3>{219, 240, 219});
}

TEST_CASE("tray: titles come from the job's text, not its printer commands") {
    const std::string pcl = "\x1b" "E\x1b&l0O\x1b(s0p10h12v0s0b3T\r\n\x1b&a5C  5769SS1   V4R4M0    Display Library\r\n";
    CHECK(job_title(reinterpret_cast<const uint8_t*>(pcl.data()), pcl.size()) == "5769SS1 V4R4M0 Display Library");
    const char line[] = "\x1b[F\x03\x00\x03\x01\x01" "System Values   Page 1\r\r\r\f";
    const std::string pro = k3477Init + std::string(line, sizeof line - 1);
    CHECK(job_title(reinterpret_cast<const uint8_t*>(pro.data()), pro.size()) == "System Values Page 1");
    CHECK(job_title(reinterpret_cast<const uint8_t*>("\x1b" "E 12 \f"), 6).empty());
    const char moved[] = "\x1b" "d\x00\x00\x1b" "dd\x02System Values\r";   // ESC d n1 n2, n1 = 'd'
    CHECK(job_title(reinterpret_cast<const uint8_t*>(moved), sizeof moved - 1) == "System Values");
}

TEST_CASE("tray: list rows and the status note") {
    TrayJob j;
    j.id = "x";
    j.pages = 3;
    j.bytes = 2048;
    j.created = 1764580000;
    const auto rows = tray_rows({j});
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].pages == "3 pages");
    CHECK(rows[0].size == "2.0 KB");
    CHECK(rows[0].title == "(no text)");
    CHECK(rows[0].when.size() == 16);
    CHECK(tray_status_text(0).empty());
    CHECK(tray_status_text(1) == "1 new printout");
    CHECK(tray_status_text(4) == "4 new printouts");
}

TEST_CASE("tray recorder: the controller's job ends cut the stream; setup goes in front of each job") {
    TempDir dir;
    auto tray = std::make_shared<OutputTray>(dir.str());
    std::string error;
    REQUIRE(tray->open(error));
    JobRecorder rec;
    rec.set_tray(tray);

    // The terminal goes on line: nINIT, then its setup, which prints nothing.
    rec.printer_reset();
    rec.bytes(reinterpret_cast<const uint8_t*>(k3477Init.data()), k3477Init.size());
    rec.end_of_job("");   // e.g. the idle end: not a job
    rec.drain();
    CHECK(tray->jobs().empty());

    const std::string one = "System Values   Page 1\r\r\r\f";
    rec.bytes(reinterpret_cast<const uint8_t*>(one.data()), one.size());
    rec.end_of_job("Session 2");
    const std::string two = "Second listing\r\r\r\fmore\r\r\r\f";
    rec.bytes(reinterpret_cast<const uint8_t*>(two.data()), two.size());
    rec.end_of_job("Session 2");
    rec.drain();
    const auto jobs = tray->jobs();
    REQUIRE(jobs.size() == 2);
    CHECK(jobs[1].title == "System Values Page 1");
    CHECK(jobs[1].setup_bytes == k3477Init.size());
    CHECK(jobs[1].bytes == one.size());
    CHECK(jobs[1].source == "Session 2");
    CHECK(jobs[0].setup_bytes == k3477Init.size());   // the setup again, not job one
    CHECK(jobs[0].title == "Second listing");
    // The host print dialog's document name.
    CHECK(tray_print_title(*tray, {jobs[0].id}) == "Second listing");
    CHECK(tray_print_title(*tray, {jobs[0].id, jobs[1].id}) == "em34xx printouts");
    CHECK(tray_print_title(*tray, {"no-such-job"}) == "em34xx printout");
    // One-line forms (ESC C 1 in the setup): both lines on one sheet.
    CHECK(jobs[0].pages == 1);

    // nINIT drops the setup.
    rec.printer_reset();
    const std::string three = "After reset\f";
    rec.bytes(reinterpret_cast<const uint8_t*>(three.data()), three.size());
    rec.end_of_job("Session 2");
    rec.drain();
    REQUIRE(tray->jobs().size() == 3);
    CHECK(tray->jobs()[0].setup_bytes == 0);
}

TEST_CASE("tray recorder: setup sent right before the first job is kept for the next") {
    TempDir dir;
    auto tray = std::make_shared<OutputTray>(dir.str());
    std::string error;
    REQUIRE(tray->open(error));
    JobRecorder rec;
    rec.set_tray(tray);
    rec.printer_reset();
    const std::string one = k3477Init + "First listing\r\r\r\f";   // no gap after the setup
    rec.bytes(reinterpret_cast<const uint8_t*>(one.data()), one.size());
    rec.end_of_job("Session 2");
    const std::string two = "Line one\r\r\r\fLine two\r\r\r\f";
    rec.bytes(reinterpret_cast<const uint8_t*>(two.data()), two.size());
    rec.end_of_job("Session 2");
    rec.drain();
    const auto jobs = tray->jobs();
    REQUIRE(jobs.size() == 2);
    CHECK(jobs[1].setup_bytes >= k3477Init.size());
    CHECK(jobs[1].title == "First listing");
    CHECK(jobs[0].setup_bytes == jobs[1].setup_bytes);
    CHECK(jobs[0].pages == 1);   // one-line forms from the setup: one sheet
}

TEST_CASE("tray recorder: without a job end, a quiet port ends the job") {
    TempDir dir;
    auto tray = std::make_shared<OutputTray>(dir.str());
    std::string error;
    REQUIRE(tray->open(error));
    JobRecorder::Options opt;
    opt.idle = std::chrono::milliseconds(50);
    JobRecorder rec(opt);
    rec.set_tray(tray);
    const std::string s = "Local screen print\f";
    rec.bytes(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    for (int i = 0; i < 200 && tray->jobs().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    REQUIRE(tray->jobs().size() == 1);
    CHECK(tray->jobs()[0].source.empty());
}

TEST_CASE("tray recorder: without a tray, jobs are dropped; the destructor stores the job in progress") {
    TempDir dir;
    auto tray = std::make_shared<OutputTray>(dir.str());
    std::string error;
    REQUIRE(tray->open(error));
    {
        JobRecorder rec;
        const std::string lost = "Nobody keeps this\f";
        rec.bytes(reinterpret_cast<const uint8_t*>(lost.data()), lost.size());
        rec.end_of_job("");
        rec.drain();
        rec.set_tray(tray);
        const std::string kept = "Kept at exit\f";
        rec.bytes(reinterpret_cast<const uint8_t*>(kept.data()), kept.size());
    }
    REQUIRE(tray->jobs().size() == 1);
    CHECK(tray->jobs()[0].title == "Kept at exit");
}

TEST_CASE("tray preview: renders on its own thread and can be moved on") {
    TempDir dir;
    auto tray = std::make_shared<OutputTray>(dir.str());
    std::string error, id;
    REQUIRE(tray->open(error));
    REQUIRE(tray->add(job("PAGE ONE\fPAGE TWO\f", 1764580000), id, error));
    TrayPreview preview;
    CHECK(preview.state() == TrayPreview::State::Empty);
    preview.show(tray, id);
    for (int i = 0; i < 500 && preview.state() == TrayPreview::State::Rendering; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    REQUIRE(preview.state() == TrayPreview::State::Ready);
    REQUIRE(preview.pages());
    CHECK(preview.pages()->size() == 2);
    preview.show(tray, "no-such-job");
    for (int i = 0; i < 500 && preview.state() == TrayPreview::State::Rendering; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(preview.state() == TrayPreview::State::Failed);
    CHECK_FALSE(preview.error().empty());
    preview.show(nullptr, "");
    CHECK(preview.state() == TrayPreview::State::Empty);
}

TEST_CASE("tray: the host's stand-ins for the LaserJet III's fonts, per platform") {
    using P = FontPlatform;
    CHECK(std::string(default_host_family(pcl::kCourier, P::Windows)) == "Courier New");
    CHECK(std::string(default_host_family(pcl::kLinePrinter, P::Windows)) == "Lucida Console");
    CHECK(std::string(default_host_family(pcl::kCgTimes, P::MacOS)) == "Times New Roman");
    CHECK(std::string(default_host_family(pcl::kLinePrinter, P::MacOS)) == "Menlo");
    CHECK(std::string(default_host_family(pcl::kUnivers, P::Linux)) == "Liberation Sans");
    CHECK(std::string(default_host_family(pcl::kLinePrinter, P::Linux)) == "DejaVu Sans Mono");
    CHECK(std::string(default_host_family(999, P::Linux)) == "Liberation Mono");   // anything else: Courier
    CHECK(std::string(laserjet_font_name(pcl::kUnivers)) == "Univers");
}
