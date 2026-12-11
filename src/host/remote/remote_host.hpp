// SPDX-License-Identifier: GPL-3.0-or-later
// A controller somewhere else: the terminal's Twinax line carried over TCP,
// one message at a time, to a program that plays the workstation controller
// at the cable (a simulated controller card, for instance). No 5250
// data stream is interpreted here; frames go through as they are.
//
// Protocol "TWX1" (docs/twinax-link.md). The controller listens, the
// terminal connects. Both send the 5-byte greeting "TWX1\n". Then, strictly
// alternating:
//   controller -> terminal  'M' count(2, big-endian) count x (address, data)
//   terminal -> controller  'R' count(2, big-endian) count x (address, data)
// An 'R' with count 0 says that no station answered within the turnaround
// time (also sent for messages that take no answer, as the line contract in
// machine/twinax_port.hpp has it).
#pragma once

#include "host/host_config.hpp"
#include "machine/twinax_port.hpp"

#include <memory>
#include <string>

namespace em34xx {

std::unique_ptr<TwinaxHost> make_remote_twinax_host(const TwinaxConfig& twinax, std::string& error);

// Make TwinaxHostKind::Remote available to make_twinax_host() (the host
// library itself does not link the sockets).
void register_remote_twinax_host();

} // namespace em34xx
