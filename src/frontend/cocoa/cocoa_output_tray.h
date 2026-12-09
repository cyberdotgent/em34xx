// SPDX-License-Identifier: GPL-3.0-or-later
// em34xx.app's View > Output Tray: the jobs the printer on the terminal's
// port printed (docs/output-tray.md), a preview, printing through the
// macOS print panel (Save as PDF included), Save Raw, read/unread, delete
// and clear. A thin window over src/tray, which the other front ends share
// (em34xx-qt's is the reference: src/frontend/qt/qt_output_tray.cpp).
// Objective-C++ (ARC).
//
// Written without a Mac: compiled by CI, not yet run or validated on a Mac
// (docs/frontend-cocoa.md, "Output tray").
#pragma once

#import <Cocoa/Cocoa.h>

#include <functional>
#include <string>

namespace em34xx {
class Application;
struct ProfilePrinter;
}

// The Output Tray window of one terminal (each terminal window has its own
// Application, so its own tray). It follows Application::output_tray(): a
// profile switch shows the new profile's tray. Closing the window keeps the
// controller; showTray opens it again.
@interface EMOutputTrayController : NSWindowController <NSWindowDelegate>
// `app` must stay valid until -detach.
- (instancetype)initWithApp:(em34xx::Application*)app;
// Show the window and bring it to the front.
- (void)showTray;
// Where a printout's printer settings come from: the current profile's
// session that printed it (Profile::printer_for). Without one, the defaults.
- (void)setPrinterLookup:(std::function<em34xx::ProfilePrinter(const std::string& source)>)lookup;
// The printer settings changed: show the printout again with them.
- (void)refreshLook;
// The terminal is ending: stop polling, forget the Application and close
// the window.
- (void)detach;
// View > Output Tray with this window in front: bring it forward.
- (void)showOutputTray:(id)sender;
@end
