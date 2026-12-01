// SPDX-License-Identifier: GPL-3.0-or-later
// em34xx-qt's View > Output Tray: the jobs the printer on the terminal's
// port printed (docs/output-tray.md), a preview, printing through the
// system's print dialog, read/unread, delete and clear. A thin window over
// src/tray, which the other front ends share.
#pragma once

class QWidget;

namespace em34xx {

class Application;

namespace qt {

// Show the Output Tray window (one per main window; raised when open). It
// follows Application::output_tray(), so a profile switch shows the new
// profile's tray.
void show_output_tray(QWidget* owner, Application& app);

} // namespace qt
} // namespace em34xx
