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
