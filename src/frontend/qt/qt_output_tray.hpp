// SPDX-License-Identifier: GPL-3.0-or-later
// em34xx-qt's View > Output Tray: the jobs the printer on the terminal's
// port printed (docs/output-tray.md), a preview, printing through the
// system's print dialog, read/unread, delete and clear. A thin window over
// src/tray, which the other front ends share.
#pragma once

#include <functional>
#include <string>

class QWidget;

namespace em34xx {

class Application;
struct ProfilePrinter;

namespace qt {

// Show the Output Tray window (one per main window; raised when open). It
// follows Application::output_tray(), so a profile switch shows the new
// profile's tray. `printer_for` gives a printout's printer settings by its
// source session (Profile::printer_for of the current profile).
void show_output_tray(QWidget* owner, Application& app,
                      std::function<ProfilePrinter(const std::string& source)> printer_for);
// The printer settings changed: an open tray shows its printout again.
void refresh_output_tray();

} // namespace qt
} // namespace em34xx
