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
