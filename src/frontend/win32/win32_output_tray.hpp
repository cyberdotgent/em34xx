// SPDX-License-Identifier: GPL-3.0-or-later
// em34xxw's Output Tray window (View > Output Tray; docs/output-tray.md,
// docs/frontend-win32.md): the printer's jobs in the open profile's tray,
// a preview of the selected one, print, save raw, read / unread, delete.
// Modeless, one per process, beside the terminal; it follows
// Application::output_tray() as the profile changes.
#pragma once

#include "frontend/win32/win32_util.hpp"

namespace em34xx {

class Application;

namespace win32 {

// Open the window (or raise it when it is open). `owner`: the main window.
void show_output_tray(HINSTANCE instance, HWND owner, Application& app);

// For the message loop: the window's keyboard navigation (IsDialogMessage).
// True when the message was handled.
bool output_tray_message(MSG& msg);

} // namespace win32
} // namespace em34xx
