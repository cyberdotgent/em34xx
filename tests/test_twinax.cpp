// SPDX-License-Identifier: GPL-3.0-or-later
#include "config/config.hpp"
#include "host/remote/remote_host.hpp"
#include "host/twinax/twinax_link.hpp"
#include "telnet/socket.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include <doctest/doctest.h>

using namespace em34xx;

TEST_CASE("twinax frame encoding round-trips") {
    for (unsigned addr = 0; addr < 8; ++addr) {
        for (unsigned d = 0; d < 256; ++d) {
            TwinaxFrame f{uint8_t(d), uint8_t(addr)};
            const uint16_t w = f.encode();
            CHECK((w & 0x8000) != 0);          // sync bit
            CHECK((w & 0x0007) == 0);          // fill
            unsigned ones = 0;
            for (uint16_t x = w; x; x &= uint16_t(x - 1)) ++ones;
            CHECK(ones % 2 == 0);              // even parity
            TwinaxFrame g;
            bool parity_ok = false;
            REQUIRE(TwinaxFrame::decode(w, g, parity_ok));
            CHECK(parity_ok);
            CHECK(g.data == f.data);
            CHECK(g.address == f.address);
        }
    }
}

TEST_CASE("data byte is sent least significant bit first") {
    TwinaxFrame f{0x01, 0};
    CHECK((f.encode() & 0x4000) != 0);   // data bit 0 follows the sync bit
    TwinaxFrame g{0x80, 0};
    CHECK((g.encode() & 0x0080) != 0);   // data bit 7 is the last data cell
}

TEST_CASE("station address is sent least significant bit first") {
    // IBM 5250 Product Attachment Information: the address follows the data
    // in the same LSB-first order, so address bit 0 is frame bit 6.
    CHECK((TwinaxFrame{0x00, 1}.encode() & 0x0070) == 0x0040);
    CHECK((TwinaxFrame{0x00, 4}.encode() & 0x0070) == 0x0010);
    CHECK((TwinaxFrame{0x00, 6}.encode() & 0x0070) == 0x0030);
}

TEST_CASE("parity errors and missing sync are reported") {
    TwinaxFrame f{0x5A, 3};
    TwinaxFrame g;
    bool parity_ok = true;
    REQUIRE(TwinaxFrame::decode(uint16_t(f.encode() ^ 0x0008), g, parity_ok));
    CHECK_FALSE(parity_ok);
    CHECK_FALSE(TwinaxFrame::decode(0x0000, g, parity_ok));
}

TEST_CASE("script host queues and records") {
    ScriptTwinaxHost h;
    TwinaxMessage out;
    CHECK_FALSE(h.to_station(out));
    h.queue({{0x01, 0}, {0x00, 7}});
    REQUIRE(h.to_station(out));
    CHECK(out.size() == 2);
    CHECK(out[1].end_of_message());
    h.from_station({{0x42, 0}});
    auto rx = h.take_received();
    REQUIRE(rx.size() == 1);
    CHECK(rx[0][0].data == 0x42);
    CHECK(format_twinax_message(rx[0]) == "42/0");
}

TEST_CASE("tn5250 host requires configuration") {
    TwinaxConfig tw;
    tw.host = TwinaxHostKind::Tn5250;
    TelnetConfig tn;
    std::string err;
    CHECK(make_twinax_host(tw, tn, err) == nullptr);
    tn.host = "ibmi.example";
    auto h = make_twinax_host(tw, tn, err);
    REQUIRE(h != nullptr);
    CHECK(std::string(h->kind()) == "tn5250");
    tw.station_address = 7;
    CHECK(make_twinax_host(tw, tn, err) == nullptr);
}

TEST_CASE("message station and host events") {
    CHECK(twinax_message_station({{0x10, 3}}) == 3);
    CHECK(twinax_message_station({{0x13, 1}, {0x00, 7}}) == 1);
    CHECK(twinax_message_station({}) == 7);
    ScriptTwinaxHost h;
    h.advance(1000);
    h.no_response();
    CHECK(h.describe().find("1 without response") != std::string::npos);
}

TEST_CASE("station list from the command line") {
    const char* argv[] = {"em34xx", "--station", "0:display", "--station", "1:printer:PRT01", "--station", "3"};
    AppConfig cfg;
    std::string err;
    REQUIRE(parse_command_line(7, const_cast<char**>(argv), cfg, err));
    const auto st = cfg.twinax.effective_stations();
    REQUIRE(st.size() == 3);
    CHECK(st[0].address == 0);
    CHECK(st[0].type == StationType::Display);
    CHECK(st[1].address == 1);
    CHECK(st[1].type == StationType::Printer);
    CHECK(st[1].device_name == "PRT01");
    CHECK(st[2].type == StationType::Display);
    CHECK(cfg.twinax.validate(4).empty());
    CHECK_FALSE(cfg.twinax.validate(2).empty());   // a 3477 has two sessions
    CHECK(cfg.twinax.validate(4, 1).empty());
    CHECK(cfg.twinax.validate(4, 0).find("no printer") != std::string::npos);   // a 3486

    // A 3477: display + printer on its two sessions.
    TwinaxConfig dp;
    dp.stations = {StationConfig{0, StationType::Display, "", ""}, StationConfig{1, StationType::Printer, "PRT01", ""}};
    CHECK(dp.validate(2, 1).empty());
    dp.stations[0].type = StationType::Printer;
    CHECK(dp.validate(2, 1).find("at most 1") != std::string::npos);

    const char* bad[] = {"em34xx", "--station", "7:display"};
    AppConfig b;
    CHECK_FALSE(parse_command_line(3, const_cast<char**>(bad), b, err));
    const char* badtype[] = {"em34xx", "--station", "2:plotter"};
    CHECK_FALSE(parse_command_line(3, const_cast<char**>(badtype), b, err));
}

TEST_CASE("legacy station address and duplicate addresses") {
    const char* argv[] = {"em34xx", "--station-address", "5"};
    AppConfig cfg;
    std::string err;
    REQUIRE(parse_command_line(3, const_cast<char**>(argv), cfg, err));
    const auto st = cfg.twinax.effective_stations();
    REQUIRE(st.size() == 1);
    CHECK(st[0].address == 5);
    CHECK(st[0].type == StationType::Display);
    CHECK(cfg.twinax.validate(1).empty());

    TwinaxConfig dup;
    dup.stations = {StationConfig{1, StationType::Display, "", ""}, StationConfig{1, StationType::Printer, "", ""}};
    CHECK(dup.validate(4).find("twice") != std::string::npos);
}

TEST_CASE("station list from TOML") {
    const auto path = std::filesystem::temp_directory_path() / "em34xx_test_stations.toml";
    {
        std::ofstream f(path);
        f << "[twinax]\nhost = \"script\"\n"
             "[[twinax.station]]\naddress = 0\ntype = \"display\"\ntn5250_device_name = \"DSP01\"\n"
             "[[twinax.station]]\naddress = 4\ntype = \"printer\"\nprofile = \"IBM-3812-1\"\n";
    }
    AppConfig cfg;
    std::string err;
    REQUIRE(load_config_file(path.string(), cfg, err));
    REQUIRE(cfg.twinax.stations.size() == 2);
    CHECK(cfg.twinax.stations[0].device_name == "DSP01");
    CHECK(cfg.twinax.stations[1].address == 4);
    CHECK(cfg.twinax.stations[1].type == StationType::Printer);
    CHECK(cfg.twinax.stations[1].profile == "IBM-3812-1");

    // Round trip through --dump-config, and the command line replaces the list.
    const std::string toml = config_to_toml(cfg);
    CHECK(toml.find("[[twinax.station]]") != std::string::npos);
    const std::string arg = "--config=" + path.string();
    const char* argv[] = {"em34xx", arg.c_str(), "--station", "2"};
    AppConfig c2;
    REQUIRE(parse_command_line(4, const_cast<char**>(argv), c2, err));
    REQUIRE(c2.twinax.stations.size() == 1);
    CHECK(c2.twinax.stations[0].address == 2);
    std::remove(path.string().c_str());
}

TEST_CASE("--twinax-remote and twinax.remote") {
    const char* argv[] = {"em34xx", "--twinax-remote", "ctl.example:9720"};
    AppConfig cfg;
    std::string err;
    REQUIRE(parse_command_line(3, const_cast<char**>(argv), cfg, err));
    CHECK(cfg.twinax.host == TwinaxHostKind::Remote);
    CHECK(cfg.twinax.remote_host == "ctl.example");
    CHECK(cfg.twinax.remote_port == 9720);
    CHECK(config_to_toml(cfg).find("ctl.example:9720") != std::string::npos);

    for (const char* bad : {"ctl.example", ":9720", "ctl.example:0", "ctl.example:65536", "ctl.example:x"}) {
        const char* b[] = {"em34xx", "--twinax-remote", bad};
        AppConfig c;
        CHECK_FALSE(parse_command_line(3, const_cast<char**>(b), c, err));
    }

    const auto path = std::filesystem::temp_directory_path() / "em34xx_test_remote.toml";
    {
        std::ofstream f(path);
        f << "[twinax]\nremote = \"[::1]:9720\"\n";
    }
    AppConfig file;
    REQUIRE(load_config_file(path.string(), file, err));
    CHECK(file.twinax.host == TwinaxHostKind::Remote);
    CHECK(file.twinax.remote_host == "[::1]");
    std::remove(path.string().c_str());

    TwinaxConfig none;
    none.host = TwinaxHostKind::Remote;
    CHECK(make_remote_twinax_host(none, err) == nullptr);
}

TEST_CASE("remote twinax host speaks TWX1") {
    telnet::TcpSocket listener;
    uint16_t port = 0;
    std::string err;
    for (uint16_t p = 47391; p < 47411 && !port; ++p)
        if (listener.listen(p, true, err)) port = p;
    REQUIRE(port != 0);

    TwinaxConfig cfg;
    cfg.host = TwinaxHostKind::Remote;
    cfg.remote_host = "127.0.0.1";
    cfg.remote_port = port;
    auto host = make_remote_twinax_host(cfg, err);
    REQUIRE(host);

    TwinaxMessage msg;
    CHECK_FALSE(host->to_station(msg));   // connects and greets; nothing to send yet
    telnet::TcpSocket ctl = listener.accept(2000);
    REQUIRE(ctl.valid());

    auto recv_exact = [&](uint8_t* buf, size_t n) {
        size_t got = 0;
        for (int tries = 0; got < n && tries < 200; ++tries) {
            const int r = ctl.recv(buf + got, n - got, 10);
            REQUIRE(r >= 0);
            got += size_t(r);
        }
        REQUIRE(got == n);
    };
    uint8_t greeting[5];
    recv_exact(greeting, 5);
    CHECK(std::memcmp(greeting, "TWX1\n", 5) == 0);

    // A poll to station 0 with ACK, in one 'M' record after the greeting.
    const uint8_t out[] = {'T', 'W', 'X', '1', '\n', 'M', 0, 1, 0, 0x30};
    REQUIRE(ctl.send_all(out, sizeof out));
    bool got = false;
    for (int tries = 0; tries < 200 && !got; ++tries) got = host->to_station(msg);
    REQUIRE(got);
    REQUIRE(msg.size() == 1);
    CHECK(msg[0].address == 0);
    CHECK(msg[0].data == 0x30);
    CHECK_FALSE(host->to_station(msg));   // strictly alternating: no second message before the answer

    host->from_station({TwinaxFrame{0x00, 0}, TwinaxFrame{0x00, 7}});
    uint8_t rec[7];
    recv_exact(rec, 7);
    const uint8_t want[] = {'R', 0, 2, 0, 0x00, 7, 0x00};
    CHECK(std::memcmp(rec, want, 7) == 0);

    // No answer: an empty 'R'.
    const uint8_t poll[] = {'M', 0, 1, 1, 0x10};
    REQUIRE(ctl.send_all(poll, sizeof poll));
    got = false;
    for (int tries = 0; tries < 200 && !got; ++tries) got = host->to_station(msg);
    REQUIRE(got);
    CHECK(msg[0].address == 1);
    host->no_response();
    recv_exact(rec, 3);
    const uint8_t empty[] = {'R', 0, 0};
    CHECK(std::memcmp(rec, empty, 3) == 0);
    CHECK(host->describe().find("2 message(s), 1 response(s)") != std::string::npos);
}
