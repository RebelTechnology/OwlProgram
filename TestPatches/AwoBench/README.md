# AntialiasedWavetableOscillator bench patches

Device cycle counts for `AntialiasedWavetableOscillator` (`Libraries/owl-dsp/src/WavetableOscillator.h`).
They build against any OwlProgram tree: where the oscillator can share one table set
(`getTables()`), the voices share it; otherwise each voice is built from the wavetable as
the class allows (a private table set each, or a reference to the wavetable on master).

| Patch | Load |
|---|---|
| `AwoFix256`, `AwoFix2048` | 4 voices, a saw of 256 or 2048 samples, at 110 Hz × 1, 5/4, 3/2, 2 |
| `AwoFm256`, `AwoFm2048` | the same, each modulated at audio rate by a triangle at twice its frequency, the increment swinging by ±50% |
| `AwoSweep256`, `AwoSweep2048` | the same, the frequencies set once a block: a 2 s exponential sweep, 30 Hz to 8 kHz, repeating |
| `AwoParts` | one voice at a time, to show where the cycles go (below); needs `AntialiasedWavetable`, so only builds with the shared tables |

The load is in `AwoBench.h`; `AwoBenchPatch.h` wraps it in a patch. `host/AwoHostBench.cpp`
runs the same loads on the host (build line in the file).

## Build

From the OwlProgram root, with the platform as a make goal (OwlProgram from 58a3fa8):

```
make clean owl1 PATCHSOURCE=TestPatches/AwoBench PATCHNAME=AwoFix256
```

or, before 58a3fa8, `make PLATFORM=OWL1 PATCHSOURCE=TestPatches/AwoBench PATCHNAME=AwoFix256 clean patch`.

## Reports

`AwoFix*`, `AwoFm*`, `AwoSweep*` send one debug message every 512 blocks:

```
CYC <mean> <min> <max> heap <bytes> tab <address>
```

cycles per block (DWT, around `processAudio()`) over the 512 blocks; the bytes the bench
allocated in its constructor; the address of the table the first voice reads at its base
frequency (its mip level, or on master the wavetable), which gives the RAM region (on an OWL1, 0x10000000 CCM, 0x2000c000 PATCHRAM, 0x68000000
external SRAM).

`AwoParts` sends one line a second, in turn: `<k>/8 <part> <mean> <min>` (cycles per block
for that part alone), then `7/8 tab256 <address> tab2048 <address>` and `8/8 bs <block>`.
The 256-sample saw's tables (19 kB) are built first, the 2048-sample saw's (67 kB) after
them. Each level is its own allocation, the shortest first, so on an OWL1 the levels played
here should land in internal RAM, and only the longest levels of the 2048-sample set (played
below about 94 Hz) in the external SRAM; the addresses are of the levels played at 110 Hz.
Where the tables are one block (before the levels were allocated apart), the 2048-sample set
lands in the external SRAM. At 110 Hz both sets
play a level with harmonics 1 to 128 in a 2048-sample table, and at 160 Hz both crossfade it
into the next level (1024 samples), so the pairs differ only in the RAM they read.

| Part | What it is |
|---|---|
| `one256`, `one2048` | one level, 110 Hz: the same unless the two sets' levels are in different RAM |
| `fade256`, `fade2048` | a crossfade of two levels, 160 Hz: the second lookup |
| `newinc256` | one level, the increment changed every sample (as audio-rate FM does), so the mip level is chosen every sample |
| `naive256` | `WavetableOscillator` on the 256-sample saw (no interpolation, no band limit): the loop's own cost |
