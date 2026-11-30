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
  (which is printed too). HP-GL/2 mode (`ESC % # B`): bytes outside escape
  sequences are dropped.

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

Positions are kept in dots (1/300 inch) on the logical page of the current
orientation; `cursor()` returns them.

| Command | Function | Notes |
| --- | --- | --- |
| `ESC & l # A` | page size | 1 Executive, 2 Letter, 3 Legal, 26 A4, 80 Monarch, 81 COM-10, 90 DL, 91 C5; others ignored |
| `ESC & l # O` | orientation | 0 portrait, 1 landscape, 2 reverse portrait, 3 reverse landscape |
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
  diagnostic. Codes 0..31 are characters only in PC-8 and PC-850 (and the
  Proprinter's code pages 860, 863 and 865), and only in transparent data. A code the symbol set has no character for prints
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
| `ESC * r # A` | start: 0 at the left of the logical page, 1 at the cursor |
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

Hypotheses: data without `ESC * r # A` starts raster at the left of the
logical page; any non-raster command or text ends it (as `ESC * r B`); the
cursor ends at the left raster margin. Presentation mode `ESC * r 3 F` is
not implemented (drawn as mode 0, identical in portrait).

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
- `ESC % -12345 X` (Universal Exit Language) resets as `ESC E`. The
  LaserJet III predates PJL; treating UEL as a reset, as later LaserJets
  do, is a choice for hosts that send it. PJL lines after it are not
  recognised and print as text.
- `ESC z` (self test) and other unknown sequences are skipped with a
  diagnostic.

## Proprinter commands

`proprinter.{hpp,cpp}`. The IBM 3477 drives the printer on its port as an
IBM Proprinter ([bringup-3477.md](bringup-3477.md), "Printer port"), and
IBM i Host Print Transform sends PCL through the same port. The printer
takes both, with no setting.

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

- A form feed ejects the sheet, as in PCL; the cursor goes to the first
  line and the left margin. Lines start where PCL's do (top margin 1/2
  inch, the first base line 3/4 of the line spacing below it).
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

HP-GL/2 (beyond skipping it), soft fonts (font and character downloads,
font ID selection and font management), print direction (`ESC & a # P`),
raster presentation mode 3, floating underline as distinct from fixed,
the LaserJet III's own shading and cross-hatch bitmaps, the printable-area
limit (marks are clipped to the logical page, not to the printer's
unprintable border), PJL, and paper handling beyond recording copies.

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
