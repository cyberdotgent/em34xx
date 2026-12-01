# ROM images

ROM images are **not** part of this repository. Place them in this directory
under the names below; they are listed in `.gitignore`. The emulator verifies
them by SHA-256 and contains no code or data taken from them.

| Model | File | Size | SHA-256 | Status |
| --- | --- | ---: | --- | --- |
| 3486 | `54G0011.bin` | 524288 | `02464470645b15b781d6d1a6259dfbd9d58799f94251468de37ff68a88898a8d` | **Good (bring-up).** The 3486's own firmware level, complete 512 KiB image (see below). Maps at physical `0x80000..0xFFFFF`; holds the reset vector. The 3486 model runs it. |
| 3487 | `54g0010.bin` | 524288 | `7d04a011c1865c8c0745f9d2bb2948964dcd1ab1d0e8e4fa8cbde3d3b93ef51c` | **Good (bring-up).** The complete 512 KiB firmware image, dumped from a 3487 logic module (one chip; see below). Maps at physical `0x80000..0xFFFFF`; holds the reset vector. The 3487 model runs it. |
| 3477 | `95f4171.bin` | 131072 | `3f7fb58aec7505315ff94206c8dc05102e319944bd0bde55092274777fb39fde` | **Good (primary bring-up target).** Maps at physical `0xE0000..0xFFFFF`; holds the reset vector. No invariant address bit. |
| 3477 | `95f4172.bin` | 131072 | `290a58cd5db6543957bdcb2c9e92efefd62a54e37bcd239d41d9bd9cdd6be1d0` | **Good.** Maps at physical `0xC0000..0xDFFFF`. No invariant address bit. |
| 3477-FC | `65f2995.bin` | 131072 | `d5dc45f8e3c632449f17ad1e4dfd37b562aafb1464715bc4ac12df407da381e9` | **Good.** The colour 3477's firmware (variant `3477-FC`). Maps at physical `0xE0000..0xFFFFF`; holds the reset vector. |
| 3477-FC | `65f2996.bin` | 131072 | `92f1c1becaf9e3a14606b8988f835f0a2ddb2ab46f44670586f65ab1b736a940` | **Good.** Maps at physical `0xC0000..0xDFFFF`. |
| 3472 | `09f4604.bin` | 131072 | `05547ffd2d69e0779c7d696fd425c4c60cf7716cd2e8e303dea5628b13d52ac5` | **Good (bring-up).** The 3472 model runs it. Even bytes of a 16-bit interleaved pair; with `09f4605` it maps at physical `0xC0000..0xFFFFF` and holds the reset vector. See below. |
| 3472 | `09f4605.bin` | 131072 | `8bea2740d1931e5879e13b48370640a5bb0076c43c26e435b324a6a6dc7b4bb5` | **Good (bring-up).** Odd bytes of the same pair. |
| 3483 | `06g5525.bin` | 524288 | `da14974c16cb370ff6f505d69d4c2e5f84770bcaeae2ca5d6fda4e69413d23db` | **Good (bring-up).** The 3483 model runs it. The complete 512 KiB image from board position U24 (label `06G5525`; the dump was shared as `U24.bin`). Maps at physical `0x80000..0xFFFFF`; holds the reset vector. See below. |

## Known-bad dumps

These hashes identify dumps that must not be used for bring-up. The emulator
refuses them unless explicitly overridden.

| Model | File | SHA-256 | Problem |
| --- | --- | --- | --- |
| 3486 | (any) | `f5d968694fdb3b6991b219460eb0ce5eec131797a9c0ea928ec61a6a5b9291ef` | The earlier, incomplete dump of `54G0011`: the 3486's 256 KiB mask ROM chip, read as 512 KiB. Not a bad read, but not runnable on its own: segments `8000`, `9000`, `C000` and `D000`, which the firmware calls and checksums, are not in this chip (see below). Superseded by the complete image above. To experiment with it, place it as `54G0011.bin` and pass `--allow-bad-rom`. |

## 3477 placement

Each chip is a byte-wide, linearly ordered image (not an even/odd pair).
Self-referencing far-pointer tables place `95f4172` in segments `C000`/`D000`
and the second half of `95f4171` in `F000`; the reset vector at the top of
`95f4171` jumps to `F000:0000`. Two byte-wide ROMs with contiguous code suggest
an 8-bit CPU bus (8088-class) — a hypothesis to confirm from the board. Neither
image contains any `IN`/`OUT DX` sequences, so the hardware is most likely
memory-mapped.

## 3477 colour unit (`65f2995.bin`, `65f2996.bin`)

A second ROM pair, from a colour 3477, published as `65F2995.bin` and
`65F2996.bin` on
<https://flatpack.microwavepizza.co.uk/tinkering/as400/infowindow.html>;
store them here in lower case. Same placement as the pair above: `65f2995`
holds the reset vector (`E0000`), `65f2996` sits below it (`C0000`). The two
pairs are not interchangeable: each firmware accepts only its own monitor
sense codes (docs/bringup-3477.md), so the monochrome variant `3477-FG` runs
`95f4171/95f4172` and the colour variant `3477-FC` runs this pair.

Verify with:

```sh
sha256sum roms/*.bin
```

## 3486 `54G0011.bin` (complete)

The complete image of the 3486's firmware level `54G0011`, 512 KiB, linear
from physical `80000` like `54g0010.bin` (observed). Stored under the
dumper's file name, with the capital G, so that it does not collide with
the old partial dump's name on a case-sensitive file system; on a
case-insensitive one both names are the same file, and the hash tells
which dump it is.

- Segments `A000`, `B000`, `E000` and `F000` are byte-identical to the
  earlier partial dump; `8000`, `9000`, `C000` and `D000` are new (observed).
- The word sum of the whole image is `619A`, as POST requires (observed);
  the four new segments sum to `85B1`, the value the partial dump's
  analysis predicted for them.
- It names itself `54G0011` at physical `FFF6C` (observed) and is a later
  level than `54g0010`: on the printer port it fixes the absolute
  horizontal move (`docs/printing.md`).

## 3487 `54g0010.bin`

A dump of the single 512 KiB ROM on a 3487 logic module, published with the
dumper's InfoWindow notes (documented: one 512 KiB ROM on the board). The
file name on that page is `54G0010.bin`; store it here in lower case.

- 524288 bytes, eight different 64 KiB blocks, no invariant address bit
  (observed).
- Linear: file offset 0 is physical `80000`. The reset vector at the top
  jumps to `F000:0000` (observed).
- The word sum of the whole image is `619A`, the value POST requires, and
  POST accepts it in emulation (observed).
- The image names itself `54G0010` next to its model table, and carries
  the 3486 and 3487 product names (observed). It is the shared
  3486/3487/3488 firmware at a different level from the 3486's `54G0011`:
  its segments `A000/B000/E000/F000` sum to `BA75`, where `54G0011` sums to
  `DBE9` (observed).

## 3486 `54g0011.bin` analysis

The friend read the sole 3486 ROM as a 27C040 (512 KiB). The file does not
repeat at a size boundary (no bit-18 invariance), so the device is not a
smaller part read with too many address bits. Instead **file-address bit 17
(27C040 pin 30) is exactly invariant** while bit 18 (pin 31) is not:

```
64 KiB file blocks:  0  1  2  3  4  5  6  7
content:             A  B  A  B  C  D  C  D
```

Far-pointer tables inside each block reveal the segment each block was
linked for (a table whose entries point at the table itself or its
neighbouring data):

| File block | Self-referencing segment |
| --- | --- |
| 0 / 2 | `A000` |
| 1 / 3 | `B000` |
| 4 / 6 | `E000` |
| 5 / 7 | `F000` (also holds the reset vector) |

So the ROM is a 512 KiB part mapped at physical `0x80000..0xFFFFF`
(file offset = physical − `0x80000`), and during the read the chip's A17 sat
**high** constantly. We have segments `A000`, `B000`, `E000`, `F000`; the
`8000`, `9000`, `C000` and `D000` blocks are **missing**, even though the
present code holds pointers and far calls into all four of them.

The pattern (pin 30 ignored, pin 31 is a real address line, A17 constantly
high) fits a mask ROM with A17 on **pin 1**, where a 27C040 has Vpp. The
programmer holds Vpp high while reading. This is a hypothesis to check
against the chip's datasheet or marking.

Re-dump options, in order of preference:

1. Lift pin 1 and jumper it to socket pin 30, then read as 27C040. That
   should give the complete, correctly ordered image in one read.
2. Lift pin 1, tie it to GND, and read as 27C040. File blocks 0/1/4/5 would
   then hold the missing `8000/9000/C000/D000` segments, to be merged with
   the current read.

## 3486 `54g0011` re-examined (second dumping session)

Later reads settled the chip itself. Every one of its 32 pins is accounted
for: pin 30 has no effect, pin 31 is an address line (CPU A18), and pins 22
and 24 are enables (lifting either reads all 00 on a reader with
pull-downs). A 27C080 read (1 MiB) is the 512 KiB file twice
(md5 `9e91319c67cdb873a02aff30465c0637`). So the chip is a **256 KiB mask
ROM, completely dumped**: the earlier "A17 stuck high, half missing"
reading of the file was wrong. On the board it is selected only when CPU
A17 = 1, appearing at `A0000-BFFFF` and `E0000-FFFFF`.

The firmware nevertheless calls into `D000`, keeps pointer tables into
`9000`, and its POST checksum covers `8000-FFFF` (target `619A`; this chip
sums to `DBE9`, so the rest must sum to `85B1`). Where those four segments
come from is not settled. The firmware treats them as part of one linked
512 KiB image: it has no loader, decompressor or download path into
`80000-DFFFF` and no presence check, and the referenced data alone is larger
than all the board's SRAM, so battery-backed RAM is ruled out. The leading
hypothesis is a second 256 KiB ROM on a card in J5 (a 50-position
expansion connector), decoded for CPU A17 = 0. That conflicts with the
owner's understanding that J5 was never used and still needs confirming
(see `docs/bringup-3486.md`, "Where the missing half comes from").

## 3472 `09f4604.bin`, `09f4605.bin`

- The two chips are one 16-bit interleaved pair, not byte-wide linear
  images like the 3477's: `09f4604` holds the even bytes, `09f4605` the odd
  bytes (observed: interleaved, the header at offset 0 reads `3472`,
  `09F4604`, `09F4605` in EBCDIC). A 16-bit CPU bus is therefore likely
  (hypothesis; the 3477 is byte-wide).
- Interleaved, the pair is one 256 KiB image at `C0000..FFFFF` (observed):
  data (fonts, setup panels in five languages, character tables) in
  `C000`/`D000`, code in `E000`/`F000`. The four segments sum to
  `1234/5678/9ABC/DEF0` (observed). The reset vector at `FFFF0` is
  `CLI; JMP E000:0FBE` (observed). The trailer near `FF658` reads
  "IBM 3472-FXX (C) COPYRIGHT IBM CORP. 1989 ..." in EBCDIC (observed).
- The first read (64 KiB per chip, SHA-256 `fc15f246...` and `26fa773d...`,
  kept as `*-lowhalf-first-read.bin`) held chip A16 (CPU A17) low and so
  gave only `C0000..DFFFF` (observed: the chips are 128 KiB and those reads
  equal the new A16-low halves byte for byte, so reads are stable). The
  owner re-read each chip in two halves (`04_LOW`/`04_HI`, `05_LOW`/`05_HI`,
  2026-11-26); each file here is the A16-low half followed by the A16-high
  half. Only that order and `09f4604` on the even lane give the four
  segment sums and the reset vector (observed). The owner's own
  interleaved `3472_09f4604_09f4605.bin` is identical to this
  reconstruction (observed).
- The board photo (owner, 2026-11-26) shows only these two ROMs (NEC mask
  ROMs labelled "3472 PROGRAM 09F4604/09F4605", positions ZM3/ZM4), an
  AMD N8086-2 CPU (ZM1), one Toshiba gate array (IBM 09F4534), two NEC
  32 Kx8 SRAMs, two 64 Kx4 DRAMs, and 56.6092 MHz and 45.9600 MHz
  oscillators (observed). The 8086 explains the 16-bit interleave; the
  3477 has the 8-bit N8088-2 (documented, docs/bringup-3477.md).
- Same family and tooling as the 3477 (same checksum scheme, same font
  compression, same setup wording), but a separate build: no long byte runs
  are shared with either 3477 pair, and its text is in 3270 buffer code,
  not EBCDIC (observed).

## 3483 `06g5525.bin`

- 512 KiB, linear at `80000..FFFFF` (observed). The reset vector jumps to
  `C000:8DFC`, not `F000:0000` (observed).
- No single whole-image sum: each 64 KiB segment sums to its own target,
  `1234/5678/9ABC/DEF0` for `8000..B000` and again for `C000..F000`
  (observed).
- The header at offset 0 names `3483` and `06G5525` (observed); the chip
  label confirms `06G5525` as the part number (see below).
- Board (photo, owner, 2026-11-26; observed): FRU 06G5534, planar
  06G5500. U24 is an AMD AM27C400 (4 Mbit, 16-bit-capable EPROM) labelled
  `06G5525`, which confirms the part number. The CPU is U37, an IBM
  39G8873 208-pin ASIC marked "(C) Intel '78 '82" (an 80186-core
  integration, consistent with the code). Memory: two OKI 256 Kx4 DRAMs
  (U20/U21) and two 32 Kx8 SRAMs (U14/U15). It also has a 50-pin
  connector J10 like the 3486's J5, and an empty PLCC socket U16 marked
  "8086SOP-1".
- Not a 3486/3487 variant: it relocates an 80186 peripheral control block
  (`OUT FFFE`), uses devices at `58000`/`58100`/`58400` instead of the
  gate array at `20000`, and shares no code with `54g0010` beyond short
  fragments (observed). The coax adapter at `58100` executes 3270 coax
  commands with hardware address counters, which fits a CUT terminal
  (hypothesis).
