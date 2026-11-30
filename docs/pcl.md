# PCL 5 printer (`src/pcl`)

`em34xx_pcl` is the virtual printer behind a terminal's parallel port: an
HP LaserJet III, fixed, not configurable. It takes the bytes the terminal
sends to its Centronics port and produces 300 dpi page bitmaps.

The library is standalone: C++17 standard library only, no globals, no
threads, nothing from the rest of the tree (the `layering` test enforces
it, and `em34xx_pcl_tests` links `em34xx_pcl` alone). Namespace `pcl`.

## Sources of behaviour

Facts about the LaserJet III are labelled:

- **documented**: from the *PCL 5 Printer Language Technical Reference
  Manual* (HP, the "PCL 5 TRM") or the *LaserJet III Technical Reference*;
- **hypothesis**: what the code does where the manuals do not settle it,
  to be checked against a real printer.

No other PCL implementation was consulted.

## Parser (`parser.hpp`)

`Parser` splits the byte stream into text bytes and commands, one byte at a
time, so escape sequences may be split across writes in any way.

- Two-character sequences: `ESC` followed by 48..126 (`ESC E`). Documented.
- Parameterised sequences: `ESC`, a parameterised character (33..47), an
  optional group character (96..126), then value fields, each ended by a
  parameter character: lower case continues the sequence (combined
  commands, `ESC & l 66 p 2 A`), upper case ends it. Values have an
  optional sign (kept, it means relative positioning) and decimals. An
  empty value is 0. Documented.
- Data commands take the next *value* bytes as payload: every `W`
  terminator (raster rows, downloads, patterns) and `ESC & p # X`
  (transparent print data), also as a lower-case `w` in the middle of a
  combined sequence. Documented.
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
printer.flush();             // form-feed timeout: eject a marked page
printer.reset();             // nInit / power-on
```

- `write()` interprets synchronously; pages are handed out from inside
  `write()`, `flush()` or `reset()`. `busy()` is always false: the port can
  hold BUSY for the length of a `write()` call and never longer.
- `flush()`: the LaserJet III ejects a partial page after a time without
  data; the caller owns the clock. `page_pending()` tells whether a page
  has marks (worth starting that clock for).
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
| `ESC & l # C` / `# D` | VMI in 1/48 inch / lines per inch | lpi 1, 2, 3, 4, 6, 8, 12, 16, 24, 48 |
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
| `ESC & l # X` | copies | recorded in `Page::copies` |
| `ESC & l # H` | paper source | ejects a marked page |
| `ESC & l # U` / `# Z` | left / top offset registration, decipoints | |
| `ESC & l # S`, `ESC & a # G`, `ESC & l # G`, `ESC & l # T` | duplex, binding side, output bin, job separation | accepted, ignored: the LaserJet III is simplex |

Documented (PCL 5 TRM):

- Logical page offsets from the physical edges: 75 dots left and right
  (60 in landscape) on the US sizes, 71 (59) on the ISO sizes; the logical
  page is the full physical length.
- Defaults: Letter, portrait, 6 lpi, 10 cpi, top margin 1/2 inch, text
  length to 1/2 inch above the bottom (60 lines on Letter), the cursor on
  the first line, 3/4 of the VMI below the top margin.
- Horizontal positions count from the left of the logical page, vertical
  ones from the top margin.
- A line feed that passes the bottom margin (top margin + text length)
  ejects the page when perforation skip is on, otherwise when it passes the
  bottom of the logical page. A form feed always ejects, a blank sheet
  included; `ESC E` and page size, orientation and paper source commands
  eject only a marked page.
- Line termination: 1 = CR is CR LF; 2 = LF and FF are CR LF and CR FF;
  3 = both. Tab stops every 8 columns from the left margin.
- Display functions: control codes and escape sequences are printed, not
  executed; CR is printed and then performs CR LF.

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
  first line, 3/4 VMI below the top margin.
- A repeated orientation command for the current orientation does
  nothing (no eject, no reset of the margins).
- Backspace moves back by the HMI and stops at the left margin.
- Tab past the right margin stops at the right margin.
- Marks are clipped to the logical page.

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
| fixed, pitch nearest 10 | Courier 12 point | typeface 3, pitch 10, height 12 |
| fixed, pitch nearest 12 | Courier 10 point | typeface 3, pitch 12, height 10 |
| fixed, pitch nearest 16.67 | Line Printer 8.5 point | typeface 0, pitch 16.67, height 8.5, upright, medium |
| proportional, typeface 4, 52 or 4148 | Univers, scalable | typeface 4148, height in 1/4 points |
| proportional, any other typeface | CG Times, scalable | typeface 4101 |

Documented (LaserJet III Technical Reference, PCL 5 TRM): the internal
fonts are bitmapped Courier (10 and 12 pitch, medium, bold, italic) and Line
Printer (16.66 pitch, 8.5 point, medium), and scalable CG Times and Univers
(medium, bold, italic, bold italic); spacing and pitch outrank typeface in
selection; the default font is Courier 10 pitch 12 point in Roman-8.

Hypotheses: the nearest pitch wins when no pitch matches exactly; any
positive stroke weight selects bold; unknown proportional typefaces fall to
CG Times.

### Text

- Fixed-pitch characters advance by the HMI; selecting a font (or SI/SO)
  sets the HMI from it (1/pitch, or the width of the space of a
  proportional face). Proportional characters advance by their own width;
  the space advances by the HMI. Documented, except that the space of a
  proportional font uses the HMI (hypothesis).
- `SO` / `SI` print with the secondary / primary font.
- `ESC & k # S` pitch mode (0 = 10, 4 = 12, 2 = 16.67) sets the primary
  pitch.
- `ESC & d # D` / `ESC & d @`: underline on / off. Fixed underline,
  3 dots thick 5 dots below the base line (documented); floating underline
  (`3D`) is drawn the same way (simplification). Spaces are underlined.
- `ESC & p # X`: transparent print data, every byte a character.
- Symbol sets: Roman-8 (`8U`, default), PC-8 (`10U`), PC-850 (`12U`),
  ISO 8859-1 Latin 1 (`0N`), ASCII (`0U`). Others print as Roman-8 with a
  diagnostic. Codes 0..31 are characters only in PC-8 and PC-850, and only
  in transparent data. A code the symbol set has no character for prints
  nothing and does not move the cursor (hypothesis); a character the face
  lacks leaves a blank of its width.
- Soft fonts (`ESC ( s # W`, `ESC ) s # W`, `ESC * c # D/E/F`, `ESC ( # X`)
  are not supported: the payloads are skipped with a diagnostic.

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

Documented (PCL 5 TRM): each row moves the cursor down one raster row; the
seed row for mode 3 is the previous row, whatever mode produced it; a
zero-length row in mode 3 repeats the seed; raster is clipped to the
logical page and the raster width; 1 bits print, 0 bits are white
(painted only with an opaque source). Modes 5 and 9 came after the
LaserJet III and are refused.

Presentation mode (PCL 5 TRM, "Raster Graphics Presentation Mode
Command", pp. 15-9, 15-10, documented): mode 3, the default, prints rows
along the width of the physical page. When the PCL coordinate system is a
quarter turn off portrait (landscape, or a print direction of 90 or 270),
a row runs along +y and the next row follows towards -x, and `ESC * r 0 A`
starts 50 dots in from the top of the logical page. Mode 0 prints in the
coordinate system as it is. How mode 3 combines with a print direction is
not spelled out; the code treats the turned coordinate system like
landscape (hypothesis).

Hypotheses: data without `ESC * r # A` starts raster at the left graphics
margin; any non-raster command or text ends it (as `ESC * r B`); the
cursor ends at the left raster margin.

### Area fill and the print model

| Command | Function |
| --- | --- |
| `ESC * c # A` / `# B` | rectangle width / height in dots |
| `ESC * c # H` / `# V` | rectangle width / height in decipoints |
| `ESC * c # G` | pattern id: shading percent, cross-hatch 1..6, user pattern |
| `ESC * c # P` | fill at the cursor: 0 black, 1 erase, 2 shading, 3 cross-hatch, 4 user pattern, 5 current pattern |
| `ESC * c # W` | define user pattern `# G` (format 0: 8-byte header, rows padded to bytes) |
| `ESC * c # Q` | pattern control: 0 delete all, 1 temporary, 2 current id, 4/5 make temporary/permanent |
| `ESC * v # N` / `# O` | source / pattern transparency (0 transparent, 1 opaque) |
| `ESC * v # T` | current pattern for text, raster and underline (0..4 as above) |
| `ESC * p # R` | pattern reference point at the cursor |

Documented (PCL 5 TRM print model): a black source pixel takes the
pattern's colour; a white pattern pixel leaves the page alone when the
pattern is transparent, paints white when opaque; a white source pixel
paints white only when the source is opaque. A fill uses an all-black
source; erase paints white. The cursor does not move. Shading ids group
into eight levels. `ESC E` deletes temporary patterns.

Not reproduced: the LaserJet III's own shading and cross-hatch bitmaps.
Shading is an 8 x 8 ordered dither at the level's grey; cross-hatch lines
are 2 dots thick every 16 dots. Patterns tile from the reference point in
logical coordinates, turning with the orientation. A text glyph's white
bitmap pixels count as white source (hypothesis). Picture frame commands
(`ESC * c # X/Y/T/K/L`) are ignored with a diagnostic.

## Macros (`ESC & f`)

`ESC & f # Y` sets the macro id; `ESC & f # X` controls: 0 start
definition, 1 stop, 2 execute, 3 call, 4 enable as overlay, 5 disable the
overlay, 6 delete all, 7 delete temporary, 8 delete this id, 9 make
temporary, 10 make permanent.

Documented (PCL 5 TRM): a definition stores the bytes between the start and
the stop command without executing them; execute leaves the macro's
changes to the environment in place, call restores the environment after
it; an overlay runs at the end of every page before it is printed; macros
are temporary until made permanent, and `ESC E` deletes the temporary ones.

Implementation: the stop command is recognised by parsing while
recording, so payloads that contain its bytes do not end a definition; the
recording ends where the stop sequence's `ESC` began. A running macro has
its own parser. Up to three macros run nested (a macro may call two more
levels). The overlay runs as a call and keeps the cursor.

Hypotheses: `ESC E` inside a macro is ignored; no definition starts inside
a running macro; overlay enable is part of the environment (so `ESC E`
disables it).

## HP-GL/2 and job control

- `ESC % # B` enters HP-GL/2: not implemented. The plot is skipped with a
  diagnostic until `ESC % # A` (back to PCL) or `ESC E`; other escape
  sequences inside it are ignored.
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

## Not implemented

HP-GL/2 (beyond skipping it), soft fonts (font and character downloads,
font ID selection and font management), floating underline as distinct from fixed,
the LaserJet III's own shading and cross-hatch bitmaps, the printable-area
limit (marks are clipped to the logical page, not to the printer's
unprintable border), PJL beyond ENTER LANGUAGE, and paper handling beyond recording copies.

## Wiring it to a parallel port

- Feed every byte the terminal latches on the port (each STROBE) to
  `write()`. Processing is synchronous, so BUSY needs to cover only the
  call itself; `busy()` is always false.
- nInit asserted: `reset()`. Powering the printer off and on: destroy and
  construct a new `Printer`.
- Form-feed timeout: while `page_pending()`, start a timer on each byte;
  when it expires without data, call `flush()`.
- Pages arrive on the page handler from inside `write()`, `flush()` and
  `reset()`, on the caller's thread. A front end can save them with
  `write_bmp()`.
- Status lines (SELECT, PAPER OUT, nFAULT) have no counterpart in the
  library: the virtual printer is always selected, has paper and no fault.
