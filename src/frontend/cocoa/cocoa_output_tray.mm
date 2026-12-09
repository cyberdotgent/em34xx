// SPDX-License-Identifier: GPL-3.0-or-later
#import "frontend/cocoa/cocoa_output_tray.h"
#include "frontend/cocoa/cocoa_printer_fonts.h"
#include "app/printer_look.hpp"
#include "tray/paper.hpp"

#import "frontend/cocoa/cocoa_util.h"

#include "app/application.hpp"
#include "pcl/page.hpp"
#include "tray/output_tray.hpp"
#include "tray/tray_render.hpp"
#include "tray/tray_view.hpp"
#include "util/strings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace em34xx;
using namespace em34xx::cocoa;

namespace {

constexpr CGFloat kPageMargin = 12;   // around the page in the preview, points

NSString* const kColWhen = @"when";
NSString* const kColTitle = @"title";
NSString* const kColPages = @"pages";
NSString* const kColSource = @"source";

// A page for printing: 1 bit a pixel, the leftmost pixel in the high bit,
// rows padded to whole bytes, 1 = paper. The printer only writes toner or
// paper (pcl/page.hpp), so nothing is lost, and a long job held for the
// print panel takes an eighth of the memory of its 8-bit pages.
struct PrintPage {
    int width = 0;
    int height = 0;
    int dpi = 300;
    std::vector<uint8_t> bits;
    bool fanfold = false;   // printed on listing paper (tray/paper.hpp)
    PaperStyle paper = PaperStyle::Plain;
    int number = 0;         // in its printout, from 1
};

size_t packed_row_bytes(int width) { return (size_t(width) + 7) / 8; }

PrintPage pack_page(const pcl::Page& page) {
    PrintPage out;
    if (page.width <= 0 || page.height <= 0 || page.pixels.size() < size_t(page.width) * size_t(page.height))
        return out;
    out.width = page.width;
    out.height = page.height;
    out.dpi = page.dpi > 0 ? page.dpi : 300;
    out.fanfold = page.fanfold;
    const size_t row = packed_row_bytes(page.width);
    out.bits.assign(row * size_t(page.height), 0);
    for (int y = 0; y < page.height; ++y) {
        const uint8_t* src = page.pixels.data() + size_t(y) * size_t(page.width);
        uint8_t* dst = out.bits.data() + size_t(y) * row;
        for (int x = 0; x < page.width; ++x)
            if (src[x] >= 128) dst[x >> 3] = uint8_t(dst[x >> 3] | (0x80u >> (x & 7)));
    }
    return out;
}

// A grey CGImage of `bytes` (copied): `bits` 8 (rows of `width` bytes,
// 255 = paper) or 1 (PrintPage's packing). Null when empty. The caller
// releases it.
CGImageRef grey_image(const uint8_t* bytes, int width, int height, size_t bits) {
    if (width <= 0 || height <= 0 || !bytes) return nullptr;
    const size_t row = bits == 1 ? packed_row_bytes(width) : size_t(width);
    CFDataRef data = CFDataCreate(nullptr, bytes, CFIndex(row * size_t(height)));
    if (!data) return nullptr;
    CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
    CGColorSpaceRef grey = CGColorSpaceCreateWithName(kCGColorSpaceGenericGrayGamma2_2);
    CGImageRef img = CGImageCreate(size_t(width), size_t(height), bits, bits, row, grey,
                                   CGBitmapInfo(kCGImageAlphaNone), provider, nullptr, bits == 1,
                                   kCGRenderingIntentDefault);
    CGColorSpaceRelease(grey);
    CGDataProviderRelease(provider);
    CFRelease(data);
    return img;
}

// A colour CGImage of an RgbImage (copied). Null when empty. The caller
// releases it.
CGImageRef rgb_image(const RgbImage& rgb) {
    if (rgb.width <= 0 || rgb.height <= 0) return nullptr;
    CFDataRef data = CFDataCreate(nullptr, rgb.rgb.data(), CFIndex(rgb.rgb.size()));
    if (!data) return nullptr;
    CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGImageRef img = CGImageCreate(size_t(rgb.width), size_t(rgb.height), 8, 24, size_t(rgb.width) * 3, space,
                                   CGBitmapInfo(kCGImageAlphaNone), provider, nullptr, true,
                                   kCGRenderingIntentDefault);
    CGColorSpaceRelease(space);
    CGDataProviderRelease(provider);
    CFRelease(data);
    return img;
}

// A fanfold page on its paper at full size, from its packed toner.
RgbImage print_page_on_paper(const PrintPage& p, pcl::FontProvider* fonts) {
    GreyImage g;
    g.width = p.width;
    g.height = p.height;
    g.pixels.resize(size_t(p.width) * size_t(p.height));
    const size_t row = packed_row_bytes(p.width);
    for (int y = 0; y < p.height; ++y) {
        const uint8_t* src = p.bits.data() + size_t(y) * row;
        uint8_t* dst = g.pixels.data() + size_t(y) * size_t(p.width);
        for (int x = 0; x < p.width; ++x) dst[x] = (src[x >> 3] & (0x80u >> (x & 7))) ? 255 : 0;
    }
    pcl::Page sheet;
    sheet.width = p.width;
    sheet.height = p.height;
    sheet.fanfold = true;
    return page_on_paper(g, sheet, p.paper, p.number, fonts);
}

// Draw `img` into `r` of a flipped view (y down): CGContextDrawImage draws
// with y up, so the context is turned over for it.
void draw_image(CGContextRef ctx, CGImageRef img, NSRect r, bool smooth) {
    CGContextSaveGState(ctx);
    CGContextSetInterpolationQuality(ctx, smooth ? kCGInterpolationHigh : kCGInterpolationNone);
    CGContextTranslateCTM(ctx, r.origin.x, r.origin.y + r.size.height);
    CGContextScaleCTM(ctx, 1, -1);
    CGContextDrawImage(ctx, CGRectMake(0, 0, r.size.width, r.size.height), img);
    CGContextRestoreGState(ctx);
}

std::string utf8_name(const std::filesystem::path& p) {
#if defined(__cpp_char8_t)
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
#else
    return p.u8string();
#endif
}

// Whose tray a folder is (output_tray_dir()): the profile's name, or the
// unsaved session's.
std::string tray_owner(const std::string& dir) {
    const std::filesystem::path p = std::filesystem::u8path(dir);
    const std::string leaf = utf8_name(p.filename());
    if (utf8_name(p.parent_path().filename()) == "profiles") return leaf;
    if (leaf == "unsaved") return "Unsaved Session";
    return leaf;
}

} // namespace

// ===========================================================================
// The job list: Delete and Backspace delete the selected printouts

@interface EMTrayTable : NSTableView
@property(weak) id deleteTarget;   // gets deleteSelected:
@end

@implementation EMTrayTable
- (void)keyDown:(NSEvent*)e {
    NSString* c = e.charactersIgnoringModifiers;
    if (c.length == 1 && self.numberOfSelectedRows > 0) {
        const unichar k = [c characterAtIndex:0];
        if (k == NSDeleteCharacter || k == NSBackspaceCharacter || k == NSDeleteFunctionKey) {
            [NSApp sendAction:@selector(deleteSelected:) to:self.deleteTarget from:self];
            return;
        }
    }
    [super keyDown:e];
}
@end

// ===========================================================================
// The preview: one page, drawn 1:1 in device pixels, centred, from the top

@interface EMTrayPageView : NSView
// Takes its own reference; null: nothing shown.
- (void)setImage:(CGImageRef)image pointSize:(NSSize)size;
- (NSSize)imageSize;
@end

@implementation EMTrayPageView {
    CGImageRef _image;
    NSSize _size;
}
- (BOOL)isFlipped {
    return YES;
}
- (void)dealloc {
    if (_image) CGImageRelease(_image);
}
- (void)setImage:(CGImageRef)image pointSize:(NSSize)size {
    if (image) CGImageRetain(image);
    if (_image) CGImageRelease(_image);
    _image = image;
    _size = image ? size : NSZeroSize;
    self.needsDisplay = YES;
}
- (NSSize)imageSize {
    return _size;
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    guarded([&] {
        if (!_image) return;
        const NSRect b = self.bounds;
        const NSRect r = NSMakeRect(std::floor((b.size.width - _size.width) / 2), kPageMargin, _size.width,
                                    _size.height);
        [NSColor.separatorColor set];
        NSFrameRectWithWidth(NSInsetRect(r, -1, -1), 1);
        draw_image(NSGraphicsContext.currentContext.CGContext, _image, r, false);
    });
}
@end

// ===========================================================================
// Printing: one printed sheet per page, each 300 dpi page fitted into the
// paper's imageable area (aspect kept, from its top-left corner), as
// em34xx-qt does. The print panel brings Save as PDF and the preview.

@interface EMTrayPrintView : NSView
// `fonts` letters the listing paper; it must outlive the view.
- (instancetype)initWithPages:(std::vector<PrintPage>)pages fonts:(pcl::FontProvider*)fonts;
@end

@implementation EMTrayPrintView {
    std::vector<PrintPage> _pages;
    pcl::FontProvider* _fonts;
    NSSize _paper;      // points
    NSRect _imageable;  // in paper coordinates (y up), points
}

- (instancetype)initWithPages:(std::vector<PrintPage>)pages fonts:(pcl::FontProvider*)fonts {
    if ((self = [super initWithFrame:NSMakeRect(0, 0, 612, 792)])) {
        _pages = std::move(pages);
        _fonts = fonts;
        _paper = NSMakeSize(612, 792);   // until the operation names the paper
        _imageable = NSMakeRect(0, 0, 612, 792);
    }
    return self;
}

- (BOOL)isFlipped {
    return YES;
}

// Called again when the paper or orientation changes in the print panel.
- (BOOL)knowsPageRange:(NSRangePointer)range {
    NSPrintInfo* info = NSPrintOperation.currentOperation.printInfo;
    if (info) {
        const NSSize paper = info.paperSize;
        if (paper.width > 1 && paper.height > 1) {
            _paper = paper;
            const NSRect sheet = NSMakeRect(0, 0, paper.width, paper.height);
            const NSRect im = NSIntersectionRect(info.imageablePageBounds, sheet);
            _imageable = im.size.width > 1 && im.size.height > 1 ? im : sheet;
        }
    }
    const size_t n = std::max<size_t>(1, _pages.size());
    [self setFrameSize:NSMakeSize(_paper.width, _paper.height * CGFloat(n))];
    range->location = 1;
    range->length = _pages.size();
    return YES;
}

- (NSRect)rectForPage:(NSInteger)page {
    return NSMakeRect(0, _paper.height * CGFloat(page - 1), _paper.width, _paper.height);
}

- (void)drawRect:(NSRect)dirty {
    guarded([&] {
        CGContextRef ctx = NSGraphicsContext.currentContext.CGContext;
        for (size_t i = 0; i < _pages.size(); ++i) {
            const NSRect sheet = [self rectForPage:NSInteger(i + 1)];
            if (!NSIntersectsRect(sheet, dirty)) continue;
            const PrintPage& p = _pages[i];
            if (p.width <= 0 || p.height <= 0) continue;
            // The imageable area in this (flipped) view.
            const NSRect area = NSMakeRect(sheet.origin.x + _imageable.origin.x,
                                           sheet.origin.y + (_paper.height - NSMaxY(_imageable)),
                                           _imageable.size.width, _imageable.size.height);
            const CGFloat pw = CGFloat(p.width) * 72.0 / CGFloat(p.dpi);
            const CGFloat ph = CGFloat(p.height) * 72.0 / CGFloat(p.dpi);
            const CGFloat s = std::min(area.size.width / pw, area.size.height / ph);
            // Listing paper in colour; a cut sheet as its toner.
            CGImageRef img = p.fanfold ? rgb_image(print_page_on_paper(p, _fonts))
                                       : grey_image(p.bits.data(), p.width, p.height, 1);
            if (!img) continue;
            draw_image(ctx, img, NSMakeRect(area.origin.x, area.origin.y, pw * s, ph * s), true);
            CGImageRelease(img);
        }
    });
}
@end

// ===========================================================================
// The window

@interface EMOutputTrayController () <NSTableViewDataSource, NSTableViewDelegate, NSSplitViewDelegate>
@end

@implementation EMOutputTrayController {
    Application* _app;
    std::shared_ptr<OutputTray> _tray;
    uint64_t _seen;   // the tray's generation the list shows
    std::unique_ptr<CocoaPrinterFonts> _fonts;   // the host's faces; outlives _preview, which uses them
    std::unique_ptr<TrayPreview> _preview;
    uint64_t _previewSeen;
    int _page;
    std::vector<TrayRow> _rows;
    bool _filling;   // selection changes made by -fill are not the user's
    // What the preview shows now (it is scaled again only when one changes).
    TrayPreview::Pages _shownPages;
    int _shownIndex;
    int _shownWidth;
    std::function<ProfilePrinter(const std::string&)> _printerFor;
    PrinterLook _look;   // of the printout the preview shows

    NSWindow* _win;
    EMTrayTable* _table;
    NSTextField* _pageLabel;
    NSButton* _prev;
    NSButton* _next;
    NSScrollView* _scroll;
    EMTrayPageView* _pageView;
    NSButton* _print;
    NSButton* _save;
    NSButton* _read;
    NSButton* _unread;
    NSButton* _delete;
    NSButton* _clear;
    NSTimer* _timer;
}

- (instancetype)initWithApp:(Application*)app {
    if ((self = [super initWithWindow:nil])) {
        _app = app;
        _seen = 0;
        _previewSeen = 0;
        _page = 0;
        _filling = false;
        _shownIndex = -1;
        _shownWidth = 0;
        // Preview and print draw the printer's fonts with macOS's own
        // (cocoa_printer_fonts.h).
        _fonts = std::make_unique<CocoaPrinterFonts>();
        _preview = std::make_unique<TrayPreview>(_fonts.get());
        [self build];
        self.window = _win;
    }
    return self;
}

// --- building ------------------------------------------------------------------

- (NSTableColumn*)column:(NSString*)ident title:(NSString*)title width:(CGFloat)width stretch:(bool)stretch {
    NSTableColumn* c = [[NSTableColumn alloc] initWithIdentifier:ident];
    c.title = title;
    c.width = width;
    c.minWidth = 40;
    c.resizingMask = stretch ? NSTableColumnUserResizingMask | NSTableColumnAutoresizingMask
                             : NSTableColumnUserResizingMask;
    return c;
}

- (void)build {
    _win = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1000, 640)
                                       styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                 NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                         backing:NSBackingStoreBuffered
                                           defer:YES];
    _win.releasedWhenClosed = NO;
    _win.delegate = self;
    _win.title = @"Output Tray";
    _win.restorable = NO;
    _win.tabbingMode = NSWindowTabbingModeDisallowed;   // not a terminal: never a tab of one
    _win.contentMinSize = NSMakeSize(640, 400);

    // Left: the jobs, newest first.
    _table = [EMTrayTable new];
    _table.deleteTarget = self;
    [_table addTableColumn:[self column:kColWhen title:@"Printed" width:120 stretch:false]];
    [_table addTableColumn:[self column:kColTitle title:@"Title" width:220 stretch:true]];
    [_table addTableColumn:[self column:kColPages title:@"Pages" width:64 stretch:false]];
    [_table addTableColumn:[self column:kColSource title:@"Source" width:80 stretch:false]];
    _table.columnAutoresizingStyle = NSTableViewUniformColumnAutoresizingStyle;
    _table.allowsMultipleSelection = YES;
    _table.allowsEmptySelection = YES;
    _table.usesAlternatingRowBackgroundColors = YES;
    if (@available(macOS 11.0, *)) _table.style = NSTableViewStyleFullWidth;
    _table.dataSource = self;
    _table.delegate = self;
    NSScrollView* list = [NSScrollView new];
    list.documentView = _table;
    list.hasVerticalScroller = YES;
    list.borderType = NSBezelBorder;

    // Right: Previous, "Page x of n", Next over the page.
    _prev = push_button(@"Previous", self, @selector(previousPage:));
    _prev.image = [NSImage imageWithSystemSymbolName:@"chevron.left" accessibilityDescription:nil];
    _prev.imagePosition = NSImageLeading;
    _next = push_button(@"Next", self, @selector(nextPage:));
    _next.image = [NSImage imageWithSystemSymbolName:@"chevron.right" accessibilityDescription:nil];
    _next.imagePosition = NSImageTrailing;
    _pageLabel = label(@"");
    _pageLabel.alignment = NSTextAlignmentCenter;
    _pageLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [_pageLabel setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                         forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView* nav = [NSStackView new];
    nav.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    nav.translatesAutoresizingMaskIntoConstraints = NO;
    nav.spacing = 8;
    [nav addView:_prev inGravity:NSStackViewGravityLeading];
    [nav addView:_pageLabel inGravity:NSStackViewGravityCenter];
    [nav addView:_next inGravity:NSStackViewGravityTrailing];

    _pageView = [EMTrayPageView new];
    _scroll = [NSScrollView new];
    _scroll.translatesAutoresizingMaskIntoConstraints = NO;
    _scroll.documentView = _pageView;
    _scroll.hasVerticalScroller = YES;
    _scroll.hasHorizontalScroller = YES;
    _scroll.autohidesScrollers = YES;
    _scroll.borderType = NSBezelBorder;
    _scroll.drawsBackground = YES;
    _scroll.backgroundColor = NSColor.underPageBackgroundColor;

    NSView* right = [NSView new];
    [right addSubview:nav];
    [right addSubview:_scroll];
    [NSLayoutConstraint activateConstraints:@[
        [nav.topAnchor constraintEqualToAnchor:right.topAnchor],
        [nav.leadingAnchor constraintEqualToAnchor:right.leadingAnchor constant:8],
        [nav.trailingAnchor constraintEqualToAnchor:right.trailingAnchor],
        [_scroll.topAnchor constraintEqualToAnchor:nav.bottomAnchor constant:8],
        [_scroll.leadingAnchor constraintEqualToAnchor:right.leadingAnchor constant:8],
        [_scroll.trailingAnchor constraintEqualToAnchor:right.trailingAnchor],
        [_scroll.bottomAnchor constraintEqualToAnchor:right.bottomAnchor],
    ]];

    // The split view lays out its two panes by their frames.
    NSSplitView* split = [NSSplitView new];
    split.translatesAutoresizingMaskIntoConstraints = NO;
    split.vertical = YES;
    split.dividerStyle = NSSplitViewDividerStyleThin;
    split.delegate = self;
    [split addSubview:list];
    [split addSubview:right];

    _print = push_button(@"Print…", self, @selector(printJobs:));
    _save = push_button(@"Save Raw…", self, @selector(saveRaw:));
    _read = push_button(@"Mark Read", self, @selector(markRead:));
    _unread = push_button(@"Mark Unread", self, @selector(markUnread:));
    _delete = push_button(@"Delete", self, @selector(deleteSelected:));
    _clear = push_button(@"Clear Tray…", self, @selector(clearTray:));
    NSButton* close = push_button(@"Close", self, @selector(closeTray:));
    make_cancel(close);
    NSStackView* buttons = button_row(@[ _print, _save, _read, _unread, _delete, _clear ], @[ close ]);

    NSView* root = [NSView new];
    [root addSubview:split];
    [root addSubview:buttons];
    [NSLayoutConstraint activateConstraints:@[
        [split.topAnchor constraintEqualToAnchor:root.topAnchor constant:16],
        [split.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:16],
        [split.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-16],
        [buttons.topAnchor constraintEqualToAnchor:split.bottomAnchor constant:16],
        [buttons.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:16],
        [buttons.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-16],
        [buttons.bottomAnchor constraintEqualToAnchor:root.bottomAnchor constant:-16],
    ]];
    _win.contentView = root;
    _win.initialFirstResponder = _table;
    [root layoutSubtreeIfNeeded];
    [split setPosition:440 ofDividerAtIndex:0];
    split.autosaveName = @"em34xx.output-tray";   // restores the user's divider, once there is one

    // The last frame (a second terminal's tray window cannot take the
    // autosave name too: it opens centred and is not remembered).
    if (![_win setFrameUsingName:@"em34xx.output-tray"]) [_win center];
    [_win setFrameAutosaveName:@"em34xx.output-tray"];
}

// --- showing and polling --------------------------------------------------------

- (void)showTray {
    guarded([&] {
        if (!_app) return;
        if (!_timer) {
            __weak EMOutputTrayController* weak = self;
            _timer = [NSTimer timerWithTimeInterval:0.25
                                            repeats:YES
                                              block:^(NSTimer*) {
                                                [weak poll];
                                              }];
            [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
        }
        [self poll];
        [self updateButtons];
        [self showPage];
    });
    [_win makeKeyAndOrderFront:nil];
}

- (void)showOutputTray:(id)sender {
    (void)sender;
    [self showTray];
}

- (void)detach {
    [_timer invalidate];
    _timer = nil;
    _app = nullptr;
    _tray.reset();
    _shownPages.reset();
    _preview.reset();   // joins its worker
    _rows.clear();
    _filling = true;
    [_table reloadData];
    _filling = false;
    [_pageView setImage:nullptr pointSize:NSZeroSize];
    [_win close];
}

// The tray the application points at now (a profile switch changes it),
// its list when it changed, and the preview when it has news.
- (void)poll {
    guarded([&] {
        if (!_app || !_preview) return;
        std::shared_ptr<OutputTray> tray = _app->output_tray();
        if (tray != _tray) {
            _tray = tray;
            _seen = 0;
            _preview->show(nullptr, "");
            const std::string dir = _tray ? _tray->dir() : std::string();
            _win.title = _tray ? ns("Output Tray — " + tray_owner(dir)) : @"Output Tray";
            if (@available(macOS 11.0, *)) _win.subtitle = ns(dir);
            // The folder as the title's proxy icon (Command-click shows it).
            _win.representedURL = dir.empty() ? nil : [NSURL fileURLWithPath:ns(dir) isDirectory:YES];
            if (!_tray) [self fill];
        }
        if (_tray && _tray->generation() != _seen) {
            _seen = _tray->generation();
            [self fill];
        }
        if (_preview->generation() != _previewSeen) {
            _previewSeen = _preview->generation();
            _page = 0;
            [self showPage];
            [_pageView scrollPoint:NSZeroPoint];
        }
    });
}

- (std::vector<std::string>)selectedIds {
    std::vector<std::string> ids;
    NSIndexSet* sel = _table.selectedRowIndexes;
    for (NSUInteger i = sel.firstIndex; i != NSNotFound; i = [sel indexGreaterThanIndex:i])
        if (i < _rows.size()) ids.push_back(_rows[i].id);
    return ids;
}

// The list again, keeping the selection by job id.
- (void)fill {
    const std::vector<std::string> keep = [self selectedIds];
    const std::set<std::string> selected(keep.begin(), keep.end());
    _rows = _tray ? tray_rows(_tray->jobs()) : std::vector<TrayRow>();
    NSMutableIndexSet* sel = [NSMutableIndexSet indexSet];
    for (size_t i = 0; i < _rows.size(); ++i)
        if (selected.count(_rows[i].id)) [sel addIndex:i];
    _filling = true;
    [_table reloadData];
    [_table selectRowIndexes:sel byExtendingSelection:NO];
    _filling = false;
    // A job shown that is gone (deleted) is shown no more.
    [self selectionChanged];
}

- (void)setPrinterLookup:(std::function<ProfilePrinter(const std::string&)>)lookup {
    _printerFor = std::move(lookup);
    [self refreshLook];
}

// The printer settings of printout `id`; the defaults without a lookup.
- (PrinterLook)lookFor:(const std::string&)id {
    TrayJob job;
    if (!_printerFor || !_tray || id.empty() || !_tray->find(id, job)) return PrinterLook();
    return printer_look(_printerFor(job.source));
}

- (void)refreshLook {
    guarded([&] {
        if (!_preview || _preview->id().empty()) return;
        const std::string id = _preview->id();
        _look = [self lookFor:id];
        _fonts->set_choice(_look.fonts);
        _shownPages.reset();
        _preview->show(_tray, id);   // rendered again with the fonts
        [self showPage];
    });
}

- (void)selectionChanged {
    if (!_preview) return;
    const std::vector<std::string> ids = [self selectedIds];
    [self updateButtons];
    const std::string id = ids.size() == 1 ? ids[0] : std::string();
    if (id == _preview->id()) {
        [self showPage];   // "N printouts selected"
        return;
    }
    _look = [self lookFor:id];
    _fonts->set_choice(_look.fonts);
    _preview->show(_tray, id);
    _page = 0;
    [self showPage];
    if (!id.empty() && _tray) {
        TrayJob job;
        std::string error;
        if (_tray->find(id, job) && job.unread) _tray->set_unread({id}, false, error);   // read once shown
    }
}

- (void)updateButtons {
    const NSUInteger n = _table.selectedRowIndexes.count;
    _print.enabled = n > 0;
    _save.enabled = n == 1;
    _read.enabled = n > 0;
    _unread.enabled = n > 0;
    _delete.enabled = n > 0;
    _clear.enabled = !_rows.empty();
}

// --- the preview -----------------------------------------------------------------

// The page view: as wide as the visible area (the page centred in it), as
// tall as the page.
- (void)layoutPageView {
    const NSSize visible = _scroll.contentSize;
    const NSSize img = [_pageView imageSize];
    if (img.width <= 0) {
        [_pageView setFrameSize:visible];
        return;
    }
    [_pageView setFrameSize:NSMakeSize(std::max(visible.width, img.width + 2 * kPageMargin),
                                       std::max(visible.height, img.height + 2 * kPageMargin))];
}

- (void)showPage {
    if (!_preview) return;
    const TrayPreview::State state = _preview->state();
    const TrayPreview::Pages pages = _preview->pages();
    const int count = pages ? int(pages->size()) : 0;
    if (_page >= count) _page = count - 1;
    if (_page < 0) _page = 0;
    _prev.enabled = _page > 0;
    _next.enabled = _page + 1 < count;
    std::string text;
    if (state == TrayPreview::State::Rendering) {
        text = "Rendering…";
    } else if (state == TrayPreview::State::Failed) {
        text = "Cannot show this job: " + _preview->error();
    } else if (!count) {
        const size_t n = _table.selectedRowIndexes.count;
        if (n > 1) text = format("%zu printouts selected", n);
    } else {
        text = format("Page %d of %d", _page + 1, count);
    }
    _pageLabel.stringValue = ns(text);
    _pageLabel.toolTip = state == TrayPreview::State::Failed ? ns(text) : nil;
    if (state != TrayPreview::State::Ready || !count) {
        _shownPages.reset();
        _shownIndex = -1;
        [_pageView setImage:nullptr pointSize:NSZeroSize];
        [self layoutPageView];
        return;
    }
    // Scaled to the width of the visible area less a vertical scroller (a
    // page taller than the window gets one and must not then need a
    // horizontal one too), in device pixels: drawn 1:1, sharp on Retina.
    const CGFloat scale = _win.backingScaleFactor > 0 ? _win.backingScaleFactor : 1;
    const CGFloat bar = [NSScroller scrollerWidthForControlSize:NSControlSizeRegular scrollerStyle:_scroll.scrollerStyle];
    const CGFloat points = _scroll.frame.size.width - bar - 4 - 2 * kPageMargin;
    const int width = std::max(100, int(std::floor(points * scale)));
    if (pages == _shownPages && _page == _shownIndex && width == _shownWidth) {
        [self layoutPageView];
        return;
    }
    const pcl::Page& page = (*pages)[size_t(_page)];
    const GreyImage g = scale_page(page, width, 1 << 20);
    // Listing paper under a fanfold page (tray/paper.hpp); a cut sheet grey.
    CGImageRef img = page.fanfold ? rgb_image(page_on_paper(g, page, _look.paper, _page + 1, _fonts.get()))
                                  : grey_image(g.pixels.data(), g.width, g.height, 8);
    [_pageView setImage:img pointSize:NSMakeSize(CGFloat(g.width) / scale, CGFloat(g.height) / scale)];
    if (img) CGImageRelease(img);
    _shownPages = pages;
    _shownIndex = _page;
    _shownWidth = width;
    [self layoutPageView];
}

- (void)turn:(int)by {
    _page += by;
    [self showPage];
    [_pageView scrollPoint:NSZeroPoint];
}

- (void)previousPage:(id)sender {
    (void)sender;
    guarded([&] { [self turn:-1]; });
}

- (void)nextPage:(id)sender {
    (void)sender;
    guarded([&] { [self turn:+1]; });
}

// --- commands ----------------------------------------------------------------------

- (void)mark:(bool)unread {
    if (!_tray) return;
    std::string error;
    if (!_tray->set_unread([self selectedIds], unread, error))
        error_alert(_win, unread ? "Cannot mark the printouts unread" : "Cannot mark the printouts read", error);
    [self poll];
}

- (void)markRead:(id)sender {
    (void)sender;
    guarded([&] { [self mark:false]; });
}

- (void)markUnread:(id)sender {
    (void)sender;
    guarded([&] { [self mark:true]; });
}

- (void)deleteSelected:(id)sender {
    (void)sender;
    guarded([&] {
        const std::vector<std::string> ids = [self selectedIds];
        if (!_tray || ids.empty()) return;
        const std::string q = ids.size() == 1 ? "Delete the selected printout?"
                                              : format("Delete the %zu selected printouts?", ids.size());
        if (!ask(_win, q, "This cannot be undone.", "Delete", "Cancel", NSAlertStyleWarning, true)) return;
        std::string error;
        if (!_tray || !_tray->remove(ids, error)) {
            if (!error.empty()) error_alert(_win, "Cannot delete the printouts", error);
        }
        [self poll];
    });
}

- (void)clearTray:(id)sender {
    (void)sender;
    guarded([&] {
        if (!_tray || _tray->jobs().empty()) return;
        if (!ask(_win, format("Delete all %zu printouts in the tray?", _tray->jobs().size()),
                 "This cannot be undone.", "Delete All", "Cancel", NSAlertStyleWarning, true))
            return;
        std::string error;
        if (!_tray || !_tray->clear(error)) {
            if (!error.empty()) error_alert(_win, "Cannot clear the tray", error);
        }
        [self poll];
    });
}

- (void)closeTray:(id)sender {
    (void)sender;
    [_win performClose:nil];
}

// The job's own bytes (without the printer setup sent before it).
- (void)saveRaw:(id)sender {
    (void)sender;
    guarded([&] {
        const std::vector<std::string> ids = [self selectedIds];
        TrayJob job;
        if (!_tray || ids.size() != 1 || !_tray->find(ids[0], job)) return;
        std::shared_ptr<OutputTray> tray = _tray;   // the tray may change while the panel is up
        NSSavePanel* panel = [NSSavePanel savePanel];
        panel.title = @"Save Raw Printer Output";
        panel.message = @"The bytes the terminal sent to its printer for this printout.";
        panel.nameFieldStringValue = ns(tray_save_name(job));
        panel.canCreateDirectories = YES;
        __block NSModalResponse r = NSModalResponseCancel;
        [panel beginSheetModalForWindow:self->_win
                      completionHandler:^(NSModalResponse resp) {
                        r = resp;
                        [NSApp stopModalWithCode:resp];
                      }];
        [NSApp runModalForWindow:panel];
        if (r != NSModalResponseOK || !panel.URL) return;
        std::vector<uint8_t> bytes;
        std::string error;
        if (!tray->read_job_bytes(job.id, bytes, error)) {
            error_alert(_win, "Cannot read the printout", error);
            return;
        }
        NSData* data = [NSData dataWithBytes:bytes.data() length:bytes.size()];
        NSError* err = nil;
        if (![data writeToURL:panel.URL options:NSDataWritingAtomic error:&err])
            error_alert(_win, "Cannot save the printout", err ? str(err.localizedDescription) : std::string());
    });
}

// The selected jobs, oldest first (the order they were printed in), in one
// print operation: the macOS print panel with its preview, paper size and
// Save as PDF.
- (void)printJobs:(id)sender {
    (void)sender;
    guarded([&] {
        const std::vector<std::string> ids = [self selectedIds];
        if (!_tray || ids.empty()) return;
        std::vector<PrintPage> sheets;
        std::string title;
        bool landscape = false;  // the first page's: the panel starts in it
        for (auto it = ids.rbegin(); it != ids.rend(); ++it) {
            std::vector<pcl::Page> pages;
            std::string error;
            const PrinterLook look = [self lookFor:*it];
            _fonts->set_choice(look.fonts);
            if (!TrayPreview::render(*_tray, *it, _fonts.get(), pages, error)) {
                error_alert(_win, "Cannot print the printout", error);
                return;
            }
            int number = 0;
            for (const pcl::Page& page : pages) {
                if (sheets.empty()) landscape = is_landscape(page);
                sheets.push_back(pack_page(page));
                sheets.back().paper = look.paper;
                sheets.back().number = ++number;
            }
            TrayJob job;
            if (ids.size() == 1 && _tray->find(*it, job)) title = job.title;
        }
        if (sheets.empty()) {
            info_alert(_win, ids.size() == 1 ? "The printout has no pages." : "The printouts have no pages.");
            return;
        }
        // The preview's printout keeps its fonts (it may differ from these).
        _fonts->set_choice(_look.fonts);
        EMTrayPrintView* view = [[EMTrayPrintView alloc] initWithPages:std::move(sheets) fonts:_fonts.get()];
        NSPrintInfo* info = [NSPrintInfo.sharedPrintInfo copy];
        // The view places each page in the imageable area itself.
        info.leftMargin = 0;
        info.rightMargin = 0;
        info.topMargin = 0;
        info.bottomMargin = 0;
        info.horizontallyCentered = NO;
        info.verticallyCentered = NO;
        // Pages are upright (TrayPreview::render); a landscape printout asks
        // for landscape paper, so Save as PDF gives landscape pages. One
        // operation has one orientation: a page of the other fits, smaller.
        info.orientation = landscape ? NSPaperOrientationLandscape : NSPaperOrientationPortrait;
        NSPrintOperation* op = [NSPrintOperation printOperationWithView:view printInfo:info];
        op.jobTitle = title.empty() ? (ids.size() == 1 ? @"em34xx printout" : @"em34xx printouts") : ns(title);
        op.showsPrintPanel = YES;
        op.showsProgressPanel = YES;
        op.printPanel.options = op.printPanel.options | NSPrintPanelShowsPaperSize | NSPrintPanelShowsOrientation;
        // App-modal: the operation ends before anything here changes.
        [op runOperation];
    });
}

// --- table -------------------------------------------------------------------------

- (NSInteger)numberOfRowsInTableView:(NSTableView*)t {
    (void)t;
    return NSInteger(_rows.size());
}

- (NSView*)tableView:(NSTableView*)t viewForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
    if (row < 0 || size_t(row) >= _rows.size()) return nil;
    const TrayRow& r = _rows[size_t(row)];
    NSTableCellView* cell = [t makeViewWithIdentifier:col.identifier owner:nil];
    if (!cell) {
        cell = [NSTableCellView new];
        cell.identifier = col.identifier;
        NSTextField* text = [NSTextField labelWithString:@""];
        text.translatesAutoresizingMaskIntoConstraints = NO;
        text.lineBreakMode = NSLineBreakByTruncatingTail;
        [cell addSubview:text];
        cell.textField = text;
        [NSLayoutConstraint activateConstraints:@[
            [text.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:2],
            [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-2],
            [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
        ]];
    }
    std::string s;
    NSString* ident = col.identifier;
    if ([ident isEqualToString:kColWhen]) s = r.when;
    else if ([ident isEqualToString:kColTitle]) s = r.title;
    else if ([ident isEqualToString:kColPages]) s = r.pages;
    else s = r.source;
    cell.textField.stringValue = ns(s);
    // Unread: bold.
    cell.textField.font = r.unread ? [NSFont boldSystemFontOfSize:NSFont.systemFontSize]
                                   : [NSFont systemFontOfSize:NSFont.systemFontSize];
    cell.textField.toolTip = [ident isEqualToString:kColTitle] ? ns(r.title + "\n" + r.size) : nil;
    return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification*)n {
    (void)n;
    if (_filling) return;
    guarded([&] { [self selectionChanged]; });
}

// --- split view: neither pane too narrow -----------------------------------------

- (CGFloat)splitView:(NSSplitView*)s constrainMinCoordinate:(CGFloat)proposed ofSubviewAt:(NSInteger)i {
    (void)s;
    (void)i;
    return std::max<CGFloat>(proposed, 260);
}

- (CGFloat)splitView:(NSSplitView*)s constrainMaxCoordinate:(CGFloat)proposed ofSubviewAt:(NSInteger)i {
    (void)i;
    return std::min<CGFloat>(proposed, s.bounds.size.width - 300);
}

- (void)splitViewDidResizeSubviews:(NSNotification*)n {
    (void)n;
    guarded([&] { [self showPage]; });
}

// --- window ------------------------------------------------------------------------

- (void)windowDidResize:(NSNotification*)n {
    (void)n;
    guarded([&] { [self showPage]; });
}

- (void)windowDidChangeBackingProperties:(NSNotification*)n {
    (void)n;
    guarded([&] {
        _shownWidth = 0;   // other device pixels: scale again
        [self showPage];
    });
}

// Closed: nothing is polled or rendered until it is shown again; the
// selection goes, as the window it was made in.
- (void)windowWillClose:(NSNotification*)n {
    (void)n;
    guarded([&] {
        [_timer invalidate];
        _timer = nil;
        _filling = true;
        [_table deselectAll:nil];
        _filling = false;
        if (_preview) _preview->show(nullptr, "");
        _shownPages.reset();
        _shownIndex = -1;
        [_pageView setImage:nullptr pointSize:NSZeroSize];
        _seen = 0;   // the list is read again when shown
    });
}

@end
