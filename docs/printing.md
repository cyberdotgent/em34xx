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
--printer-tray DIR      the printer on the port; its jobs kept in an output tray in DIR
                        (raw bytes and job.toml per job; docs/output-tray.md)
--printer-capture FILE  the printer on the port, and its raw input appended to FILE
```

None of them leaves the port empty: the terminal sees no printer. The GUI
front ends keep jobs in an output tray per profile and print them through
the host's print dialog ([output-tray.md](output-tray.md)). Proprinter
output is on continuous forms, 14 7/8 inches wide, shown on plain, green
bar or blue bar listing paper; each printer session's paper and host fonts
are its Printer Settings in the profile (output-tray.md, "Paper" and
"Fonts").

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

- Setup records and the alignment sample (three records, before the
  writer asks to verify alignment) are chains of one record each (first
  and last of chain). A spooled file's data is the chain whose last record
  is not also its first.

So a spooled file ends with a last-of-chain record that is not also first
of chain (`tn5250::PrintRecord::ends_spooled_file`). Timing is no use; the
local controller's `twinax print` treats each queued file as one job.

## TN5250 printer sessions

A printer station of the TN5250 bridge (`--twinax-host tn5250`, or a
profile's printer session) has its own printer session to the host
(`tn5250/printer_client.hpp`, RFC 4777 sections 8-11): terminal type
IBM-3812-1, the station's device name (DEVNAME), message queue QSYSOPR,
no host print transform (the terminal formats SCS itself), font 11,
automatic cut sheet feed (`IBMFORMFEED=A`, what a LaserJet with a paper
tray is). With continuous forms (`C`) OS/400 starts every spooled file
with Set Print Setup "tractor feed" (`2B D2 04 4C 00 02`), and a 3477
emulating a 5219 stops on it for good, as it does for manual feed (`01`);
"no change" (`00`) and automatic cut sheet (`03`) print (observed, local
controller). The operator action a real 3477 would wait for there is not
known. It opens once the controller has found the printer on
the cable. The host answers with a startup response: `I902` started, or
an error code (e.g. `8902` device not available), which ends the session.
A device name the host still holds for an earlier session is refused by
closing the connection.

The controller (`wsc::PrinterStationPort`) works as a real one does:

- A print record is acknowledged (Print Complete) once it is in the
  controller's buffer (up to 64 KB); the host then sends the next. The
  record that ends a spooled file is acknowledged only once the file is
  printed, so the host hears about a printer error for that file.
- The printer gets the buffered stream in full chunks (256 bytes per
  Write Data / Activate Write), only while its receive buffers are not full
  (poll byte 2 bit `20`). Record boundaries mean nothing to it, and a short
  transfer of its own can upset it (observed: a 3487 stops after the host's
  13-byte setup record sent alone). A short chunk goes only at the end of a
  spooled file or after 200 ms (emulated) without new records.
- A chunk follows the previous one no sooner than 100 ms later (emulated,
  `WscTiming::printer_settle_ns`). Observed on the 3487: the firmware
  clears busy at once after each chunk but raises "receive buffers full"
  about 47 ms after the chunk that fills its two buffers; chunks sent 8 ms
  apart overwrote each other, and a 11 KB listing lost everything between
  its second and its last chunk. The printer itself takes seconds per
  chunk, so the wait costs nothing.
- Nothing past the end of a spooled file goes to the printer before the
  printer reports it printed (print complete, bit `10`, after being off).
  Then the bridge tells the application (`BridgeOptions::print_job_end`),
  which ends the job at the printer: a partly printed page comes out, so no
  job shares a sheet with the next.
- A printer that reports invalid SCS (bit `80` invalid control code, `40`
  invalid parameter) stops until a Clear or Reset [doc PAI 3.5.1.1.2.1].
  The controller drops what it has not sent, sends Clear, and the rest of
  the spooled file is dropped. The host is told with a printer negative
  response in place of Print Complete (error indicator, sense `10050228`
  invalid print command or `10050229` invalid print parameter [doc FR 13,
  table 13-26]), answering the file's last record, or the next record if
  that has not come yet. The job ends when the cleared printer reports
  print complete. Observed on the 3487 (local controller): `34 C0 FF`
  (horizontal move to column 255) gives `40`, an unknown control or `2B`
  command gives `80`; Clear resets both and the next job prints. Both are
  what the 5250 manual describes for its printers [doc 5250 FR pp. 2-41,
  2-45, 2-48; see below]. OS/400
  V5R2 holds the file with CPF3475 "Writer ... encountered invalid print
  data" and prints the next (observed, 2026-12-09; see "Against the 5494
  Functions Reference" for the RFC's other codes).

- The printer's Cancel (poll byte 2 bit `08`) ends the spooled file the
  same way: the controller clears the printer, drops the rest of the file,
  and answers its last record (or the next one) with sense `08110200`, or
  `08110201` when the printer was in an error state (not ready, end of
  forms, graphic check) [doc FR 13, table 13-26; RFC 4777 section 11
  lists only `08110200`].
  OS/400 V5R2 takes either as the printer's Cancel key: CPF3377 "Writer
  ... stopped printing file ... Cancel on device", the file is held, the
  writer goes on (observed, 2026-12-09, bit `08` forced in a test build).
  That the printer needs a Clear after it is a hypothesis, and so is
  whether any terminal raises the bit: the 3477 as a 5219 does not for
  any printer condition, nor for Shift+Print on its keyboard (observed).
  Only invalid SCS holds back further data; a printer that went on
  showing Cancel after the Clear is still sent the next file, so it
  cannot stop the station for good. A second Cancel while the rest of the
  file is being dropped is not answered again.

  A Cancel with no spooled file under way clears the printer and tells
  the host nothing. What the controller still holds of a chain of one
  record is dropped with it: the host has had that record answered, and
  the rest would reach the cleared printer starting in the middle. On
  OS/400 V5R2 such chains were setup data of 13, 117 or 134 bytes, never
  a spooled file (observed, 2026-12-09); that a spooled file never comes
  as one record is a hypothesis.
- A printer that needs its operator is reported at once, not as the answer
  to a record: graphic check (`01`), end of forms (`02`) or not ready (`04`)
  as Intervention Required with `C9 00 03 02 26`, `50` or `51`, and the end
  of it as Printer now ready, `C9 00 00 00 02` (RFC 4777 section 11; the
  5494's SIGNAL `000302xx` and `00000002` [doc FR 13, table 13-22]). The
  codes are the 3812's the RFC lists; one state is reported at a time,
  graphic check first [hypothesis]. A new printer session hears of a
  printer still waiting. OS/400 V5R2 answers end of forms with CPI4020
  "End of forms or forms jam on device ..." (no reply needed) and does not
  stop sending: the controller acknowledges records into its buffer until
  that is full, and the printer takes the rest when it is ready again
  (observed, 2026-12-09, below).

What the printer's condition does (the monitor's `printer` command, a 3477
set to 5219, local controller and OS/400 V5R2 over TN5250, observed
2026-12-09; a 3487 set to LaserJet III reports the same on the local
controller, with Printer Emulation 5256 or 3812-SCS, observed the same
day, docs/bringup-3486.md):

| Printer | Terminal's poll byte 2 | Host |
| --- | --- | --- |
| out of paper, idle | `12` (end of forms) | CPI4020 |
| out of paper while printing | `22`, then `02` (end of forms; buffers full) | CPI4020; records go on into the controller's buffer, then wait |
| off line, or in error | no bit: `00` while a job waits, `10` idle | nothing; the job waits at the terminal |
| ready again | `10` once the job is printed | Printer now ready sent; the job finishes |

A paper-out in the middle of `DSPLIB QSYS` (1498 records, 1 MB of
Proprinter output) lost nothing: the listing resumed where it stopped and
ended with its end-of-listing line. The 3477 shows nothing on its screen
for any printer condition. Not ready (`04`) and graphic check (`01`) have
not been seen from a terminal.

On the host the writer waits for operator replies ("Load form type",
"Verify alignment") before the first file; start it with
`STRPRTWTR DEV(...) FORMTYPE(*ALL *NOMSG)`.

Observed on OS/400 V4R4 (2026-11-30): a 3487 set up for LaserJet III printed
two held spooled files (`DSPSYSVAL QDATE`, `QTIME`) as separate jobs, each
on its own page, with the host's SCS formatted by the terminal as PCL. On
2026-12-01, with the chunk pacing above, `DSPLIB QGPL` (4 sheets, the
first the writer's alignment sample) printed complete; before, the same
listing lost data and stopped the printer with invalid SCS. The same day a
3477 emulating a 5219 printed `DSPSYSVAL QDATE` over TN5250, with
automatic cut sheet feed.

## Against the 5494 Functions Reference

Chapter 18 of the 5494 Functions Reference (SC30-3533-04, "Printer Data
Streams") has the controller pass SCS to the printer without parsing it,
and answer a failure with a negative response on the normal flow [doc FR
18]. The bridge does both: it re-cuts the stream into chunks and holds it
at a spooled file's end, but changes no byte, and a printer error answers
a print record with the error indicator.

- **Sense codes for invalid SCS: the manual's are the right ones.** RFC
  4777 section 11 gives `08110228` (invalid print command) and `08110229`
  (invalid print parameter). The Functions Reference lists them as
  `10050228` "SCS command not valid" and `10050229` "SCS parameter not
  valid" [doc FR 13, table 13-26], where `0811 02xx` is the printer's
  Cancel key; the RFC refers to the manual for these codes [doc RFC 4777
  section 11, note 3]. OS/400 V5R2
  over TN5250 (observed, 2026-12-09, invalid parameter forced in a test
  build):
  - `10050229`: CPF3475 "Writer ... encountered invalid print data", the
    file held, the writer prints the next file.
  - `08110229`: CPA5201 "Hardware failure on device ...", device
    response code `08110229`; the writer ends abnormally, and a writer
    started later holds the unfinished file with CPF3475. CPA5201's list
    of device response codes has neither code (observed, V5R2 message
    text).
  - An unknown code (`10050201`) ends the writer the same way.

  The bridge sends `1005 0228/0229`, and `0811 0200/0201` for Cancel.
- **Device and cable errors** (`081C 02xx`, printer malfunction, power
  transition, buffer overrun [doc FR 13, table 13-25]) have no place in a
  TN5250 printer session: when the printer leaves the cable the bridge
  ends the session, and opens it again when the printer returns.
- **IPDS** is out of scope. The 5494 watches an IPDS stream for READ
  MULTIPLE STATUS (`0047 0100`) and RESET MULTIPLE STATUS (`0047 0000`)
  and turns the printer's status byte `60` into `10050260` [doc FR 18];
  em34xx's printer session is IBM-3812-1 with no host print transform, and
  the terminals' printer types (5256, 4214-2, 5219/3812) are SCS printers.

### The 5250 Functions Reference (1987)

The *IBM 5250 Information Display System Functions Reference Manual*,
SA21-9247-6 (March 1987; "5250 FR" above), is the same manual for the
5251 Model 12 and 5294 controllers on SDLC/SNA, with SCS for the 5219,
5224, 5225 and 5256 (bitsavers, `pdf/ibm/5250_5251/`). It agrees with the
5494 manual and with what OS/400 V5R2 does:

- **Sense codes.** `1005 02 28` "Invalid SNA SCS command" and `1005 02 29`
  "Invalid SNA SCS parameter" are printer data stream errors; `0811 02 00`
  and `0811 02 01` are "Break": Cancel from the printer while not in, and
  while in, an error state [doc 5250 FR pp. 2-133, 2-134]. These are the codes the
  bridge sends, from a manual older than the RFC.
- **Invalid SCS.** A control code (`00`-`3F`) the printer does not know
  sets invalid SCS control character status; an unknown parameter sets
  invalid SCS parameter [doc 5250 FR pp. 2-41, 2-45]. An absolute
  horizontal move (`34 C0 nn`) past the maximum print position is an
  invalid parameter; `nn` = `00` is a no-op [doc 5250 FR p. 2-48]. The
  3487's `40` for `34 C0 FF` and `80` for an unknown control match.
- **Operator errors.** For an error the operator can fix (end of forms)
  the controller sends a SIGNAL, and another when it is fixed, and the
  chain goes on; one the operator cannot fix ends with Cancel and the
  negative response [doc 5250 FR pp. 1-12, 1-26]. The bridge's
  Intervention Required, Printer now ready and Cancel are the TN5250 form
  of the same protocol.
- **BEL** (`2F`) lets everything before it print, then stops printing
  with the Attention light on and reports the printer unavailable, until
  the operator acts [doc 5250 FR p. 2-43]. Not tried on a terminal: see
  Open.

Set Print Setup (`2B D2 04 4C`), the command a 3477 as a 5219 stops on
for tractor feed, is not in this manual; its only `2B D2` command is Set
Character Distance (`2B D2 04 29`) for the 5224 and 5225.

## Status per terminal

| Terminal | Port | Prints |
| --- | --- | --- |
| 3477-FG | `20030-20031` ([bringup-3477.md](bringup-3477.md), "Printer port") | yes: Display-Printer mode sends IBM Proprinter commands and ASCII text (observed); from IBM i over TN5250 as a 5219, on wide fanfold paper |
| 3477-FC | same | not tried |
| 3487 | same ([bringup-3486.md](bringup-3486.md), "Printer port") | yes, with printer type LaserJet III: PCL 5 (observed), also from IBM i over TN5250; the other printer types are not supported (one printer, README.md "Roadmap") |
| 3486 | same | yes, with printer type LaserJet III: PCL 5 from IBM i over TN5250 (observed, firmware `54G0011`); columns line up with Characters per inch at System |
| 3483, 3472 | not found | no |

Open:

- Wide lines do not fit. The 3487's pitch comes from its own printer
  setup (Online Setup, Setup printer, "Characters per inch": System, 5, 6,
  8.5, 10, 12, 17, PS). Set up for LaserJet III from an all-zero setup
  image it starts at 4 lines and 8.5 characters an inch, quality System
  (observed), and prints with `ESC &k14H`, so a 132-column `DSPLIB` listing
  is clipped at the right; set to 12 it sends `ESC &k10H ESC (s12H` and
  most of the line fits (observed, 2026-12-01). Set to System it follows
  the host's pitch (13.3 an inch for the landscape `DSPLIB` listing, 10 for
  the test job below) and the whole line fits (observed, 2026-12-01). The 3477
  (Proprinter) prints on 14 7/8-inch fanfold paper, as the wide-carriage
  printers it drives did, and a 132-column listing fits on the line
  (observed, 2026-12-09).
- Columns of that listing do not line up on the 3487, and this is the
  firmware's own behaviour, not an emulation fault (2026-12-01). The host
  places columns with absolute moves (`34 C0 nn`). The 3487 (LaserJet III,
  printer emulation left at its default) turns them into one of two things:
  - **Spaces** (observed with the local controller at 8.5 and at 12
    characters an inch, and with the host's `DSPLIB` at 12): it always sends
    `nn - 1` spaces, wherever the line already is. Test jobs: `A`, `AAAAA`
    and `AAAAAAAAA` each followed by `34 C0 15` and `X` all get 20 spaces;
    `7A`, move to 11, `BBB`, move to 21 gets 10 spaces and then 20. The NUL
    after a field changes nothing (same output with and without it; a NUL
    inside text is dropped), a relative move (`34 C8 05`) gives 5 spaces,
    and literal spaces pass through. Traced in the emulated firmware
    (observed): the absolute move is handled by the routine that moves to
    the next tab stop, with the target column put in as a temporary stop.
    That routine works out the right distance from the current position,
    but in this mode it ignores it and emits spaces counting from column 1
    to the target. The count depends only on the move's parameter, which
    arrives correctly, so no hardware or timing the emulation provides can
    change it. Traced in `54g0010` (the 3487 image).
    The 3486's own level `54G0011` changed this (observed, 2026-12-01:
    the same test job on the 3487 hardware model with `54G0011`): it uses
    spaces only when the line is still at its start with nothing pending,
    and otherwise relative moves that count from where the text ended
    (`ESC &a+1296H`, `+1008H`, `+720H` after 2, 6 and 10 characters to
    column 21; `7A`/`BBB` get `+576H` and `+504H`). Relative moves (`34
    C8`) and literal spaces come out as before. It assumes 72 decipoints a
    column (10 an inch) while the text prints at the setup's 12, so the
    columns still drift by 12 decipoints a character; with "Characters per
    inch" at System the text prints at 10 too and they line up (observed,
    2026-12-01, on the 3486 model). A bug fixed
    between the two levels, as far as this path goes.
  - **Relative PCL moves** `ESC &a+nH` (observed with `DSPLIB` from OS/400,
    which also selected page orientation 3): another firmware mode, chosen
    by the job's page setup. It does count from the current position
    (`QBASE` + 378, `QBATCH` + 324 decipoints, 7 and 6 columns to column
    16), but at 54 decipoints a column (13.3 an inch) while the text is
    printed at the setup's pitch (`ESC &k14H`, 84 decipoints), so columns
    still drift. The 54 is the host's pitch: with the printer setup's
    Characters per inch (and Lines per inch) at **System**, both levels
    print with the host's 13.3 an inch (`ESC (s13H ESC &k9H`, 54
    decipoints), the moves match the text, and the listing's columns line up
    (observed, 2026-12-01, the same `DSPLIB QGPL` from OS/400 on the 3486
    with `54G0011` and on the 3487 with `54g0010`). So in this mode the
    drift comes from a fixed pitch in the setup, not from the firmware level.

  Comparison of the two levels on the 3486/3487 hardware model, same setup
  (System), same host (observed, 2026-12-01):

  | | `54g0010` (3487) | `54G0011` (3486) |
  | --- | --- | --- |
  | Test job, absolute moves (`34 C0`) | `nn - 1` spaces: columns wrong | relative moves at the host's pitch (`ESC &k12H`, 72 decipoints): every `X` in column 21, `BBB` in column 11 |
  | `DSPLIB QGPL`, landscape (orientation 3) | columns line up | columns line up |
  | Page number in the listing's heading | missing (`Page` with nothing after it, on every page) | printed (`Page 1`, `2`, `3`) |
  | Page start | left offset 216, one line | left offset 360, four lines |

  With a fixed 8.5 an inch in the setup, both levels misplace the columns
  of the landscape listing alike.

  The 3477 (Proprinter output, 5219 emulation) places the same test jobs
  correctly: relative moves `ESC d` of 216, 168 and 120 (1/120 inch, 10 an
  inch) for the three field lengths above (observed).
- The 3477 set to 4214 reports invalid parameter on the host's 117-byte
  setup record; the controller clears it, but the host is told the file
  failed. Which command it rejects is not known yet; set to 5219 it prints.
- TN3270E printer sessions; the emulated printer's status other than ready
  (busy, paper out, off line: the controller reports them, but
  `HostPrinter` never raises them unless the monitor's `printer` command
  says so); what the 3486 reports for each printer condition (the 3477 and
  the 3487 tried; the complete 3486 image was not at hand); what the
  3487's 3812-SCS emulation changes (nothing, for plain listings);
  whether any terminal raises Cancel, not ready or graphic check; what a
  terminal does with BEL (`2F`) in SCS, and what it reports; host
  fonts for the live printer: the output tray's
  preview and printing use the host's fonts in all three GUIs, but pages
  rendered while printing (`--printer-pages`) use the built-in fallback.
