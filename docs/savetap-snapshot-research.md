# Legacy SAVETAP snapshot loader

Research notes, 2026-12-01. The +2A/+3 compatibility concern below is a
hypothesis, not a reproduced bug or a tested fix. This concerns the snapshot
form `SAVETAP "game.tap", start`, not explicit `BASIC`, `CODE`, or `HEADLESS`
blocks. The latter let a project supply its own loader.

## What sjasmplus emits

[`TAP_SaveSnapshot`](../sjasm/io_tape.cpp#L138) writes an autostart BASIC
program. Reading the tokenized `VAL` expressions as numbers, it does this:

```basic
10 CLEAR 24063: CLS: LOAD "" CODE: RANDOMIZE USR 24064
```

The BASIC ROM loads the machine-code stage at `$5E00`. In the
[128K loader listing](../sjasm/io_tape_ldrs.h#L80), that stage loads an optional
screen, then the banked blocks using a table of bank/address/length entries.
It selects the target program's initial bank, then uses the ROM tape reader
at `$0556` to load the final block in fixed RAM. The program's entry address
is placed on the stack as the return address. The banked path also has a
separate loader blob for larger Spectrum devices.

The assembler ships byte arrays with commented assembly listings. Before
changing a blob, assemble the corresponding listing at `$5E00` and compare
it byte for byte with the existing array. That comparison was not done for
this note.

## What the closed issues establish

- [#230: DEVICE for ZX Spectrum +3?](https://github.com/z00m128/sjasmplus/issues/230)
  recommends `ZXSPECTRUM128` for the +3's normal RAM map, not as an exact model
  of the +3 ROM or its reset state. The reporter's SNA crashed in ZEsarUX +3
  mode, but a TAP worked. The issue does not identify the TAP form or whether
  it used bank 7. The maintainer's warning about snapshot-like TAP loading
  in +3 BASIC was explicitly a guess.
- [#173: ZXSPECTRUM128 fake sysvars](https://github.com/z00m128/sjasmplus/issues/173)
  distinguishes the assembly-time `USR 0`-like device state (48K BASIC with
  paging available) from a full 128K BASIC environment. The resolution left
  `BANKM` alone in device initialization and added `RAMTOP = -1` for zeroed
  device memory. That does not settle what a tape loader should do with the
  live ROM's system variables. The issue also records the v1.21.1 fix for
  the malformed BASIC line length: after the fix, an `EI : RET` payload can
  return and show the generated BASIC line without the old editor failure.

## The bank 7 concern

The [128K hardware reference](https://worldofspectrum.org/faq/reference/128kreference.htm)
describes bank 7 as shadow screen RAM and as editor/RAM-disk space on the
128/+2. The +2A/+3 put editor scratch space and +3DOS workspace there.
The [+3 manual, part 27](https://worldofspectrum.org/ZXSpectrum128%2B3Manual/chapter8pt27.html)
identifies an additional dependency: while bit 4 of `FLAGS` is set, the ROM 3
IM 1 handler pages in bank 7 to service the disk-motor ticker. Clearing that
bit suppresses this specific interrupt-time access. It does not preserve the
editor or DOS once the loader overwrites their workspace.

| System variable | Address | Purpose |
| --- | --- | --- |
| `FLAGS` | `$5C3B` (23611) | Bit 4 controls the +3 ROM interrupt behavior above. |
| `BANKM` | `$5B5C` (23388) | Shadow of port `$7FFD`, not the flag to clear. |
| `BANK678` | `$5B67` (23399) | +2A/+3 shadow of port `$1FFD`. |

With the ROM convention `IY = $5C3A`, the instruction would be
`RES 4,(IY+1)`. It depends on `IY` still having that value. `$5B5C` is
`IY-$DE`, outside the signed 8-bit displacement range, and it is not the
right target anyway. An independent version is `LD HL,$5C3B` followed by
`RES 4,(HL)`. See the [+3 system-variable table](https://worldofspectrum.org/ZXSpectrum128%2B3Manual/chapter8pt25.html).

## Design and test ideas for later

- Keep the BASIC stage small. Finish the BASIC `LOAD` before taking over
  paging in machine code. The [+3 manual's tape chapter](https://worldofspectrum.org/ZXSpectrum128%2B3Manual/chapter4.html)
  documents the menu Loader with no disk inserted; from +3 BASIC,
  [`LOAD "t:"`](https://worldofspectrum.org/ZXSpectrum128%2B3Manual/chapter8pt20.html)
  selects tape for subsequent loads. Do not equate menu `48 BASIC` with
  `USR 0`: the loader needs paging to remain available.
- On the +2A/+3 path, consider clearing `FLAGS` bit 4 at the machine-code
  handoff, before using bank 7, with no later return to BASIC or DOS.
  Verify the ROM selection: `$7FFD` bit 4 alone selects the tape ROM on
  128/+2, but on +2A/+3 it is only the low ROM-select bit; `$1FFD` bit 2
  supplies the high bit for ROM 3 in normal paging mode.
- The [current paging helper](../sjasm/io_tape_ldrs.h#L154) forces bit 4 and
  writes `$7FFD` without updating `BANKM`. If using ROM interrupts that rely
  on the shadow, update it consistently with the port write and keep the
  stack in fixed RAM. Don't assume one `DI` covers the load: the
  [ROM tape routine's exit](https://skoolkid.github.io/rom/asm/053F.html)
  executes `EI`. A rewrite should also decide what to do on a failed
  [`LD-BYTES`](https://skoolkid.github.io/rom/asm/0556.html), which reports
  failure with carry clear.
- The local GCC 15 line trace had 49 uncovered lines in the banked writer
  region. Start with a sparse-bank TAP fixture: check the loader block length,
  table entries, payloads, and checksums. The
  [writer](../sjasm/io_tape.cpp#L275) allocates space for the maximum number of
  entries, fills only `count`, and appears to serialize the unused tail as
  well. Verify this before using its output as a golden file; this is a
  separate issue from ROM compatibility.
- For an emulator check, put a sentinel in bank 7, load another bank after
  it, and verify both plus the final mapping at program entry. Try the
  original 128/+2 and +2A/+3, starting with their normal tape loader paths.
  Compare the unmodified loader with any proposed change; also run with tape
  acceleration disabled to exercise the ROM timing and interrupt behavior.
  A byte-for-byte TAP fixture cannot establish that the ROM actually boots it.