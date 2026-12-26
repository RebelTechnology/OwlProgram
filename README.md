# OwlProgram
Dynamically loaded OWL program.

OwlProgram is the patch build environment for the OWL Pedal, OWL Modular, Magus, Wizard and Alchemist products from Rebel Technology. For more details see [www.rebeltech.org](https://www.rebeltech.org), the [community forum](https://community.rebeltech.org), or refer to [www.openwarelab.org](https://www.openwarelab.org/) for documentation.

It is used to build, run and store patches written in Pure Data, FAUST, Max Gen, SOUL, Maximilian and C++.

# Instructions

## Prerequisites
* gcc arm compiler (to make patch binary) [[1]](#ref1)
* FirmwareSender (to make, load and store sysex) [[2]](#ref2)
* emcc (to make web) [[3]](#ref3)
* faust2owl (to compile FAUST patches) [[4]](#ref4)
* The Heavy `hvcc` compiler, version 0.17.3 (to compile PD patches with Heavy) [[5]](#ref5)
* The `pdlang` compiler (to compile PD patches with pdlang) [[10]](#ref10)
* The `soul` compiler (to compile SOUL patches) [[6]](#ref6)
* gcc native compiler (to test locally) [[9]](#ref9)

* On Windows, you'll need a MAKE utility [[7]](#ref7).  You'll also need to point TOOLROOT to your gcc installation directory (`make TOOLROOT=...`, with a trailing slash), using a path string without spaces (such as using 8.3 filenames).

## Preparing the environment
This has been done on Ubuntu 24.04

### Base tools

    $ sudo apt install build-essential
    $ sudo apt install make gcc-arm-none-eabi
    $ git clone https://github.com/pingdynasty/OwlProgram
    $ cd OwlProgram
    $ git submodule init
    $ git submodule update

Either install gcc-arm-none-eabi system-wide and ensure the binaries are in your path, or point TOOLROOT to where arm-none-eabi binaries are installed (on the command line, or in your environment):

    TOOLROOT = /usr/bin/

To compile Pure Data patches with Heavy you need `hvcc` 0.17.3, the Heavy compiler, on your PATH (or set `HVCC` to its path).

    $ sudo apt install pipx
    $ pipx install hvcc==0.17.3

Note: hvcc 0.17.3's OWL generator fails on patches that use the `[r Channel-A]` style receive names, with
`c2owl: unsupported operand type(s) for -: 'NoneType' and 'int'`.

To compile Pure Data patches with pdlang you need the `pdlang` compiler, built with Rust and LLVM 23
(on macOS `brew install rust llvm`; if LLVM is not found, set `LLVM_SYS_231_PREFIX` to its install prefix).

    $ git clone https://github.com/RebelTechnology/pdlang
    $ cd pdlang
    $ cargo build --release

Then put `target/release/pdlang` on your PATH (a symlink to it works), or pass it with `PDLANG_BIN`. The build
includes `pdlang.h` from the checkout's `include` folder; if the binary is not in its checkout, set `PDLANG_INCLUDE`.

To compile patches in native format (e.g. for testing) you will also need the gcc compiler:

    $ sudo apt install gcc

Compile FirmwareSender

FirmwareSender makes it possible to use `load` and `store` make targets, or by invoking FirmwareSender directly to load/store a compiled patch to the device using sysex codes.

    $ sudo apt install libasound2-dev libcurl4-openssl-dev pkg-config
    $ git clone https://github.com/pingdynasty/FirmwareSender
    $ cd FirmwareSender/Builds/Linux
    $ make
    $ cp build/FirmwareSender ../../../OwlProgram/Tools
    $ cd ../../../

## Using the Docker image
A prebuilt build environment (ARM toolchain, emscripten, FAUST, SOUL, hvcc, pdlang with the cyclone and ELSE
externals, and FirmwareSender, with the libraries already built) is published as `ghcr.io/rebeltechnology/owlprogram`. Mount your patch folder as `PatchSource` and 
a folder for the output as `Build`, and name the platform (owl1, owl2 or owl3) as the target:

    $ docker run --rm -v $PWD/MyPatch:/owl/PatchSource -v $PWD/Build:/owl/Build \
        ghcr.io/rebeltechnology/owlprogram make PATCHNAME=TestTone owl2

The patch is written to `Build/owl2/patch.bin`. The image is built for
`linux/amd64`: on an ARM host (such as an Apple Silicon Mac) add `--platform linux/amd64`.

## Make targets
* make owl1, owl2, owl3: build patch binary for that platform
* make web: build Javascript patch, in `Build/web/patch.js`
* make cli: build your patch as a command-line program on the host, `Build/cli/patch` (`Build/cli/patch in.wav out.wav`)
* make test: build and run a unit test (`TEST=...`) on the host, in `Build/test/` (a Debug build; `TEST=...` for an OWL platform builds Release, as a patch is)
* make patch: build patch binary for the default platform, owl2 (or `PLATFORM`)
* make libs: build library archives of every platform (`make libs-owl3`: one platform's)
* make sysex: package binary as sysex, for each platform named (`make owl2 owl3 sysex`), in `Build/<platform>/patch.syx`
* make load: upload patch to attached OWL and run from RAM (`make owl3 load`: the OWL3 binary)
* make store: upload patch to attached OWL and store in FLASH
* make clean: remove intermediary and target files
* make realclean: remove all (library+patch) intermediary and target files
* make size: show binary size metrics and large object summary
* make run: build and run the command-line program (`INPUT=in.wav`; `make native` is `make cli`)
* make sanitize: run your patch on the host with address, leak and undefined behaviour sanitizers (`TEST=...` for a unit test), in `Build/cli-sanitize/` (`Build/test-sanitize/`)
* make sanitize-tests: run all unit tests with sanitizers
* make lint: static analysis of your patch with the clang analyzer and clang-tidy
* make lint-libs: static analysis of OwlProgram's runtime and patch API (owl-dsp is linted in its own repository)
* make cppcheck: static analysis of your patch with [cppcheck](https://cppcheck.sourceforge.io) (optional)
* make cppcheck-libs: the same for OwlProgram's runtime and patch API
* make map: build map file (Build/<platform>/patch.map)
* make as: build assembly file (Build/<platform>/patch.s)
* make help: print target information
* make docs: generate HTML documentation

The platforms are `owl1`, `owl2`, `owl3`, `web`, `cli` and `test`, each a make goal, and a file in `Platforms/`. Several build from one generation of the patch (FAUST, Heavy, Gen, SOUL, Maximilian), and in parallel with `-j`: `make -j owl2 owl3 web` builds `Build/owl2/patch.bin`, `Build/owl3/patch.bin` and `Build/web/patch.js`. `load`, `store`, `size`, `map` and `as` take one OWL platform.

The library archives are built for each platform, in `Libraries/lib/<platform>/` (`<platform>-llvm` with `TOOLCHAIN=llvm`, `-debug` for a `CONFIG=Debug` build) (and `Libraries/lib/web/` for `make web`; `cli` and `test` compile the libraries' sources with the patch), with their objects in its `obj/` folder. Compiling a patch builds its platform's libraries the first time, and rebuilds the parts whose sources changed (e.g. after a `git pull`); `make libs-<platform>` builds them ahead. Switching platform needs no clean: each platform keeps its own. After a compiler change, run `make realclean`, which removes the libraries of every platform.

A patch is built with the libraries listed in `LIBS`, by default `owl-dsp daisysp`: OWL DSP (the `Libraries/owl-dsp`
submodule, [owl-dsp](https://github.com/RebelTechnology/owl-dsp), and the CMSIS-DSP functions it uses on the device) and
DaisySP. The patch API that OWL DSP is used with (`Patch.h`, `PatchParameter`, `Resource`, the screens and
`VoltsPerOctave`) is OwlProgram's own, in `Source/`, and is built with the runtime whatever `LIBS` is.
`OpenWareLibrary.h` includes both: OWL DSP's own umbrella header, `OwlDsp.h`, and the patch API. Each library is described by one makefile,
`Libraries/<name>.mk`, which lists its sources, include directories and preprocessor flags; `Libraries/libraries.mk`
builds each into its own archive, `lib<name>.a`. To build a patch without DaisySP: `make LIBS=owl-dsp patch`.

`OWL_DSP=<dir>` builds with another owl-dsp checkout than the submodule, for instance to try an owl-dsp change before it is merged: `make OWL_DSP=../owl-dsp LIBDIR=$PWD/Libraries/lib/owl3-dev PATCHSOURCE=... owl3`. The builds don't record which checkout they used, so give it its own `LIBDIR` and run `make clean` when switching.

`Libraries/cyclone.mk` and `Libraries/else.mk` add the cyclone and ELSE externals to a pdlang patch, from checkouts of the
pdlang-cyclone and pdlang-else repositories (`cyclone_DIR`, `else_DIR`):

    make PDLANG=Foo PDLANGMODE=pdlang LIBS="owl-dsp daisysp else" else_DIR=<pdlang-else> patch

pdlang.mk compiles the patch with the library's descriptors, builds the library with its repository's Makefile and
pdlang's externals runtime with the pdlang checkout's `externals/build.sh`, and links both (device and native builds).
`make pdlang-libs-owl3 LIBS="owl-dsp daisysp else"` builds the libraries ahead of a patch; the Docker image has them
for every platform.

On the device, OWL DSP's `owlmath.c` takes the place of the C library's float functions `sinf`, `cosf`,
`expf`, `exp2f`, `exp10f`, `powf`, `logf`, `log2f`, `log10f` and of `rand` / `srand`, with OWL's fast table-based
versions, for every call from the patch and its libraries, with or without `-ffast-math`; `owlmath.h` lets them inline.
`basicmaths.h` maps the double-precision names to the same fast float versions with macros, as before.
`make OWLMATH=no` uses the C library's own.

If you don't have emscripten installed, then the web part of `make libs` will fail. You will still be able to compile normal patches, but compiling to Javascript with `make web` will fail.

Make sure to do a `make clean` before compiling a new patch, or add `clean` to your make target (e.g. `make clean patch`), otherwise the previous patch name will be retained.

## Analysis

`make lint` and `make sanitize` need LLVM (see [Building with LLVM](#building-with-llvm)). `make lint` compiles with the clang build flags, so it sees the code as it is built for the device; set `LINT_CHECKS` to choose the clang-tidy checks. `make sanitize` builds the command-line program with clang and runs 1000 blocks of a 220 Hz sine through the patch (`RUN_BLOCKS=n` to change, `INPUT=file.wav` for 16-bit stereo input instead); it stops at the first error. `LEAKS=0` turns leak detection off.

`make cppcheck` needs cppcheck (`brew install cppcheck`, `apt install cppcheck`). It analyses the patch with the build's defines and include paths, and complements `make lint`: it finds out-of-bounds indexes, reads of uninitialised variables and missing returns that clang-tidy's checks leave. `CPPCHECK_ARGS` adds options (`--enable=style`; `--error-exitcode=1` to fail a CI job on a finding), and `CPPCHECK_SUPPRESS` lists the checks left out as noise on this code base.

## Make options
* PATCHSOURCE: patch source directory, default `PatchSource`
* PATCHNAME: specify name of patch, default `Template`
* PATCHCLASS: name of patch class, default `TemplatePatch`
* PATCHFILE: name of main patch file, default `TemplatePatch.hpp`
* PATCHIN: number of input channels, default 2
* PATCHOUT: number of output channels, default 2
* SLOT: user program slot to store patch in, default 0, use with `store`
* TARGET: changes the output prefix, default 'patch'
* PLATFORM: the platform `make patch` (and `load`, `store`, `size`, `map`, `as`) builds for: OWL1, OWL2 (default) or OWL3; `make PLATFORM=OWL3 patch` is `make owl3`
* TOOLCHAIN: `gcc` (default) or `llvm`, see [Building with LLVM](#building-with-llvm)

All files for a patch must be copied to the `PATCHSOURCE` directory. Take care to put only files required by the patch you want to compile here.

If you follow the naming convention above (e.g. `XyzPatch.hpp`) then you don't have to specify `PATCHCLASS` and `PATCHFILE`, they will be deduced from `PATCHNAME`.

Note that when storing user programs, the legacy OwlWare firmware has four user defined patches, numbered 37 to 40. These correspond to slot number 0 to 3. For OpenWare firmwares, the slots are numbered from 1 and up.

## Building C++ patches
First copy all patch files to `PatchSource` folder, then issue the appropriate make command.

Example: Compile and load the TestTone patch, defined in file `PatchSource/TestTonePatch.hpp` as class `TestTonePatch`:
`make PATCHNAME=TestTone load`

Example: Compile and run in browser
`make PATCHNAME=TestTone web`
Then open `Build/web/patch.html`

## Building FAUST patches
To compile and load a FAUST patch
* copy .dsp file and dependencies into `PatchSource`, e.g. `LowShelf.dsp`
* `make FAUST=LowShelf load`

Note: assign OWL parameters with slider metadata: `[OWL:A]`, `[OWL:B]` et c. For example:
```gain = vslider("gain[OWL:C]", 1,0,1,0.1);```. Assign push button with e.g. ```gate = button("gate[OWL:Push]");```

Use `make FAUSTOPTS=soundfile` to build patch with soundfiles support. This allows loading WAV files from OWL's flash storage.

## Building Pure Data patches with Heavy

* put your PD patch file (e.g. `Foo.pd`) and its abstractions into `PatchSource`
* `make HEAVY=Foo load`

`HVCC` sets the hvcc command (default: `hvcc` on the PATH).

## Building Pure Data patches with pdlang

[pdlang](https://github.com/RebelTechnology/pdlang) compiles a PD patch to an object that `PdlangSource/PdlangPatch.cpp`
wraps.

* put your PD patch file (e.g. `Foo.pd`) and its abstractions into `PatchSource`
* `make PDLANG=Foo PDLANG_BIN=<path to pdlang> load` (default: `pdlang` on the PATH)
* `make PDLANG=Foo owl3`, `cli`, `run` and `web` work too: the patch is compiled for the platform's core, the host or wasm32

Options: `PDLANGMODE=hvcc|pdlang|libpd` (default `hvcc`, the fastest on the device; `pdlang` and `libpd` follow
vanilla Pd more closely), and `PDLANGARGS` for extra pdlang options such as `-I <dir>` (abstraction folders).

OWL parameters and buttons are mapped from `@owl` receives and sends, and from `[r Channel-A]` .. `[r Channel-E]`
and `[r Channel-Push]`. MIDI input goes to `[notein]`, `[ctlin]`, `[bendin]`, `[touchin]`, `[polytouchin]` and `[pgmin]`.

A load-time `[soundfiler]` read (`pdlang` and `libpd` mode) loads the OWL resource of that name: a WAV file of
8 or 16 bit PCM or 32 bit float.

## Building Max Gen patches
Requires the `.cpp` and `.h` files of a Gen patch generated by Max Gen.

To compile and load a Gen patch called `Foo`:
* copy `Foo.cpp` and `Foo.h` into `PatchSource`
* `make GEN=Foo load`

Note: use OWL parameters in Gen with parameter names: `A`, `B`, `C`, `D`, `Exp`, and `Push`.

## Building Maximilian patches
Requires your Maximilian code to be in a `.cpp` file.

To compile and load a Maximilian patch called `Foo`:
* copy `Foo.cpp` into `PatchSource`
* `make MAXIMILIAN=Foo load`

Note: use OWL parameters in Maximilian by adding maxiParam objects to your patch.

## Building SOUL patches

* put your SOUL patch file (e.g. 'Foo.soul') into `PatchSource`
* `make SOUL=Foo clean patch`

## Using FirmwareSender

If you prefer to build the patch first and send it later to the device you can
do it like this from the main directory of OwlProgram (this will store in slot 6)

    Tools/FirmwareSender -in ./Build/owl2/patch.bin -out "OWL-MIDI*" -store 6

## Testing Patches

You can also build and test your patches locally, on the host (`make cli`, `make run`, `make test`). This requires a compiler for your computer: gcc (`HOSTROOT` for its folder) or, with `TOOLCHAIN=llvm`, clang; not the arm gcc cross-compiler.
Specify your patch name (and optionally the PATCHSOURCE directory) as usual, but substitute for the `test` target:

* `make PATCHNAME=TestTone clean test`


## Target Platform

Most patches will compile to run on all OWL devices by default. However there are some platform differences, notably the maximum binary size (in kilobytes):

* OWL1 (Legacy OWL Pedal and OWL Modular): 80K
* OWL2 (OWL Pedal mkII, Alchemist, Wizard, Magus, Witch, Lich): 144K
* OWL3 (Genius, Xibeca): 80K or 512K

The target platform is selected with the goal: `make owl1`, `make owl2` or `make owl3`; `make patch` builds for OWL2. This can create patches up to 144K in binary size. Patches over 80K will not run on OWL1 or OWL3 devices.

To verify that a patch will run on all devices you can compile with `make owl1`. Patches over 80K in binary size will then fail with a link error.

Alternatively, to target **exclusively** OWL3 devices you can build with `make owl3`. This will primarily do two things: firstly link the binary against D1 memory allowing patches up to 512K, secondly enable double precision FPU. Both of these features are only available on the Cortex M7 microcontrollers used by OWL3 devices. Patches compiled with this option will not run on OWL1 or OWL2 devices.

Each platform is described by its file in `Platforms/`, `Platforms/<platform>.mk`: CPU and FPU flags, defines and linker script. A new platform is added with a new file, which makes a goal of the same name.

## Building with LLVM

`TOOLCHAIN=llvm` compiles with clang and links with ld.lld instead of arm-none-eabi-gcc. The C and C++ runtime (newlib, libstdc++ and libgcc) still come from the GNU Arm toolchain, so arm-none-eabi-gcc must be installed as well. LLVM 23 or later with lld is needed; on macOS:

    $ brew install llvm lld

LLVM is found from `llvm-config` on your path (`LLVM_CONFIG=llvm-config-23` for a versioned one), else from Homebrew's keg-only llvm (`brew --prefix llvm`); or set `LLVMROOT` to the directory holding clang and the llvm tools (with a trailing slash). Without the llvm tools (Apple's clang alone) the ARM build stops with an error. `TOOLCHAIN` applies to the OWL platforms and to `cli` and `test`:

    $ make realclean
    $ make TOOLCHAIN=llvm LLVMROOT=/usr/lib/llvm-23/bin/ libs patch

The libraries in `Libraries/` are built by one toolchain at a time: run `make realclean` when switching `TOOLCHAIN`.

# Examples

Compile the puredata file owl_hypersaw.pd[[8]](#ref8):

    make HEAVY=owl_hypersaw clean patch

Compile puredata file owl_hypersaw.pd and send to device to be run immediately from RAM:

    make HEAVY=owl_hypersaw clean load

# References
<a name="ref1">[1]</a> https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads

<a name="ref2">[2]</a> https://github.com/pingdynasty/FirmwareSender/releases

<a name="ref3">[3]</a> https://emscripten.org

<a name="ref4">[4]</a> https://faust.grame.fr/

<a name="ref5">[5]</a> https://github.com/Wasted-Audio/hvcc

<a name="ref6">[6]</a> https://github.com/soul-lang/SOUL

<a name="ref7">[7]</a> https://www.msys2.org/

<a name="ref8">[8]</a> https://patch.rebeltech.org/patch/4_saw

<a name="ref9">[9]</a> https://gcc.gnu.org/

<a name="ref10">[10]</a> https://github.com/RebelTechnology/pdlang
