# PCL 5 printer (`src/pcl`)

`em34xx_pcl` is the virtual printer behind a terminal's parallel port: an
HP LaserJet III, fixed, not configurable. It takes the bytes the terminal
sends to its Centronics port and produces 300 dpi page bitmaps. The same
printer also understands the IBM Proprinter command set, in the same byte
stream and without a mode switch ([Proprinter commands](#proprinter-commands)),
because terminal firmware drives its printer as a Proprinter while hosts
send PCL through the same port.

The library is standalone: C++17 standard library only, no globals, no
threads, nothing from the rest of the tree (the `layering` test enforces
it, and `em34xx_pcl_tests` links `em34xx_pcl` alone). Namespace `pcl`.

## Sources of behaviour

Facts about the LaserJet III are labelled:

- **documented**, with the page, from:
  - *PCL 5 Printer Language Technical Reference Manual*, HP part
    5961-0509, first edition, October 1992 (the "TRM");
  - *PCL 5 Comparison Guide*, HP (the "CG"), which says what the
    LaserJet III supports: Table 1-1, "PCL 5 Feature Support Matrix",
    pp. 1-6 to 1-24, column III ("ns" = not supported, and "commands
    which are not supported ... are ignored", p. 1-4);
  - *Printer Job Language Technical Reference Manual*, HP part
    5021-0380, edition 10 (the "PJL TRM").
- **hypothesis**: what the code does where these do not settle it, to be
  checked against a real printer.

The TRM of 1992 also covers later printers (the LaserJet 4, 600 dpi,
TrueType); where it and the CG disagree on what the LaserJet III does,
the CG's column wins. A separate *LaserJet III Technical Reference* was
not found; earlier versions of this document cited it from memory, and
those facts are now checked against the CG or relabelled. No other PCL
implementation was consulted.

## Parser (`parser.hpp`)

`Parser` splits the byte stream into text bytes and commands, one byte at a
time, so escape sequences may be split across writes in any way.

- Two-character sequences: `ESC` followed by 48..126 (`ESC E`).
  Documented (TRM "Syntax of Escape Sequences", p. 1-5).
- Parameterised sequences: `ESC`, a parameterised character (33..47), an
  optional group character (96..126), then value fields, each ended by a
  parameter character: lower case continues the sequence (combined
  commands, `ESC & l 66 p 2 A`), upper case (64..94) ends it. Values have
  an optional sign (kept, it means relative positioning) and decimals. An
  empty value is 0. Documented (TRM pp. 1-6 to 1-9).
- Values are clamped to +-32767.9999. The TRM allows -32767..65535
  (p. 1-7) but every LaserJet III range in the CG stops at 32767
  (hypothesis that larger values do not matter).
- Data commands take the next *value* bytes as payload: every `W`
  terminator (raster rows, downloads) and `ESC & p # X` (transparent
  print data), also as a lower-case `w` in the middle of a combined
  sequence. Documented (TRM p. 1-7).
- A byte that fits nowhere in a sequence abandons it with a diagnostic and
  is processed again as ordinary input (so an `ESC` there starts a new
  sequence). Hypothesis.
- `ESC ESC` drops the first `ESC`. Hypothesis.
- Display functions (`ESC Y`): every byte is printable text until `ESC Z`
  (which is printed too).
- Bytes outside escape sequences go to the printer as text; the printer
  decides by its current language (PCL, HP-GL/2, PJL, or another language
  being skipped) what they are.

## Printer (`printer.hpp`)

```cpp
pcl::Printer printer;
printer.set_page_handler([](pcl::Page&& page) { /* show, save, queue */ });
printer.set_diagnostic_handler([](const std::string& m) { /* log */ });
printer.write(data, size);   // bytes from the port, any chunking
printer.flush();             // end of a host job: eject a marked page
printer.reset();             // nInit / power-on
```

- `write()` interprets synchronously; pages are handed out from inside
  `write()`, `flush()` or `reset()`. `busy()` is always false: the port can
  hold BUSY for the length of a `write()` call and never longer.
- `flush()` ejects a marked page. The LaserJet III itself "does not have
  a job timeout" (PJL TRM p. A-34): a partial page waits for more data,
  so a front end calls `flush()` when it knows the host job has ended (a
  spooler's end of job, a timeout of its own). `page_pending()` tells
  whether a page has marks.
- `reset()`: drops a partial escape sequence and acts as `ESC E` (a marked
  page is ejected, the environment returns to its defaults). That nInit
  works like `ESC E` is a hypothesis; power-on simply loses the partial
  page, which a new `Printer` models.
- `Page` (`page.hpp`): the sheet as it leaves the printer, always portrait,
  8-bit grey with only 0 (toner) and 255 (paper), 300 dpi, and the copy
  count in effect. `write_bmp()` saves one as an 8-bit greyscale BMP.

## Page model

Positions are kept in dots (1/300 inch) in the PCL coordinate system: the
logical page of the current orientation, turned by the print direction;
`cursor()` returns them.

| Command | Function | Notes |
| --- | --- | --- |
| `ESC & l # A` | page size | 1 Executive, 2 Letter, 3 Legal, 26 A4, 80 Monarch, 81 COM-10, 90 DL, 91 C5; others ignored |
| `ESC & l # O` | orientation | 0 portrait, 1 landscape, 2 reverse portrait, 3 reverse landscape |
| `ESC & a # P` | print direction | 0, 90, 180, 270 degrees counterclockwise; others ignored |
| `ESC & l # E` / `# F` | top margin / text length, in lines | |
| `ESC & l # C` / `# D` | VMI in 1/48 inch / lines per inch | lpi 0, 1, 2, 3, 4, 6, 8, 12, 16, 24, 48 |
| `ESC & k # H` | HMI in 1/120 inch | |
| `ESC & a # L` / `# M` / `ESC 9` | left / right margin in columns, clear | |
| `ESC & a # R` / `# C` | cursor in rows / columns | signed values are relative |
| `ESC & a # V` / `# H` | cursor in decipoints | |
| `ESC * p # Y` / `# X` | cursor in dots | |
| `ESC & f # S` | push (0) / pop (1) position | 20 deep |
| `ESC & l # L` | perforation skip | |
| `ESC & k # G` | line termination | |
| `ESC & s # C` | end-of-line wrap | 0 on, 1 off (default) |
| `ESC =` | half line feed | |
| `ESC & l # X` | copies | 1..99, recorded in `Page::copies` |
| `ESC & l # H` | paper source 0..3 | ejects a marked page |
| `ESC & l # U` / `# Z` | left / top offset registration, decipoints | along the physical page |
| `ESC & a # G` | duplex page side | a conditional eject on the simplex LaserJet III |
| `ESC & l # S`, `ESC & l # G`, `ESC & l # T` | duplex, output bin, job separation | accepted, ignored: not on the LaserJet III |

Documented:

- Page sizes, logical pages and offsets (TRM "Printable Area", Fig. 2-4
  and 2-5, pp. 2-9, 2-10; the same in the CG, Fig. 1-1 and 1-2,
  pp. 1-27, 1-28): the logical page is 75 dots in from the left and
  right edges (60 in landscape) on Letter, Legal, Executive, COM-10 and
  Monarch, 71 (59) on A4, C5 and DL, and as long as the sheet. The sizes
  in dots are in `printer.cpp`. The LaserJet III takes codes 1, 2, 3,
  26, 80, 81, 90 and 91 (CG p. 1-8).
- Defaults (CG Table 4-1, "Factory Default Environment", pp. 4-2 to
  4-4): Letter, portrait, print direction 0, VMI 8/48 inch (6 lpi), HMI
  from Courier 10 pitch, top margin 1/2 inch (150 dots), text length 60
  lines (TRM p. 5-20: logical page length less 1 inch, in lines), margins
  at the logical page bounds, perforation skip on, line termination 0.
- The cursor starts on the first line, 3/4 of the VMI below the top
  margin (TRM pp. 5-18, 5-19).
- Horizontal positions count from the left of the logical page, vertical
  ones from the top margin (TRM pp. 6-2, 6-5, 6-10 to 6-12).
- A line feed or half line feed past the bottom of the text area goes to
  the top of the next page when perforation skip is on (TRM p. 5-21).
- `ESC E` prints a partial page (TRM p. 4-3); page size, orientation and
  paper source print the current page (TRM pp. 5-2, 5-5, 5-6).
- Orientation resets the margins, text length, HMI and VMI and disables
  the overlay (TRM p. 5-6); page size resets margins and text length and
  disables the overlay (TRM p. 5-2); changing perforation skip resets the
  top margin and text length (TRM p. 5-21).
- Line termination: 1 = CR is CR LF; 2 = LF and FF are CR LF and CR FF;
  3 = both (TRM p. 6-15).
- Tab stops are every 8 columns from the left margin; a tab past the
  right margin stops there; with HMI 0 it does nothing (TRM p. 6-9).
- Backspace: nothing at the left margin; from beyond the right margin, to
  just left of it; it moves back by the HMI, or in a proportional font by
  the width of the last character printed (TRM p. 6-9).
- The Space control code moves by the HMI, also in a proportional font
  (TRM p. 6-8).
- The position stack holds 20 positions; more pushes are ignored (TRM
  p. 6-16).
- End-of-line wrap is off by default (TRM p. 24-13).
- Display functions: control codes and escape sequences are printed, not
  executed; CR is printed and then performs CR LF (TRM p. 24-14).
- Registration moves the logical page along the physical width and length
  whatever the orientation (TRM p. 4-10); copies are 1..99, values below
  1 ignored (TRM p. 4-5).
- Paper source 4..6, duplex, output bin and job separation are not on the
  LaserJet III (CG pp. 1-6 to 1-10); `ESC & a # G` on a simplex printer
  "causes a conditional page eject" (CG p. 1-8).

Print direction (PCL 5 TRM, "Print Direction Command", p. 5-11,
documented): the PCL coordinate system turns counterclockwise on the
logical page without an eject; the cursor stays at the same place on the
page; the margins turn with it (the left margin becomes the top margin,
the top margin the right margin); text, fills, patterns and raster print
in the new direction; raster graphics end; the HMI is kept. HP-GL/2 is
not affected. The text area is turned as a rectangle, so text length
and the bottom margin turn too (the TRM's "etc."). An orientation command
sets the direction back to 0 (hypothesis: the TRM says orientation sets
"the default direction of print", p. 5-6).

Hypotheses:

- `ESC & a # R` puts the cursor on the base line of the row: row 0 is the
  first line, 3/4 VMI below the top margin. (The TRM says only that row 0
  is at the top margin, p. 6-10.)
- With perforation skip off, a line feed past the bottom of the logical
  page ejects it.
- A form feed ejects a blank sheet too; the other ejecting commands eject
  only a marked page.
- A repeated orientation command for the current orientation does
  nothing (no eject, no reset of the margins).
- Marks are clipped to the logical page (the LaserJet III's printable
  area is 50 dots in from each edge, TRM p. 2-9; it is not modelled).

## Fonts and text

The library ships no fonts. A `FontProvider` (`font.hpp`) passed to the
`Printer` constructor serves faces from the host; without one, or when it
returns nullptr, the built-in fallback (`fallback_font.hpp`) is used.

### Font selection

The host selects by characteristics (`ESC ( s # P` spacing, `# H` pitch,
`# V` height, `# S` style, `# B` stroke weight, `# T` typeface, `ESC ( #x`
symbol set, `ESC ( 3 @` default font; `ESC )` for the secondary font). The
printer resolves them to one of the LaserJet III's internal fonts before
asking the provider:

| Request | LaserJet III font | `FontRequest` |
| --- | --- | --- |
| fixed, pitch up to 10 | Courier 12 point | typeface 3, pitch 10, height 12 |
| fixed, pitch over 10 up to 12 | Courier 10 point | typeface 3, pitch 12, height 10 |
| fixed, pitch over 12 | Line Printer 8.5 point | typeface 0, pitch 16.67, height 8.5, upright, medium |
| proportional, typeface 4, 52 or 4148 | Univers, scalable | typeface 4148, height in 1/4 points |
| proportional, any other typeface | CG Times, scalable | typeface 4101 |

Documented: the internal fonts are bitmapped Courier 10 pitch 12 point
and 12 pitch 10 point (medium, bold, italic) and Line Printer 16.67 pitch
8.5 point (medium) (CG Table 3-1, p. 3-2), and scalable CG Times (4101)
and Univers (4148), medium, italic, bold and bold italic (CG Table 3-3,
p. 3-4; typeface numbers CG Table A-1, p. A-9). Selection runs symbol
set, spacing, pitch, height, style, stroke weight, typeface (TRM p. 8-2,
pp. 8-27 to 8-29): a bitmap pitch that is not available takes the next
greater pitch, else the closest lesser one; a stroke weight of 0 or more
that is not available takes the next thicker, a negative one the next
thinner; a style or typeface that is not available is ignored. The
default font is Courier 10 pitch 12 point, upright, medium, in Roman-8
(CG Table 4-1, p. 4-3).

Hypotheses: typefaces 4 (Helvetica) and 52 (the Univers base value) go to
Univers, any other proportional typeface to CG Times.

### Text

- Fixed-pitch characters advance by the HMI; selecting a font (or SI/SO)
  sets the HMI from it (1/pitch, or the width of the space of a
  proportional face). Proportional characters advance by their own width;
  the Space control code advances by the HMI. Documented (TRM pp. 5-22,
  6-8).
- `SO` / `SI` print with the secondary / primary font.
- `ESC & k # S` pitch mode (0 = 10, 4 = 12, 2 = 16.67) sets the primary
  pitch.
- `ESC & d 0 D` / `ESC & d 3 D` / `ESC & d @`: fixed underline, floating
  underline, off. The fixed underline is 3 dots thick 5 dots below the
  base line, and every positive horizontal move is underlined, text and
  cursor motion alike (TRM "Underline Command", p. 8-35, documented). The
  floating underline is drawn as the fixed one (simplification).
- `ESC & p # X`: transparent print data, every byte a character.
- Symbol sets: Roman-8 (`8U`, default), PC-8 (`10U`), PC-850 (`12U`),
  ISO 8859-1 Latin 1 (`0N`), ASCII (`0U`) (codes: CG Table A-1). The
  LaserJet III has many more (CG Tables 3-2 and 3-5); those print as
  Roman-8 with a diagnostic.
- Codes 0, 7..15 and 27 are not printable outside transparent data and
  display functions (TRM p. 8-34); other codes below 32 print in the sets
  that have characters there (PC-8, PC-850, and the Proprinter's code
  pages 860, 863 and 865) and do nothing in the others
  (hypothesis).
- A code the symbol set has no character for prints a Space: documented
  for transparent data (TRM p. 8-34) and for undefined characters of soft
  fonts (TRM p. 11-53), assumed for ordinary text. In display functions
  a control code prints the face's glyph for that code point
  (hypothesis). A character the face lacks leaves a blank of its width.

### Soft fonts (`soft_font.cpp`)

| Command | Function |
| --- | --- |
| `ESC * c # D` | font ID for the next download, deletion or copy |
| `ESC * c # E` | character code for the next character download |
| `ESC * c # F` | font control: 0 delete all, 1 delete temporary, 2 delete the font, 3 delete the character, 4 / 5 make temporary / permanent, 6 copy the current font |
| `ESC ) s # W` | font header for the font ID |
| `ESC ( s # W` | character descriptor and data for the font ID and code |
| `ESC ( # X` / `ESC ) # X` | select a downloaded font by ID as primary / secondary |

Documented (TRM chapters 8, 9 and 11; LaserJet III support: CG
pp. 1-12 to 1-14, Table 2-2):

- A download replaces the font or character with the same ID or code;
  downloaded fonts are temporary until made permanent, and `ESC E`
  deletes the temporary ones (TRM pp. 9-2 to 9-7, 11-53).
- Format 0 headers (PCL bitmap, 64 bytes or more) are read: font type,
  orientation, spacing, symbol set, pitch (quarter dots plus 1024ths:
  the font's HMI), height (likewise, as points), style word, stroke
  weight, typeface (TRM pp. 11-9, 11-17 to 11-30). The LaserJet III takes
  format 0 and format 10 (Intellifont bound scalable); format 11 came with
  the IIIP, formats 15 and 20 with the LaserJet 4: refused with a
  diagnostic.
- Characters: format 4, class 1 (bitmap rows padded to bytes) or class 2
  (per row a repeat count and alternating white and black runs), left
  and top offsets, width, height and delta X in quarter dots; a block with
  a non-zero continuation byte adds data to the previous character; a
  character whose orientation differs from the font's is discarded (TRM
  pp. 11-57 to 11-62).
- A bound font prints the character at the code; font type 0 prints codes
  32..127, 1 also 160..255, 2 all but the control codes; an undefined
  printable character prints a Space (TRM pp. 11-18, 11-53).
- Proportional characters advance by delta X; the Space control code by
  the pitch (TRM p. 11-25).
- Selection by ID sets the slot's characteristics to the font's (pitch
  only for a fixed font); an absent font leaves the selection alone (TRM
  p. 8-31). Any characteristic command returns to selection by
  characteristics.
- Selection by characteristics runs over the downloaded and the internal
  fonts: symbol set, spacing, pitch (next greater, else closest lesser),
  height (closest; bitmaps within 0.25 point count as equal; scalable
  fonts have every height), style, stroke weight, typeface, then
  downloaded fonts before internal ones, lowest ID first (TRM pp. 8-28 to
  8-30). Internal fonts count as having every symbol set.
- A deleted font that was selected gives way to a new selection (TRM
  p. 9-6).

Hypotheses and simplifications:

- Intellifont scalable fonts (format 10 headers and their characters) are
  accepted and ignored with a diagnostic: they are never selected and
  their characters are dropped. Rasterising Intellifont outlines is out of
  scope.
- A font designed in another orientation is turned to upright when it is
  downloaded and then prints like an internal font, turning with the page
  (PCL 5 printers rotate fonts, TRM p. 8-24); how the offsets turn is not
  spelled out.
- Font control 6 copies only a downloaded font; copying an internal font
  is refused with a diagnostic.
- Font ID and character code are part of the environment and return to 0
  on `ESC E` (CG Table 4-1 lists them under "Font Management").
- The symbol set step does not fall back to Roman-8 for sets no font has;
  internal fonts take every set (unknown ones print as Roman-8).
- Underline position and thickness from a font header (floating
  underline) are not used.

### The provider contract

`FontProvider::open(const FontRequest&)` returns a `Font` for the resolved
face or nullptr. The request carries the LaserJet III typeface number, the
host families to try (below), the symbol set (informative), spacing, pitch,
height in points, italic, stroke weight (0 or 3) and the resolution (300).

`Font::glyph(char32_t, Glyph&)` rasterises one Unicode character at that
size and resolution, as 8-bit coverage with its offset from the pen
position (`left`, `top` above the base line) and its advance in dots, or
returns false when the face lacks it. The printer marks pixels with
coverage >= 128 (the LaserJet III is bilevel), caches glyphs and keeps the
face for its lifetime. For fixed-pitch faces the advance is ignored (the
HMI rules); a provider may scale the face horizontally to the pitch. Calls
come from the thread driving the printer.

Host family names (`host_families()`), tried in order:

| Typeface | Families |
| --- | --- |
| Courier (3) | Courier New, Courier, Liberation Mono, Nimbus Mono PS, Nimbus Mono L, DejaVu Sans Mono, Menlo, Consolas, monospace |
| Line Printer (0) | Letter Gothic, Lucida Console, Consolas, Menlo, DejaVu Sans Mono, Liberation Mono, Courier New, monospace |
| CG Times (4101) | CG Times, Times New Roman, Times, Liberation Serif, Nimbus Roman, Nimbus Roman No9 L, DejaVu Serif, serif |
| Univers (4148) | Univers, Arial, Helvetica, Liberation Sans, Nimbus Sans, Nimbus Sans L, DejaVu Sans, sans-serif |

### Fallback font

`FallbackFontProvider` is a monospace stroke font drawn for this library
(95 printable ASCII characters as polylines on a 5 x 9 grid), not a
LaserJet face. It scales to any size, thickens for bold and slants for
italic; every other character is a hollow box. It is deterministic, so the
tests use it.

## Graphics (`graphics.cpp`)

### Raster graphics

| Command | Function |
| --- | --- |
| `ESC * t # R` | resolution: 75, 100, 150, 300 dpi (other values round up; hypothesis) |
| `ESC * r # A` | start: 0 at the left graphics margin, 1 at the cursor |
| `ESC * r # F` | presentation: 3 along the width of the physical page (default), 0 in the orientation of the logical page |
| `ESC * r # S` / `# T` | raster width in pixels / height in rows (ignored while raster runs) |
| `ESC * b # M` | compression 0 (none), 1 (run length), 2 (TIFF PackBits), 3 (delta row) |
| `ESC * b # W` | one row of data |
| `ESC * b # Y` | skip rows (the seed row becomes zero) |
| `ESC * r B` / `ESC * r C` | end; `C` also sets compression back to 0 |

Documented: each row moves the cursor to the left raster margin of the
next row (TRM p. 15-36); the seed row for mode 3 is the previous row,
whatever mode produced it, and a zero-length row repeats it (TRM
p. 15-29); `ESC * b # Y` zeroes the seed row and works only in raster
graphics mode (TRM pp. 15-19, 15-29); raster is clipped to the logical
page and the raster width; 1 bits print, 0 bits are white (painted only
with an opaque source) (TRM p. 15-36). Text and PCL commands other than
transfer, compression and Y offset end raster graphics; start, width,
height, presentation and resolution are locked out while it runs (TRM
pp. 15-17, 15-18). Data without a start command uses the previous
start's left margin (TRM p. 15-37). The LaserJet III has 75, 100, 150
and 300 dpi and compression modes 0..3; mode 5 came with the IIIP, and
`ESC * r C` with the IIISi and IIIP (CG p. 1-16; TRM p. 15-38: "not
supported by the HP LaserJet III"): both are ignored.

Presentation mode (TRM, "Raster Graphics Presentation Mode Command",
pp. 15-9, 15-10, default 3 also in CG Table 4-1, documented): mode 3
prints rows along the width of the physical page. When the PCL
coordinate system is a quarter turn off portrait (landscape, or a print
direction of 90 or 270), a row runs along +y and the next row follows
towards -x, and `ESC * r 0 A` starts 50 dots in from the top of the
logical page. Mode 0 prints in the coordinate system as it is. How mode
3 combines with a print direction is not spelled out; the code treats
the turned coordinate system like landscape (hypothesis).

Hypotheses: other resolutions round up to the next one; ending raster
graphics leaves the cursor at the left raster margin; a raster height
does not move the cursor past the raster area at the end.

### Area fill and the print model

| Command | Function |
| --- | --- |
| `ESC * c # A` / `# B` | rectangle width / height in dots |
| `ESC * c # H` / `# V` | rectangle width / height in decipoints, rounded up to dots |
| `ESC * c # G` | pattern id: shading percent, cross-hatch 1..6 |
| `ESC * c # P` | fill at the cursor: 0 black, 1 erase, 2 shading, 3 cross-hatch, 5 current pattern |
| `ESC * v # N` / `# O` | source / pattern transparency (0 transparent, 1 opaque) |
| `ESC * v # T` | current pattern for text, raster and underline (0..3 as above) |

Documented: a black source pixel takes the pattern's colour; a white
pattern pixel leaves the page alone when the pattern is transparent,
paints white when opaque; a white source pixel paints white only when the
source is opaque (TRM pp. 13-3, 13-7, 13-8). A rectangle is an all-black
source, and erase always paints white (TRM p. 14-14); the cursor does not
move (TRM p. 14-12). Shading ids group into eight levels, 1-2, 3-10,
11-20, 21-35, 36-55, 56-80, 81-99, 100 (TRM p. 13-9); cross-hatch 1
horizontal, 2 vertical, 3 and 4 diagonal, 5 square, 6 diagonal cross (TRM
Fig. 13-5, p. 13-12). Patterns tile from the default reference point,
the origin of the PCL coordinate system at the top margin (TRM p. 13-25),
and turn with the print direction (CG Table 4-1). User-defined patterns
(`ESC * c # W`, `ESC * c 4 P`, `ESC * v 4 T`, `ESC * c # Q`) and the
pattern reference point command `ESC * p # R` came with the LaserJet IIIP
(CG p. 1-14, Table 2-2 p. 2-3): ignored with a diagnostic.

Not reproduced: the LaserJet III's own shading and cross-hatch bitmaps.
Shading is an 8 x 8 ordered dither at the level's grey; cross-hatch lines
are 2 dots thick every 16 dots. A text glyph's white bitmap pixels count
as white source (hypothesis).

## Macros (`ESC & f`)

`ESC & f # Y` sets the macro id; `ESC & f # X` controls: 0 start
definition, 1 stop, 2 execute, 3 call, 4 enable as overlay, 5 disable the
overlay, 6 delete all, 7 delete temporary, 8 delete this id, 9 make
temporary, 10 make permanent.

Documented: a definition stores the bytes between the start and the stop
command without executing them; execute leaves the macro's changes to the
environment in place, call restores the environment after it; the cursor
is neither saved nor restored (TRM pp. 12-5, 12-6). An overlay runs at
the end of every page before it is printed, in the overlay environment:
the current page size, orientation, registration, copies and position
stack, everything else at its default (TRM pp. 12-5, 12-6); it stays on
until disabled or deleted, a reset, or a page size or orientation change
(TRM p. 24-9). Macros are temporary until made permanent, and `ESC E`
deletes the temporary ones (TRM pp. 12-7, 4-3). Two levels of nesting are
allowed, and "other than call and execute, no macro control operations
may occur within a macro" (TRM p. 12-9); neither may `ESC E` or the UEL
(TRM p. 12-9: "not allowed").

Implementation: the stop command is recognised by parsing while
recording, so payloads that contain its bytes do not end a definition; the
recording ends where the stop sequence's `ESC` began. A running macro has
its own parser. Up to three macros run nested.

Hypothesis: `ESC E` and the UEL inside a macro are ignored.

## HP-GL/2 (`hpgl2.cpp`)

`HpGl2` interprets the vector language inside the PCL picture frame. It
draws through the printer (`HpGl2::Host`): dots on the logical page,
label glyphs from the printer's fonts. Sources: TRM chapters 17 to 23;
what the LaserJet III lacks: CG Table 1-1, pp. 1-20 and 1-24.

### Entering and leaving, the picture frame

| Command | Function |
| --- | --- |
| `ESC % 0 B` / `ESC % 1 B` | enter HP-GL/2, the pen where it was / at the PCL cursor (-1, 2, 3 are not on the LaserJet III: ignored) |
| `ESC % 0 A` / `ESC % 1 A` | back to PCL, the cursor where it was / at the pen (kept on the logical page) |
| `ESC * c # X` / `# Y` | picture frame width / height in decipoints; 0 the default |
| `ESC * c 0 T` | picture frame anchor (top left) at the PCL cursor |
| `ESC * c # K` / `# L` | HP-GL/2 plot width / height in inches: the plot is scaled into the frame |

Documented (TRM ch. 18, pp. 18-10 to 18-20, ch. 17 pp. 17-21 to 17-33):
the default frame is the logical page wide and the default text length
high, anchored at the left edge and the default top margin; a frame
command defaults P1 and P2, the window and the polygon buffer and moves the
pen to P1; the plot size only rescales; `ESC E` executes an IN, and page
size and orientation default the frame. Plotter units are 1/1016 inch,
the origin at the frame's lower left, +y up; the print direction does not
affect HP-GL/2. Leaving and entering HP-GL/2 changes no PCL variable but
the cursor. Bytes outside escape sequences are HP-GL/2; `ESC % # A`, `ESC
E` and the UEL leave it, other PCL escape sequences are ignored there
(hypothesis). After `ESC E` no pen is selected, so nothing draws before an
SP (TRM p. 17-26; CG Table 4-2 "Selected Pen: No pen").

The CG's factory default table gives the anchor at "top margin plus 75 %
of VMI" and the default label font as 12 point 10 cpi Stick (CG Table 4-1
p. 4-4, Table 4-2 p. 4-5); the TRM says the default top margin
(p. 18-12) and 11.5 point 9 cpi (Table 19-3, p. 23-9). The code follows
the TRM; which the LaserJet III does is a hypothesis to check.

### Instructions

Syntax (TRM pp. 17-8 to 17-14): two-letter mnemonics in either case,
parameters separated by commas, blanks or signs, ended by `;` or the next
mnemonic; LB text ends at the label terminator, PE at `;`, CO's text is in
quotes.

| Group | Implemented |
| --- | --- |
| Configuration (ch. 19) | IN, DF, IP, IR, IW, RO, SC (types 0, 1, 2), CO; PG and RP ignored as on the printer |
| Vectors (ch. 20) | PU, PD, PA, PR (coordinate lists), PE (base 64 and 32, fractional bits, pen select, absolute flag), AA, AR, AT, CI |
| Polygons (ch. 21) | PM 0/1/2 with subpolygons (and CI inside), EP, FP (even-odd), EA, ER, RA, RR, EW, WG |
| Line and fill (ch. 22) | LT -8..8 (fixed and adaptive, relative or metric pattern length, LT0 dots, LT99), UL, LA (butt, square, triangular, round ends; mitered, mitered/beveled, triangular, round, beveled, no joins; miter limit), PW, WU, SP 0 (white) and 1 (black), FT 1, 2, 3, 4, 10, 21, TR |
| Characters (ch. 23) | LB, DT, SD, AD, SS, SA, SI, SR, DI, DR, CP, LO 1-9 and 11-19, ES, SL; SO/SI, CR, LF, BS inside labels |

Documented and implemented as written: the defaults of DF and IN (Table
19-3, p. 19-24); IP/IR with P2 tracking P1; SC's anisotropic, isotropic
(left/bottom) and point-factor forms mapped onto P1 and P2; RO turning and
shifting the coordinate system with the pen kept in place; arcs
counterclockwise for positive sweeps in chords of 5 degrees by default; LT
pattern percentages (Fig. 22-13, p. 22-34); lines of 0.35 mm or less with
butt ends and no joins (p. 22-22); pen widths in millimetres scaled with
the picture frame, or relative to the P1-P2 diagonal; LB control codes
(p. 23-8) and the carriage return point; LO positions; PE encoding
(pp. 20-41 to 20-51). The LaserJet III has no Bezier curves (BR, BZ),
no non-zero winding fill, no LO 21 (CG p. 1-24).

Rendering: shapes are scan-converted at dot centres, so lines are
exactly as wide as the pen at 300 dpi. Ends and joins are drawn as their
own shapes over the line segments. FT 10 and 21 use the PCL shading and
cross-hatch patterns (above), tiled like PCL fills; FT 3 and 4 draw lines
in the current pen, clipped to the area, their spacing taken
perpendicular to the lines (hypothesis). Drawing is clipped to the picture
frame, the IW window and the logical page.

Labels: the Stick font (typeface 48) is drawn by the fallback stroke font,
a stand-in for the LaserJet's own; other typefaces go through PCL font
selection to the internal fonts and the host provider. Glyphs are
transformed to the label direction, size and slant. Sizes (hypotheses
where the TRM gives no formula): SD/AD point size and pitch; SI and SR
give the cap height (taken as 0.7 of the point size) and the nominal
character width (a cell of 1.5 widths); SR in percent of P1-P2; all scaled
with the picture frame. Line feed 1.2 point sizes, 1.33 for Stick
(p. 23-16).

Print model (hypothesis): the black pen paints through the fill pattern,
white pattern dots only with TR0; the white pen paints white; the PCL
source and pattern transparency modes do not apply.

Not implemented, accepted or refused with a diagnostic: SM (symbol mode),
RF and FT 11 (raster fills; solid instead), FT 22 (PCL user patterns are
not on the LaserJet III), SV, DV (vertical text paths), FI/FN (labels in
downloaded fonts), CF edging, TD, AC (fills tile as PCL patterns), the
LOST mode for out-of-range coordinates, the line type residue across
separate strokes, the miter clipped at the limit (a bevel is drawn
instead). The CG lists HP-GL/2 in macros as a LaserJet 4 addition (Table
2-3, p. 2-6, "Macros: Modified"); the library runs it in macros anyway.

## Job control

- `ESC % -12345 X` (Universal Exit Language, UEL) and PJL: see below.
- `ESC z` (self test) and other unknown sequences are skipped with a
  diagnostic.

## Universal Exit Language and PJL

The LaserJet III does not understand PJL or the UEL: the *PCL 5 Comparison
Guide* (Table 1-1, "PCL 5 Feature Support Matrix", p. 1-6) marks
"Universal Exit/Start of PJL (UEL) `ESC %-12345X`" not supported on the
LaserJet III and IIID; the *PJL Technical Reference Manual* lists the
LaserJet IIISi, not the III, among the printers that recognise PJL, and
says a non-PJL printer prints PJL commands as ASCII text (ch. 1,
"Compatibility With Non-PJL Printers", pp. 1-4 and 1-5; Edition 10,
5021-0380). Hosts and spoolers send PJL to every LaserJet all the same.
The library does what PJL printers do instead (a deliberate deviation):

- UEL makes the language "finish processing the current job" (PJL TRM
  p. 4-2): here as `ESC E` (a marked page is printed, the environment is
  reset; hypothesis), then the printer reads PJL.
- After a UEL, a line that starts with `@PJL` (upper case) and ends with
  LF (an optional CR before it is ignored) is a PJL command. The first
  byte that cannot start such a line ends PJL and is PCL, as on a PJL
  printer with PCL as its default language (PJL TRM, ch. 4, "Universal
  Exit Language (UEL) Command", p. 4-2).
- `@PJL ENTER LANGUAGE = PCL` (the rest of the command is not
  case-sensitive: PJL TRM ch. 2, "PJL Syntax Rules", p. 2-5) starts PCL
  after its LF. Another language is unavailable: its data is skipped up to the next UEL, as the
  PJL TRM describes for an invalid personality (ch. 4, "ENTER Command",
  p. 4-5).
- Every other PJL command is ignored with a diagnostic; `@PJL` alone is a
  blank line and is ignored silently. An `@PJL` line cut short by an
  escape sequence is dropped with a diagnostic.

## Proprinter commands

`proprinter.{hpp,cpp}`. The IBM 3477 drives the printer on its port as an
IBM Proprinter ([bringup-3477.md](bringup-3477.md), "Printer port"), and
IBM i Host Print Transform sends PCL through the same port. The printer
takes both, with no setting.

### Paper

A Proprinter is a wide-carriage printer on continuous forms: the 4247's
Proprinter III XL emulation has a 13.6 inch print line ("Maximum print
line: 13.6"", IBM 4247 specification sheet), a right margin of "136
(default)" columns at 10 cpi, prints its test on "full-width [14 in.
(355.6 mm)] forms", and Set Initial Conditions chooses 11 or 12 inch forms
(4247 guide, pp. 117-118, 210) (documented). So when the stream starts
speaking Proprinter on a blank page, the printer loads fanfold 14 7/8
inches wide (the common stock with its tractor strips; the virtual1403
project's sample page is that size, observed) and 11 long
(`Printer::kFanfoldPaper`), portrait, with no top or
bottom band: 66 lines at 6 an inch, the 13.6 inch line centred
(hypothesis: where the line sits on the form). A page with marks keeps its
paper; `ESC E` and the UEL load Letter again. The page comes out wider than
tall, so the output tray shows and prints it in landscape. Before this the
stream printed on Letter and a 132-column listing wrapped after 80 columns
(observed, 2026-12-09, `DSPLIB` from OS/400 through a 3477 in 5219
emulation).

`ESC [ F`, which the 3477 sends with the job (`03 00` count, data `03 01
01` for a `*COR` file; `00 00 00` from a 3487 in 4214 emulation), is not in
the 4247 guide's command list; it is ignored (observed, meaning unknown).

### Sources

Facts about the Proprinter are **documented** from IBM's descriptions of
the Personal Printer Data Stream (PPDS):

- *IBM 4247 Printer Model A00 User's Guide*, SA24-4404-02, Appendix D,
  "Personal Printer Data Stream (PPDS)", pp. 185-214 (the "4247 guide").
  It covers the 4202 Proprinter III XL emulation and the `ESC [` commands.
- *IBM 6400 ASCII Programmer's Reference*, S246-0118-00, chapter 2, "IBM
  Proprinter III XL Emulation", pp. 2-1 to 2-66 (the "6400 reference"),
  for parameter ranges.
- IBM support note "List of IBM PPDS and Epson ESC/P Control Codes and
  Escape Sequences" (from the Proprinter II/XL *Guide to Operations*,
  SC31-3711-02), as a cross-check.

No Proprinter X24/XL24 or 4207/4208 reference was found, so the 24-wire
commands `ESC [ \` (vertical units) and `ESC [ g` (24-wire graphics) are
known only by name: they are skipped by their count, not printed. No other
emulator or printer interpreter was consulted.

### How the stream is split

A filter sits in front of the PCL parser. Outside a PCL sequence (and
outside display functions and HP-GL/2) it looks at every `ESC` and the
byte after it:

- a Proprinter command (tables below) is taken with exactly its parameter
  bytes: fixed counts, `ESC C NUL n`, the counted forms (`ESC K/L/Y/Z`,
  `ESC =`, `ESC \`, and every `ESC [ x` with its 16-bit little-endian
  count), and the tab lists `ESC B` / `ESC D` up to their NUL (the 4247
  guide, pp. 200-201, has the list always end at a NUL). No parameter byte
  reaches the page;
- anything else goes to the PCL parser unchanged.

The printer **speaks Proprinter** from the first Proprinter command on, and
**speaks PCL** again after a PCL parameterised sequence (`ESC` followed by
`!`..`/`, except `-`), `ESC E` taken as the PCL reset, UEL, nInit or
power-on. It starts speaking PCL. While it speaks Proprinter, text and
control codes follow the Proprinter's rules (below) instead of PCL's.

### Conflicts

Escapes and controls that both languages define:

| Sequence | PCL | Proprinter | Rule |
| --- | --- | --- | --- |
| `ESC E` | reset | emphasized on | Speaking PCL: the reset. Speaking Proprinter: the reset only when the next two bytes are `ESC` and a PCL parameterised character (`ESC E ESC & l ...`), otherwise emphasized. At the form-feed timeout (`flush()`) a pending `ESC E` is the reset. |
| `ESC Y` | display functions on | 120 dpi graphics, `n1 n2` data | Speaking PCL: display functions. Speaking Proprinter: graphics. |
| `ESC =` | half line feed | character download, `n1 n2` data | Speaking PCL: half line feed. Speaking Proprinter: the download, skipped. |
| `ESC Z` | display functions off | 240 dpi graphics | Always graphics: in PCL `ESC Z` means something only inside display functions, where the filter does not look. |
| `SO`, `SI` | secondary / primary font | double width for the line / condensed | By the language spoken. |
| `ESC 9`, `ESC z` | clear margins, self test | not defined | PCL. |

Reasoning. PCL jobs from Host Print Transform begin with `ESC E` followed
by PCL parameterised sequences (`ESC & l`, `ESC (` ...), and the Proprinter
has no command that starts `ESC &`, `ESC *`, `ESC (`, `ESC )` or `ESC %`,
so the two bytes after `ESC E` tell a PCL job from emphasis without
guessing; the lookahead is needed only while speaking Proprinter. A
terminal's Proprinter stream starts with Proprinter commands (the 3477's
with `ESC [ T`), so it never meets the PCL meanings of `ESC Y` and `ESC =`;
a PCL job reaches them only after its `ESC E` and setup, by then speaking
PCL. The one state kept is the language spoken, and only unambiguous
commands set it. Consequences (hypothesis, by construction): a PCL job that
starts with `ESC E` and plain text right after Proprinter output prints the
text bold instead of resetting; a PCL reset between a terminal's jobs drops
the terminal's Proprinter setup (code page, line spacing), which the 3477
sends only on going on line.

### Page model

The Proprinter feeds continuous forms; here each sheet is one form
(hypotheses unless a source is named):

- A form feed goes to the top of the next form, at the left margin. With
  no form length, or one as long as the text area or longer, that is the
  next sheet: the sheet is ejected, as in PCL, and the cursor goes to the
  first line. Shorter forms follow one another down the sheet from the
  line where `ESC C` was given (on later sheets, from the first line), the
  way continuous forms of that length would pass the print head; a form
  that no longer fits on the sheet ejects it. So the 3477's one-line form
  (`ESC C 1`, then `CR FF` after every line) prints a line per form feed,
  not a sheet. Lines start where PCL's do (top margin 1/2 inch, the first
  base line 3/4 of the line spacing below it).
- Without skip perforation a line feed ejects the sheet when it passes 1/2
  inch above its bottom (PCL's default text length). `ESC C` records the
  form length and ends skip perforation, and changes nothing else: a
  continuous form that crosses its end just goes on (4247 guide, p. 189).
- `ESC N n` (skip perforation) ends the page `n` lines before the end of
  the form or of the sheet, whichever is shorter; `ESC O` and `ESC C` end
  it.
- `ESC 4` (top of form) is ignored: a sheet starts at its top.
- Column 1 is the left edge of PCL's logical page. Tab stops, `ESC X`
  margins and the default stops (9, 17, 25 ...) count single-width columns
  at the current pitch (4247 guide, pp. 187, 201, 205; 6400 reference, pp.
  2-50, 2-61).
- The pitch sets the PCL primary font's pitch and the HMI: 10 cpi, 12 cpi,
  condensed 17.1 cpi (120/7) or, from 12 cpi, 20 cpi (4247 guide, p. 190).
  Double width doubles the HMI and stretches each glyph twice as wide;
  double height stretches it upwards from the base line. Emphasized and
  double strike print with the bold font.
- Automatic line wrap: a character past the right margin goes to the next
  line (4247 guide, p. 214).
- Bit image graphics: each byte a column of 8 dots, the top dot in the
  high bit, 1/72 inch high, at 60 (`ESC K`), 120 (`ESC L`, `ESC Y`) or 240
  (`ESC Z`) columns an inch; `ESC Y` drops a dot beside one in the previous
  column; columns past the right margin are dropped (4247 guide, pp. 203,
  206). The band's top is 25 dots (3/4 of its height) above the base line,
  so bands at `ESC 3 24` spacing join (hypothesis); the cursor moves past
  the graphics.

### Commands

Applied (4247 guide pages unless noted):

| Command | Function | Source |
| --- | --- | --- |
| `CR`, `LF`, `FF`, `BS`, `HT`, `VT` | as in the page model; `CR`, `LF`, `FF`, `VT` end `SO` | pp. 189-190 |
| `SO` / `DC4` | double width to the end of the line / off | pp. 190-191; 6400 p. 2-33 |
| `SI` / `DC2` | condensed / 10 cpi, not condensed | p. 190 |
| `NUL`, `BEL`, `DC1`, `DC3`, `CAN`, `0x7F` | nothing on a page printer | pp. 188-191 |
| `ESC` + one of the controls above | as the control | p. 191 |
| `ESC - n` | underline, odd on (spaces too, drawn as PCL's fixed underline) | p. 196; 6400 p. 2-65 |
| `ESC 0`, `ESC 1` | 1/8, 7/72 inch line spacing | pp. 196-197 |
| `ESC A n`, `ESC 2` | store n/72 inch, then use it (default 1/6 inch) | pp. 197, 200 |
| `ESC 3 n`, `ESC J n` | n/216 inch line spacing; one move of n/216 inch | pp. 197, 202 |
| `ESC ]` | reverse line feed | p. 206 |
| `ESC 5 n` | automatic line feed after CR (1 on) | p. 197 |
| `ESC 6` / `ESC 7` | character set 2 / 1 | pp. 187-188, 198 |
| `ESC :` | 12 cpi | p. 198 |
| `ESC W n` | double width, odd on; ends `SO` | p. 205; 6400 p. 2-31 |
| `ESC E` / `ESC F`, `ESC G` / `ESC H` | emphasized, double strike: bold | p. 201 |
| `ESC B ... NUL`, `ESC D ... NUL`, `ESC R` | vertical (64), horizontal (28) tab stops, ascending; defaults | pp. 200-201, 204 |
| `ESC X l r` | margins in columns, 0 unchanged | p. 205; 6400 p. 2-50 |
| `ESC C n`, `ESC C NUL n`, `ESC N n`, `ESC O` | form length, skip perforation | pp. 200-201, 203 |
| `ESC K/L/Y/Z n1 n2 data` | bit image graphics | pp. 203, 206 |
| `ESC \ n1 n2`, `ESC ^ n` | print the next n bytes / one byte as characters | pp. 206-207 |
| `ESC d n1 n2` / `ESC e n1 n2` | move right / left by n/120 inch (the summary table's letters; the detail pages swap the hex codes) | pp. 193, 207 |
| `ESC [ T 04 00 00 00 hi lo` | code page 437, 850, 860, 863, 865 or 819; others kept, with a diagnostic | p. 211 |
| `ESC [ @ n1 n2 m1 m2 m3 m4` | double height and line feeds (`m3`), double width (`m4`) | p. 208; 6400 p. 2-56 |
| `ESC [ K n1 n2 init id p1 p2` | initial conditions: Proprinter defaults, character set and automatic line feed from `p1`, code page 437 or 850 from `p2` | pp. 209-210 |
| `ESC [ - 02 00 n1 n2` | line scoring: underscore only | p. 207 |

Consumed and ignored with a diagnostic: `ESC EM n` (sheet feeder),
`ESC 4` (top of form), `ESC <` and `ESC U n` (print direction), `ESC I n`
(print mode), `ESC P n` (proportional spacing), `ESC Q n` (deselect: the
printer stays selected), `ESC S n` / `ESC T` (superscript, subscript),
`ESC _ n` (overscore), `ESC x n` (print quality; 6400 p. 2-54),
`ESC = n1 n2 data` (character download), and every other `ESC [ x`
(`ESC [ I` font global, `ESC [ d` print quality, `ESC [ \`, `ESC [ g`).

Characters: code pages 437 and 850 print as PC-8 and PC-850; 860, 863 and
865 have their own tables (`kPc860`, `kPc863`, `kPc865`, codes beyond any
PCL symbol set's); 819 is Latin 1. The power-on code page is 437 (6400
reference, Table 2-1). In character set 1, 0x80..0x9F act as the controls
0x00..0x1F; in set 2 they print, and so do 0x03..0x06 and 0x15 (4247 guide,
pp. 187-188, 198). 0xFF is a space. Hypothesis: 0x9B in set 1 does not
start an escape sequence.

### The 3477's initialisation

The 36 bytes the 3477 sends on going on line (observed) read, by the
sources above: `ESC [ T` code page 850 (a count of 5: `00 00 03 52 00`);
`ESC A 18`, `ESC 2` line spacing 18/72 inch; `ESC [ @` with `m3` = 01,
standard height (no `m4`); `ESC W 1` double width on; `DC2`, `SI` 10 cpi
then condensed; `ESC I 1` print mode (ignored); `ESC C 1` a form one line
long; `ESC 6` character set 2. Its text therefore prints double width and
condensed, 8.57 characters an inch, 1/4 inch apart.

Not settled: `ESC I 1` is "DP" on the 4247 (in both its modes) but "Draft
12 CPI" on the 6400's Proprinter III XL emulation and "12-CPI Fastfont" in
the IBM support note; read that way it would change the pitch. Double width
and a one-line form are unusual for a 132-column printer emulation. A real
Proprinter on a 3477 would settle both.

## Not implemented

HP-GL/2 symbol mode, raster fills and vertical text, Intellifont soft
fonts, floating underline as distinct from fixed, the LaserJet III's own shading and cross-hatch bitmaps, the
printable-area limit (marks are clipped to the logical page, not to the
printer's unprintable border), PJL beyond ENTER LANGUAGE, and paper
handling beyond recording copies.

## Wiring it to a parallel port

- Feed every byte the terminal latches on the port (each STROBE) to
  `write()`. Processing is synchronous, so BUSY needs to cover only the
  call itself; `busy()` is always false.
- nInit asserted: `reset()`. Powering the printer off and on: destroy and
  construct a new `Printer`.
- End of a job: the LaserJet III has no job timeout, so a partial page
  would wait forever. A front end may start a timer on each byte while
  `page_pending()` and call `flush()` when it expires (a convenience, not
  LaserJet III behaviour).
- Pages arrive on the page handler from inside `write()`, `flush()` and
  `reset()`, on the caller's thread. A front end can save them with
  `write_bmp()`.
- Status lines (SELECT, PAPER OUT, nFAULT) have no counterpart in the
  library: the virtual printer is always selected, has paper and no fault.
