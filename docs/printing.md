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
