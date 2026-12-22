# Contributing

For people and coding agents alike, writing patches or working on OwlProgram itself.

## What goes where

- `Source/`: the runtime (start-up, linker scripts, heap, `owlhost.cpp`) and the patch API (`Patch`,
  `PatchParameter`, `Resource`, screens).
- `Platforms/<platform>.mk`: one per goal (`owl1`, `owl2`, `owl3`, `web`, `cli`, `test`).
- `Libraries/owl-dsp`: the DSP library, a submodule. Changes to it are made in
  [owl-dsp](https://github.com/RebelTechnology/owl-dsp) (see its `docs/CONTRIBUTING.md`), then pinned here.
- `Libraries/DaisySP`: a submodule, upstream DaisySP. `Libraries/CMSIS`: CMSIS-Core and CMSIS-DSP.
- `FaustSource/`, `GenSource/`, `SoulSource/`, `WebSource/`, `Maximilian/`, `heavy.mk` and friends: the other patch
  languages.
- `TestPatches/`: OwlProgram's own tests and benches. owl-dsp's unit tests are in owl-dsp.

## Lifecycle

- A patch is constructed once (init), before any audio runs. Sample rate and block size (`getSampleRate()`,
  `getBlockSize()`) are known then and don't change. Register parameters and buttons, and allocate, there.
- After that, `processAudio()` runs once per block, in real time, and `buttonChanged()`, `encoderChanged()` and
  `processMidi()` as events arrive, until the patch is unloaded.
- So: size everything at init, and do only bounded work per block.

## Writing code

- No RTTI, no exceptions (the device builds use `-fno-rtti -fno-exceptions`), no STL containers, `std::function` or
  streams.
- Allocate only at init: never in `processAudio()` or the event callbacks. Library classes that own memory have
  `static create()` and `destroy()`; their constructors don't allocate.
- Floats, not doubles: only OWL3 has a double-precision FPU. Write `0.5f`, use `sinf()` or owl-dsp's fast maths.
- Mind the binary size: up to 80K on OWL1, 144K on OWL2, and on OWL3 80K (512K for a `make owl3` build, which runs
  on OWL3 only). `make owl1` checks the tightest limit; `make size` shows what's big.
- Runtime code runs on every device: keep it portable across `Platforms/`, and keep the host interface to
  owl-dsp in `Source/owlhost.cpp`.

## Tests

On the host:

    make check                         # what CI runs: unit tests, header check, test patches (device, web and cli)
    make tests                         # TestPatches/*TestPatch.hpp
    make TEST=VoltsPerOctaveTest test  # one
    make sanitize-tests                # all, with sanitizers
    make PATCHNAME=MyPatch run INPUT=in.wav   # your patch on the host, Build/cli/

`make check` copies FaustSource headers into `TestPatches/FaustTest/`: don't commit them.

On a device, load to RAM rather than store, so nothing on it is replaced:

    make PATCHNAME=MyPatch owl3 load                 # owl1, owl2 or owl3
    make TEST=FloatArrayTest CONFIG=Release owl2 load   # a unit test, owl-dsp's included

A test that passes plays a sine; one that fails plays noise and shows the failed check as the patch's message.
Use `CONFIG=Release` for tests on a device: Debug test builds can overflow patch RAM. Platforms: OWL1 is the
legacy Pedal and Modular, OWL2 the Pedal mkII, Alchemist, Wizard, Magus, Witch and Lich, OWL3 the Genius and Xibeca.

For a change to the runtime, the libraries or the build, build the patches before and after: the audio should be
the same and the sizes no worse, or the PR says why. Give the device results (platform, firmware, sizes) in the PR.

## HISTORY.md

- Newest first, one-line bullets, as already there.
- Add your line to the top section in the PR that makes the change. If the top section is a released version,
  start a new `Unreleased` section above it.
- Say what changed for a patch developer (added, fixed, removed, renamed), not how. Group related small fixes into
  one line. owl-dsp's changes go in owl-dsp's HISTORY.md; here, one line per owl-dsp update is enough.

## Pull requests

- Branch from `master`: `fix/...`, `feature/...`, `perf/...`, `tests/...`, `docs/...`.
- One topic a PR. Commit messages: a one-line summary that names the part changed (`Platforms/arm.mk: ...`), then,
  if needed, a body saying why.
- A change that needs owl-dsp: its owl-dsp PR first, then the submodule update here, pinned to owl-dsp's merged
  commit.
- Before opening: `make check` passes. The PR says what changed, why, and how it was tested.
- PRs are merged with a merge commit, once CI passes and a maintainer approves.

## Releases

Versions are tags `vNN.M` on `master` (e.g. `v25.0`).

1. Release owl-dsp first if it has unreleased changes, then pin its release tag in `Libraries/owl-dsp`.
2. Open a `release/vNN.M` PR that renames the `Unreleased` section of `HISTORY.md` to `vNN.M`, with the pin.
3. Merge it after CI passes.
4. Tag the merge commit and publish a GitHub release with that section as its notes:
   `gh release create vNN.M --target <merge commit> --notes-file <section>`.
   The tag also publishes the Docker image (`:vNN.M`, and `-owl1` to `-owl3`).
