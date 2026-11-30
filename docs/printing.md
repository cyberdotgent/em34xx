# Printing

A terminal with a printer session prints on the printer attached to its
parallel port: the host sends the print data (SCS) to the terminal's
printer station, the terminal's own firmware turns it into a printer
language, and drives the port. em34xx emulates the port and puts one
printer on it: a LaserJet III that also takes the IBM Proprinter command
set ([pcl.md](pcl.md)), whatever printer type the terminal is set up for.

```
host ──SCS──> controller ──twinax──> terminal firmware ──port──> HostPrinter ──pages──> PageSink
                                    (setup: printer type,        (src/pcl)
                                     address, code page)
```

| Part | Where |
| --- | --- |
| Port registers | the terminal's model, e.g. `src/hw/system_gate_array.*` (3477, 3486/3487) |
| What is plugged in | `ParallelDevice` (`src/machine/peripherals.hpp`), owned by `Application`, kept across machine rebuilds |
| The printer | `HostPrinter` (`src/app/host_printer.*`): every strobed byte to `pcl::Printer`, nINIT resets it; always on line, ready, with paper |
| Pages | `PageSink`; `PageFolder` writes `page-NNNN.bmp` (300 dpi, 8-bit grey) on its own thread |

Printed pages appear when the printer ejects them: on a form feed, a PCL
page eject or a full page. A page still in the printer when the emulator
exits is printed then.

## Developer builds (SDL, headless)

```
--printer-pages DIR     the printer on the port; pages go to DIR as page-NNNN.bmp,
                        numbered on after the highest page already there
--printer-capture FILE  the printer on the port, and its raw input appended to FILE
```

Neither option leaves the port empty: the terminal sees no printer. The
GUI front ends do not use these yet; how they hand pages to the host
(print dialog, queue) is still to be designed.

To print without an IBM i host, use the local controller
([twinax-bridge.md](twinax-bridge.md), "The controller without a host
session"): set the terminal's printer up at address 1 in Offline Setup,
then

```
build/debug/em34xx --model 3477 --nvram 3477.nvram --twinax-host wsc --printer-pages pages
monitor> twinax print 1 job.scs
```

`job.scs` is SCS: EBCDIC text, `15` New Line, `0C` Form Feed.

## Job boundaries (measured on a real host)

Printed pages arrive as a stream; a job is a spooled file. Measured on
2026-11-30 with a TN5250E printer session (RFC 4777, terminal type
IBM-3812-1, no host print transform) to OS/400 V4R4 (slonky), with a probe
that logged every record and answered each with Print Complete (observed):

- Every spooled file arrives as one chain: optionally a 117-byte record,
  a 13-byte setup record (each its own chain, first and last of chain
  set), then the data from a record with first of chain to a 1-byte null
  record with last of chain (RFC 4777 section 11, flags `10`/`08`). A
  large file (`DSPLIB QSYS`, 849 KB, 298 form feeds) was one chain of
  1264 records over 8 s, at most 0.26 s apart.
- Files released together (three held files) arrived 0.02 to 0.6 s
  apart: closer than any usable idle time-out. Timing alone cannot tell
  jobs apart; the last-of-chain record does.
- The writer stops for operator replies before printing: "Load form
  type" (CPA3394) unless started with `FORMTYPE(*ALL *NOMSG)`, and "Verify
  alignment" (CPA4002) for the first file; a printer session receives
  nothing meanwhile (507 s here, until the reply).

So the TN5250 printer session marks the end of each job when its
last-of-chain record has been printed; an idle time-out is only the
fallback where nothing marks jobs (the local controller's `twinax print`).

## Status per terminal

| Terminal | Port | Prints |
| --- | --- | --- |
| 3477-FG | `20030-20031` ([bringup-3477.md](bringup-3477.md), "Printer port") | yes: Display-Printer mode sends IBM Proprinter commands and ASCII text (observed) |
| 3477-FC | same | not tried |
| 3487 | same ([bringup-3486.md](bringup-3486.md), "Printer port") | yes, with printer type LaserJet III: PCL 5 (observed); the other 15 types not tried |
| 3486 | same | not tried |
| 3483, 3472 | not found | no |

Not yet: printer sessions to a host (TN5250, TN3270E), the printer's
status other than ready (busy, paper out, off line), host fonts (the
printer uses its built-in fallback font until a front end passes a
`pcl::FontProvider`).
