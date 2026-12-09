# Output tray

A host prints in bursts: a writer releases a queue of spooled files, a
program prints a listing per run. Sending each straight to the host's
printer would spam it, so em34xx keeps what the printer on the terminal's
port printed in an output tray. The user looks at the jobs, prints the ones
they want through the host's print dialog (or saves them as PDF there), and
deletes the rest.

```
terminal ──port bytes──> JobRecorder ──jobs──> OutputTray ──> front end: list, preview, print, delete
                         (src/tray)            <user dir>/output/...
```

## What is kept

The raw bytes the terminal sent to the port, not pages: the tray renders
them again when a job is shown or printed, with the host's fonts of the
day. Per job, in its own folder:

| File | Holds |
| --- | --- |
| `output.prn` | the printer setup (below), then the job's bytes |
| `job.toml` | `created` (Unix time), `source` ("Session 2"), `title`, `pages`, `setup_bytes`, `unread` |

Job ids sort by time (`20261201-102233-001`, UTC). A folder without
`job.toml` (a job still being written) or with one that cannot be read is
skipped, never deleted.

One tray per profile: `<user dir>/output/profiles/<profile>/`, and
`<user dir>/output/unsaved/` for a session without a saved profile (two
folders, so no profile name can collide with it).

## Jobs

`JobRecorder` (`src/tray/job_recorder.hpp`) gets every byte strobed to the
port and cuts the stream into jobs. A job ends when

- the controller says the host's job is printed: a TN5250 printer
  session's spooled file ends with a last-of-chain record, and the terminal
  then reports print complete ([printing.md](printing.md), "Job
  boundaries"); the bridge calls `BridgeOptions::print_job_end`;
- the printer is reset (nINIT);
- the port has been quiet for 30 s: output the terminal makes on its own
  (a local screen print) has no other end.

Every job is replayed on the recorder's thread to count its pages and take
a title (the first line of its text with three letters, printer commands
skipped; a heuristic). Output that prints nothing is not a job: the setup a
terminal sends when it goes on line (the 3477's Proprinter commands, a
one-line form) is kept and stored in front of every later job, until the
next nINIT, so a job replays in the printer state it was printed in. The
setup often arrives right before the first job, with no gap to tell them
apart, so in the first job after an nINIT the bytes before its first mark
on paper are setup too (found by replaying it byte by byte). The
setup is capped at 256 KB, a job at 64 MB (a longer one is cut).

## Wiring

`HostPrinter` (`src/app/host_printer.hpp`) hands every byte strobed to the
port, nINIT and the controller's job ends to the recorder; it renders pages
itself only when `--printer-pages` wants them now.

- Developer builds (SDL, headless): `--printer-tray DIR` (or `[emulator]
  printer_tray`) keeps the jobs in DIR, alone or with `--printer-pages` and
  `--printer-capture`.
- End-user GUIs: `Application::enable_output_tray()` before `start()` puts
  the printer on the port, then `Application::set_output_tray(dir)` points
  the jobs at the open profile's tray (`output_tray_dir(user root,
  profile)`; profile "" is the unsaved session's tray) whenever the profile
  changes; `Application::output_tray()` is the tray to show.

A job goes to the tray that is set when it ends.

## Front ends

`src/tray` has no UI and no machine: the Win32, Cocoa and Qt windows and the
SDL/headless builds share it.

- `OutputTray` (`output_tray.hpp`): the jobs, newest first; read/unread,
  delete (several at once), clear, `unread_count()`, and `generation()`,
  which changes with every change, for a front end that polls.
- `tray_rows()` (`tray_view.hpp`): the list's text per job (time, title,
  source, pages, size, unread for bold), `tray_status_text()` for the
  status bar ("3 new printouts").
- `TrayPreview`: renders the selected job on its own thread into 300 dpi
  pages (`pcl::Page`); `scale_page()` makes a picture of a page for the
  screen. For printing, a front end draws the 300 dpi pages to the host
  printer's pages (`page_width_inches()`).
- Orientation: the printer ejects portrait sheets whatever their contents,
  as a LaserJet does, and records the `ESC & l # O` of each page
  (`pcl::Page::orientation`). `TrayPreview::render` turns every page
  upright (`upright()`), so a landscape listing (OS/400 asks for
  reverse landscape, 3) reads the right way up on screen, and a print
  dialog is asked for landscape paper (`is_landscape()`), so Save as PDF
  gives landscape pages. Qt and Win32 set it page by page; Cocoa sets the
  print operation's orientation from the first page, and a page of the
  other orientation is fitted, smaller.
- The host's fonts: the front end passes its `pcl::FontProvider` to
  `TrayPreview` and to printing; without one the printer's built-in
  fallback is used (below).

## Fonts

The library ships no fonts ([pcl.md](pcl.md), "Fonts and text"). Every
font request resolves to one of the LaserJet III's four internal fonts,
and `tray/host_fonts.hpp` names the host family that stands in for each:
one its platform's oldest supported release installs by default, so a
printout looks the same on every machine of that platform.

| LaserJet III | Windows 7 and later | macOS 11 and later | Linux |
| --- | --- | --- | --- |
| Courier | Courier New | Courier New | Liberation Mono |
| Line Printer | Lucida Console | Menlo | DejaVu Sans Mono |
| CG Times | Times New Roman | Times New Roman | Liberation Serif |
| Univers | Arial | Arial | Liberation Sans |

- Windows: all four are in Microsoft's Windows 7 font list (documented).
- macOS: all four are in Apple's "Fonts included with macOS Big Sur" among
  the fonts installed and enabled automatically, not the downloadable ones
  (documented, support.apple.com HT211240).
- Linux has no standard set. Liberation (`fonts-liberation`,
  `liberation-fonts`) and DejaVu (`fonts-dejavu-core`,
  `dejavu-sans-mono-fonts`) are libre and installed on most desktops
  (hypothesis: distribution defaults, and LibreOffice and browsers depend
  on them). Liberation is metric-compatible with Courier New, Times New
  Roman and Arial, so proportional text sets alike on all three platforms;
  DejaVu Sans Mono is the design Menlo derives from. Liberation Mono's
  letters are sans-serif, though; Nimbus Mono PS (URW, with Ghostscript) is
  the Courier look-alike, on fewer systems.

A session's **Printer Settings** (the profile editor's button next to TLS
Settings, `[session.printer]` in the profile) can name another family for
each face (`HostFontChoice`; empty keeps the default above). The dialog
offers only what the unit can print: Courier, the Proprinter's face, for
every printer session; Line Printer, CG Times and Univers too where the
port can drive a LaserJet (`ModelInfo::laserjet_printer`: 3486, 3487 and
3489; the 3477 is Proprinter only). The output tray looks the settings up
by a printout's source session (`Profile::printer_for`), so printouts of
two sessions each keep their own; a printout of an unnamed port gets the
defaults. Changing them does not reconnect; an open tray shows the printout
again.

A monospaced face wider than the pitch asked for (Line Printer: 16.67
characters an inch at 8.5 points) is narrowed to it, never widened.

em34xx-qt (`frontend/qt/qt_printer_fonts.hpp`) says once on stderr when the
system substitutes another family, for example:

```
em34xx-qt: the printer's Courier font is drawn with "Liberation Mono", which is not installed; using "Noto Sans Mono" instead. Install fonts-liberation (Debian, Ubuntu) or liberation-fonts (Fedora) for the intended look.
```

No dialog: the defaults are on almost every desktop, and whoever runs a
pared-down one can install the package.

Each GUI has its provider, used by the tray's preview and by printing:

| Front end | Provider | Rasteriser |
| --- | --- | --- |
| em34xx-qt | `frontend/qt/qt_printer_fonts.hpp` | `QRawFont` outlines filled by `QPainter` |
| em34xxw | `frontend/win32/win32_printer_fonts.hpp` | GDI, `GetGlyphOutlineW` (`GGO_GRAY8_BITMAP`); narrowing through `LOGFONT::lfWidth` |
| em34xx.app | `frontend/cocoa/cocoa_printer_fonts.h` | Core Text, `CTFontDrawGlyphs` into an 8-bit grey bitmap context |

em34xxw and em34xx.app log a substitution once (`[printer] warn: the
printer's CG Times font is drawn with "Times New Roman", which is not
installed; Windows uses "Liberation Serif" instead`); on the systems they
support the four families are always installed.

Checked (observed, 2026-12-01): em34xxw's provider under wine 9.0, where
Lucida Console, Times New Roman and Arial are missing and Courier New is
aliased to Liberation Mono: all four LaserJet fonts in medium, bold and
italic, Line Printer narrowed to 16.67 an inch, and an OS/400 `DSPLIB`
listing with aligned columns. em34xx.app's provider is compiled by CI and
not yet run on a Mac.

## Paper

A page printed in Proprinter mode is on continuous forms
(`pcl::Page::fanfold`, docs/pcl.md "Paper"). `src/tray/paper.hpp` draws
that form under the page's toner for the preview and for printing through
the host, in one of three styles (`PaperStyle`, per session in the
profile): **plain** tractor-feed paper (the strips' holes only), **green
bar** and **blue bar**. A cut sheet (a PCL page) is always white.

The look follows the virtual1403 project's paper. Only its output was
used: its sample PDF (`1403.bitnet.systems/static/virtual1403-sample.pdf`,
16 pages of 1071 x 792 points) rendered at 300 dpi and measured, and the
small sample images of its blue and green profiles; none of its code was
read. Measured (observed, 2026-12-09), in dots at 300 dpi on the
14 7/8 x 11 inch sheet:

- Holes: 22 down each strip, every 150 dots (1/2 inch) from y = 74.5,
  centred at x = 83 and 4379; 48 dots across (5/32 inch), the first and
  last 56; fill `230,230,230`, a 4-dot edge `200,200,200`. The second hole
  on the left carries a registration mark: a ring and a cross 90 dots
  long in the rule colour.
- Frame: from y = 296 to 3294 (60 lines at 6 an inch; the 6 lines above
  it are left for the title), outer rules at x = 124 and 4336, inner rules
  at 166 and 4295 that bound the number strips. Rules 2 to 3 dots wide.
- Bands: three lines (150 dots) shaded, three white, starting shaded at
  the frame's top, across the inner area, ruled at every band edge.
  Green: band `219,240,219`, rule `99,182,99`. Blue: band `214,239,255`;
  the blue rule colour is a hypothesis (`66,178,255`) scaled from the small
  sample the way the green one scales.
- Line numbers: 1-60 in the left strip (6 lines an inch), 1-80 in the right
  one (8 an inch), in a Helvetica-like face about 7 points high, rule
  colour. Here: the host's stand-in for Univers.
- Two pale triangles, apex down on the frame's top, at x = 197 and 4263.
- The page number, outlined, about 23 points, in the right margin near the
  bottom.
- Not drawn: the sample's sideways form code at the top right.

The toner multiplies the paper: black stays black on a band.
