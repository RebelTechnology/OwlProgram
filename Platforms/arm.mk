BUILDROOT   ?= .
BUILD       ?= $(BUILDROOT)/Build

# A TEST for an OWL is built as a patch is, Release, unless CONFIG is given: at -O0 most unit tests overflow PATCHRAM
ifeq ($(CONFIG_DEFAULT)$(if $(TEST),1),11)
  override CONFIG := Release
endif

ifeq ($(CONFIG),Debug)
CPPFLAGS    ?= -g -Wall -Wcpp -Wunused-function -DDEBUG -DUSE_FULL_ASSERT
ASFLAGS      = -g
endif

ifeq ($(CONFIG),Release)
CPPFLAGS    ?= -O3 -ffast-math -DNDEBUG
endif

# Code Paths
SOURCE       = $(BUILDROOT)/Source
BUILDSOURCE  = $(BUILD)/Source
# the platform's objects and binary: Build/<platform>/. The generated sources (Build/Source) and registerpatch.* in
# Build/ are the same for every platform, so one generation serves several platforms' builds (make owl2 owl3)
PLATFORMBUILD ?= $(BUILD)/$(PLATFORM)
TESTPATCHES  = $(BUILDROOT)/TestPatches
# owl-dsp's unit test patches, on OwlProgram's TestPatches/TestPatch.hpp (found first)
DSPTESTPATCHES = $(OWL_DSP)/tests/patches
CMSIS        = $(BUILDROOT)/Libraries/CMSIS
DSPLIB       = $(BUILDROOT)/Libraries/CMSIS/DSP/Source

# The ARM toolset of the OWL platforms (Platforms/owl1.mk, ...), which set ARCH_FLAGS, DEF_FLAGS and LDSCRIPT and
# include this file. TOOLCHAIN=gcc (default): arm-none-eabi-gcc from TOOLROOT (a folder with a trailing slash, or
# empty for the PATH). TOOLCHAIN=llvm: clang and ld.lld (Platforms/llvm.mk), with newlib, libstdc++ and libgcc from
# the arm-none-eabi-gcc in TOOLROOT, which must also be installed.
GCC_ROOT     = $(TOOLROOT)
GCC_PREFIX   = arm-none-eabi-
include $(BUILDROOT)/Platforms/toolchain.mk
ifeq ($(TOOLCHAIN),llvm)
$(LLVM_FOUND)
GDB          = $(TOOLROOT)arm-none-eabi-gdb
endif

# Compilation Flags
LDLIBS   = -lm
LDFLAGS  = -Wl,--gc-sections
LDFLAGS += -fpic
LDFLAGS += -fpie
LDFLAGS += -flto
CXXFLAGS = -fno-rtti
CXXFLAGS += -fno-exceptions
ifdef HEAVY
# Generated Heavy sources (mainline hvcc): force the scalar path. HvUtils.h only
# forces HV_SIMD_NONE=1 if some HV_SIMD_* macro is already truthy; otherwise it
# auto-detects from __ARM_NEON__/__SSE__ and leaves the scalar helpers out,
# breaking the Cortex-M build (hv_shl_i/hv_rint_f undeclared). Define it =1.
# NB: do NOT define __unix__ here — on ARM it skews HvUtils' host detection.
CPPFLAGS    += -DHV_SIMD_NONE=1
CPPFLAGS    += -DHV_BARE_METAL # no OS: skip HvUtils' platform detection warning
endif
ifdef FAUST
ifneq (,$(findstring soundfile,$(FAUSTOPTS)))
CPPFLAGS    += -DSOUNDFILE
endif
endif


ARCH_FLAGS += -mthumb
ifeq ($(TOOLCHAIN),gcc)
ARCH_FLAGS += -fsingle-precision-constant
endif
DEF_FLAGS += "-DPATCHNAME=\"$(PATCHNAME)\""
# DEF_FLAGS = -DSTM32F745xx -DARM_MATH_CM7 -D__FPU_PRESENT=1 -D__FPU_USED=1U
INC_FLAGS = -I$(BUILDROOT)/Libraries -I$(PERIPH_FILE)/inc -I$(SOURCE)
INC_FLAGS += -I$(CMSIS)/Include -I$(CMSIS)/Core/Include
CPPFLAGS += $(ARCH_FLAGS) $(INC_FLAGS) $(DEF_FLAGS)
CPPFLAGS += -D__PROGRAM_START=1 # prevent compilation of __cmsis_start function
CFLAGS   += -std=gnu11
CXXFLAGS += -std=gnu++17
LDFLAGS  += -T$(LDSCRIPT) $(ARCH_FLAGS)
CPPFLAGS += -I$(PATCHSOURCE)
CPPFLAGS += -I$(BUILDSOURCE)
CPPFLAGS += -I$(TESTPATCHES)
CPPFLAGS += -I$(DSPTESTPATCHES)
CPPFLAGS += -DARM_CORTEX
CPPFLAGS += -DEXTERNAL_SRAM
# GCC 13: -ffreestanding forces __STDC_HOSTED__=0, which makes libstdc++'s
# bits/requires_hosted.h hard-error on <cmath>/<algorithm> (and pull the tr1
# special-function templates referencing the absent std::__throw_domain_error).
# Neither -D_GLIBCXX_HOSTED=1 nor -fhosted override it. Dropping -ffreestanding
# is safe: -nostdlib -nostartfiles still produce the freestanding binary the
# linker needs; -ffreestanding only set __STDC_HOSTED__ and main()
# special-casing, neither of which this RAM-resident patch relies on.
# No -fno-builtin: it stopped GCC expanding fminf / fmaxf / floorf / fabsf /
# sqrtf and friends to single FPU instructions (vminnm, vrintm, vsqrt, ...),
# leaving calls into newlib. No -mtune: -mcpu already tunes for each platform.
CPPFLAGS += -nostdlib -nostartfiles
CPPFLAGS += -fpic
CPPFLAGS += -fpie
CPPFLAGS += -fdata-sections
CPPFLAGS += -ffunction-sections
CPPFLAGS += -fno-omit-frame-pointer
CPPFLAGS += -flto
# GCC 13: the tr1 special-function math templates reference
# std::__throw_domain_error, absent under -fno-exceptions. Disable the C++
# special math functions so <cmath> does not pull them in.
CPPFLAGS += -D_GLIBCXX_USE_STD_SPEC_FUNCS=0
# CPPFLAGS += -mlong-calls
# CPPFLAGS += -mpic-data-is-text-relative

ifeq ($(TOOLCHAIN),llvm)
# The GNU Arm toolchain's C and C++ runtime for this platform's multilib
GCC          = $(TOOLROOT)arm-none-eabi-gcc
GCC_SYSROOT := $(shell $(GCC) -print-sysroot)
GCC_VERSION := $(shell $(GCC) -dumpversion)
GCC_MULTILIB := $(shell $(GCC) $(ARCH_FLAGS) -print-multi-directory)
GCC_LIBDIR  := $(dir $(shell $(GCC) $(ARCH_FLAGS) -print-libgcc-file-name))
GCC_CXXINC   = $(GCC_SYSROOT)/include/c++/$(GCC_VERSION)
# arm-none-eabi-gcc's ABI: enums as small as their values (as in newlib and the firmware)
LLVM_FLAGS   = --target=arm-none-eabi -fshort-enums
CPPFLAGS    += $(LLVM_FLAGS)
# libstdc++ (C++ only), clang's builtin headers, then newlib: libstdc++ and clang
# include_next the newlib headers, so newlib must come last
CPPFLAGS    += -nostdlibinc
CPPFLAGS    += -cxx-isystem $(GCC_CXXINC) -cxx-isystem $(GCC_CXXINC)/arm-none-eabi/$(GCC_MULTILIB)
CPPFLAGS    += -cxx-isystem $(GCC_CXXINC)/backward
CPPFLAGS    += -idirafter $(GCC_SYSROOT)/include
# -nostdlib / -nostartfiles only matter when linking
CPPFLAGS    += -Wno-unused-command-line-argument
# what arm-none-eabi-gcc links by default: crt and libc / libm / libgcc
LDFLAGS     += $(LLVM_FLAGS) -fuse-ld=lld -nostdlib
LDFLAGS     += -L$(GCC_SYSROOT)/lib/$(GCC_MULTILIB) -L$(GCC_LIBDIR)
LDFLAGS     += $(GCC_LIBDIR)crti.o $(GCC_LIBDIR)crtbegin.o
LDRUNTIME    = -Wl,--start-group -lm -lc -lgcc -Wl,--end-group
LDRUNTIME   += $(GCC_LIBDIR)crtend.o $(GCC_LIBDIR)crtn.o
endif

# make lint / lint-libs: clang static analyzer and clang-tidy, with the build's own flags
LINT_FLAGS    = $(filter-out -flto,$(CPPFLAGS)) $(CXXFLAGS) -I$(BUILD)
LINT_CHECKS  ?= -*,bugprone-*,-bugprone-easily-swappable-parameters,-bugprone-narrowing-conversions,\
-bugprone-implicit-widening-of-multiplication-result,-bugprone-reserved-identifier,-bugprone-macro-parentheses,\
-bugprone-signed-bitwise,-bugprone-switch-missing-default-case,performance-*,-performance-no-int-to-ptr,\
-bugprone-suspicious-include,-bugprone-multi-level-implicit-pointer-conversion,\
misc-redundant-expression,misc-misplaced-const,cert-oop54-cpp
LINT_HEADERS ?= Source/|$(PATCHSOURCE)/
ANALYZE       = $(CXX) --analyze -Xanalyzer -analyzer-output=text \
                -Xanalyzer -analyzer-checker=optin.cplusplus.UninitializedObject $(LINT_FLAGS) -o /dev/null
TIDY          = $(LLVMROOT)clang-tidy --quiet -checks='$(LINT_CHECKS)' \
                --header-filter='$(LINT_HEADERS)' --exclude-header-filter='Libraries/(CMSIS|DaisySP|lib|owl-dsp)/|^$(abspath $(OWL_DSP))/'

# source files
PATCH_S_SRC    = $(SOURCE)/startup.s
PATCH_C_SRC    = $(wildcard $(PATCHSOURCE)/*.c)
PATCH_CPP_SRC += $(wildcard $(PATCHSOURCE)/*.cpp)
PATCH_CPP_SRC += PatchProgram.cpp
PATCH_C_SRC   += $(wildcard $(BUILDSOURCE)/*.c)
PATCH_CPP_SRC += $(wildcard $(BUILDSOURCE)/*.cpp)
ifdef MAXIMILIAN
PATCH_CPP_SRC := $(filter-out $(PATCHSOURCE)/$(MAXIMILIAN).cpp, $(PATCH_CPP_SRC))
endif
# pdlang's target for this platform (pdlang.mk: the patch object and the externals libraries, make pdlang-libs-<platform>)
PDLANGTARGET   = thumbv7em-none-eabihf
PDLANGCPU      = $(ARCH_CPU)
ifdef PDLANG
# pdlang object (pdlang.mk) and its wrapper from PdlangSource
PDLANGOBJ      = $(PLATFORMBUILD)/pdlang_patch.o
PATCH_CPP_SRC += $(BUILDROOT)/PdlangSource/PdlangPatch.cpp
CPPFLAGS      += -I$(BUILDROOT)/PdlangSource
PATCH_OBJS    += $(PDLANGOBJ)
endif
PATCH_OBJS += $(addprefix $(PLATFORMBUILD)/, $(notdir $(PATCH_S_SRC:.s=.o)))
PATCH_OBJS += $(addprefix $(PLATFORMBUILD)/, $(notdir $(PATCH_C_SRC:.c=.o)))
PATCH_OBJS += $(addprefix $(PLATFORMBUILD)/, $(notdir $(PATCH_CPP_SRC:.cpp=.o)))

# OwlProgram's runtime, libowlprg.a: the patch's entry, memory, messages and the OWL interfaces
C_SRC   += $(SOURCE)/font.c
C_SRC   += $(SOURCE)/heap_5.c
C_SRC   += $(SOURCE)/basicmaths.c
CPP_SRC += $(SOURCE)/Patch.cpp
CPP_SRC += $(SOURCE)/PatchProcessor.cpp
CPP_SRC += $(SOURCE)/main.cpp
CPP_SRC += $(SOURCE)/operators.cpp
CPP_SRC += $(SOURCE)/owlhost.cpp
CPP_SRC += $(SOURCE)/system_tables.cpp
# the patch API (Patch.h, PatchParameter, Resource, screens, VoltsPerOctave)
CPP_SRC += $(addprefix $(SOURCE)/,$(PATCHAPI_SRC))

# The libraries and their objects are per platform, toolchain and configuration: Libraries/lib/<platform>/ (gcc,
# Release), with -llvm for TOOLCHAIN=llvm and -debug for CONFIG=Debug, objects in its obj/. A Debug
# build never writes the libraries a Release build links.
LIBDIR      ?= $(BUILDROOT)/Libraries/lib/$(PLATFORM)$(if $(filter-out gcc,$(TOOLCHAIN)),-$(TOOLCHAIN))$(if $(filter Debug,$(CONFIG)),-debug)
LIBBUILD     = $(LIBDIR)/obj
OBJS = $(addprefix $(LIBBUILD)/,$(notdir $(C_SRC:.c=.o)))
OBJS += $(addprefix $(LIBBUILD)/,$(notdir $(CPP_SRC:.cpp=.o)))
OBJS += $(addprefix $(LIBBUILD)/,$(notdir $(S_SRC:.S=.o)))

# the libraries (LIBS, Libraries/<name>.mk), each its own archive beside libowlprg.a
LIBTARGET     = arm
LIBARCHIVEDIR = $(LIBDIR)
LIBOBJDIR     = $(LIBBUILD)
include $(BUILDROOT)/Libraries/libraries.mk
include $(BUILDROOT)/Source/api.mk

OWLLIBS = $(LIBARCHIVES) $(LIBDIR)/libowlprg.a
# the libraries and the runtime call each other
LINKLIBS = -Wl,--start-group $(OWLLIBS) $(PDLANG_EXTLIBS) -Wl,--end-group

# Set up search path
vpath %.S $(sort $(dir $(S_SRC)))
vpath %.s $(sort $(dir $(S_SRC) $(PATCH_S_SRC)))
vpath %.c $(sort $(dir $(C_SRC) $(PATCH_C_SRC)))
vpath %.cpp $(sort $(dir $(CPP_SRC) $(PATCH_CPP_SRC)))

.PHONY: libs as map compile size

$(PLATFORMBUILD)/ShortPatchProgram.o: $(SOURCE)/ShortPatchProgram.cpp $(DEPS)
	$(CXX) -c $(CPPFLAGS) $(CXXFLAGS) -I$(BUILD) $(SOURCE)/ShortPatchProgram.cpp -o $@
	$(CXX) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) -I$(BUILD) $(SOURCE)/ShortPatchProgram.cpp > $(@:.o=.d)

# startup.s .includes the patch name, which the Makefile writes to $(BUILD)/Source/progname.s on every run
$(PLATFORMBUILD)/startup.o: $(BUILD)/Source/progname.s

$(PLATFORMBUILD)/PatchProgram.o: $(SOURCE)/PatchProgram.cpp $(DEPS)
	$(CXX) -c $(CPPFLAGS) $(CXXFLAGS) -I$(BUILD) $(SOURCE)/PatchProgram.cpp -o $@
	$(CXX) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) -I$(BUILD) $(SOURCE)/PatchProgram.cpp > $(@:.o=.d)

$(LIBDIR)/libowlprg.a: $(OBJS)
	@mkdir -p $(@D)
	@rm -f $@
	$(AR) rcs $@ $^

# a patch links its platform's libraries, (re)building them first when they are missing or out of date
$(PLATFORMBUILD)/$(TARGET).elf: $(PATCH_OBJS) $(LDSCRIPT) $(OWLLIBS) $(LIBS_LINKOBJS)
	@$(LD) $(LDFLAGS) -o $@ $(PATCH_OBJS) $(LIBS_LINKOBJS) $(LDLIBS) $(LINKLIBS) $(LDRUNTIME)

libs: $(OWLLIBS) $(LIBS_LINKOBJS)

$(PATCH_OBJS): | $(PLATFORMBUILD)
$(PLATFORMBUILD):
	@mkdir -p $@

as: $(PLATFORMBUILD)/$(TARGET).elf
	@$(OBJDUMP) -S $< > $(PLATFORMBUILD)/$(TARGET).s

map: $(PATCH_OBJS) $(LDSCRIPT) $(OWLLIBS) $(LIBS_LINKOBJS)
	@$(LD) $(LDFLAGS) -Wl,-Map=$(PLATFORMBUILD)/$(TARGET).map $(PATCH_OBJS) $(LIBS_LINKOBJS) $(LDLIBS) $(LINKLIBS) $(LDRUNTIME)

compile: $(PLATFORMBUILD)/$(TARGET).bin
	@echo Built $(PATCHNAME) for $(PLATFORM) in $<

size:
	$(NM) --print-size --size-sort $(PLATFORMBUILD)/$(TARGET).elf | tail -n 20
	$(SIZE) $(PLATFORMBUILD)/$(TARGET).elf
	ls -s $(PLATFORMBUILD)/$(TARGET).bin

# the patch: PatchProgram.cpp includes the patch class, plus the patch's own C++ sources
LINT_PATCH_SRC = $(SOURCE)/PatchProgram.cpp $(wildcard $(PATCHSOURCE)/*.cpp)
# OwlProgram's runtime and patch API; owl-dsp, DaisySP and CMSIS are linted in their own repositories
LINT_LIB_SRC   = $(filter $(SOURCE)/%,$(CPP_SRC))

lint lint-libs: LINT_SRC = $(if $(filter lint-libs,$@),$(LINT_LIB_SRC),$(LINT_PATCH_SRC))
lint lint-libs:
ifneq ($(TOOLCHAIN),llvm)
	$(error lint needs TOOLCHAIN=llvm)
endif
	@for f in $(LINT_SRC); do $(ANALYZE) $$f 2>&1 | grep -v "warnings\? generated" || true; done
	@$(TIDY) $(LINT_SRC) -- --driver-mode=g++ $(LINT_FLAGS) 2>&1 | grep -v "warnings\? generated\|^Suppressed\|^Use -header-filter\|^Use -system-headers" || true

# make cppcheck / cppcheck-libs: cppcheck (optional, https://cppcheck.sourceforge.io) with the build's defines and include
# paths. Its checks complement clang-tidy's: out-of-bounds indexes from loop conditions, uninitialised reads, missing
# returns. CPPCHECK_SUPPRESS: checks left out by default, as noise on this code base (members set outside constructors,
# bit casts in the fast maths, the Rule of Three, shadowed base methods). CPPCHECK_ARGS: more options, e.g.
# --enable=style or --error-exitcode=1.
CPPCHECK          ?= cppcheck
CPPCHECK_SUPPRESS ?= missingIncludeSystem missingInclude uninitMemberVar duplInheritedMember noCopyConstructor \
                     noOperatorEq dangerousTypeCast invalidPointerCast
CPPCHECK_FLAGS     = -q --std=c++17 --enable=warning,performance,portability --inline-suppr -j 8 \
                     --platform=arm32-wchar_t4 -D__GNUC__=14 -D__arm__ $(filter-out %/CMSIS/Core/Include,$(filter -D% -I%,$(CPPFLAGS))) -I$(BUILD) \
                     $(addprefix --suppress=,$(CPPCHECK_SUPPRESS)) --suppress='*:*Libraries/CMSIS/*' --suppress='*:*Libraries/DaisySP/*' \
                     --suppress='*:*Libraries/owl-dsp/*' --suppress='*:$(OWL_DSP)/*' \
                     --template='{file}:{line}: {severity}: {message} [{id}]' $(CPPCHECK_ARGS)
# cppcheck predefines no compiler: CMSIS stops at #error without __GNUC__, and its core headers (CMSIS/Core/Include,
# the device's registers and intrinsics) at others: a configuration that meets an #error is dropped, with no findings
# the patch (through PatchProgram.cpp, which includes the patch class) and its own sources; the runtime's and the patch
# API's findings are cppcheck-libs'
CPPCHECK_PATCH_SRC = $(SOURCE)/PatchProgram.cpp $(wildcard $(PATCHSOURCE)/*.cpp $(PATCHSOURCE)/*.c)
CPPCHECK_LIB_SRC   = $(SOURCE)

CPPCHECK_FOUND     = command -v $(CPPCHECK) > /dev/null || { echo "cppcheck not found (e.g. brew install cppcheck, apt install cppcheck)"; exit 1; }
# the start-up code's pointer arithmetic on linker symbols is meant
CPPCHECK_LIB_SUPPRESS = --suppress='subtractPointers:*Source/main.cpp' --suppress='comparePointers:*Source/sbrk.c' \
                        --suppress='preprocessorErrorDirective:*Source/ShortBuffer.hpp'

cppcheck:
	@$(CPPCHECK_FOUND)
	@$(CPPCHECK) $(CPPCHECK_FLAGS) --language=c++ --suppress='*:*/Source/*' --suppress='*:Source/*' $(CPPCHECK_PATCH_SRC)
cppcheck-libs:
	@$(CPPCHECK_FOUND)
	@$(CPPCHECK) $(CPPCHECK_FLAGS) $(CPPCHECK_LIB_SUPPRESS) $(CPPCHECK_LIB_SRC)

# compile and generate dependency info
$(PLATFORMBUILD)/%.o: %.c
	$(CC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@
	$(CC) -MM -MT"$@" $(CPPFLAGS) $(CFLAGS) $< > $(@:.o=.d)

$(PLATFORMBUILD)/%.o: %.cpp
	$(CXX) -c $(CPPFLAGS) $(CXXFLAGS) $< -o $@
	$(CXX) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) $< > $(@:.o=.d)

$(PLATFORMBUILD)/%.o: %.cc
	$(CXX) -c $(CPPFLAGS) $(CXXFLAGS) $< -o $@
	$(CXX) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) $< > $(@:.o=.d)

$(PLATFORMBUILD)/%.o: %.s
	$(CC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@

# the libraries' objects
$(LIBBUILD)/%.o: %.c | $(LIBBUILD)
	$(CC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@
	$(CC) -MM -MT"$@" $(CPPFLAGS) $(CFLAGS) $< > $(@:.o=.d)

$(LIBBUILD)/%.o: %.cpp | $(LIBBUILD)
	$(CXX) -c $(CPPFLAGS) $(CXXFLAGS) $< -o $@
	$(CXX) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) $< > $(@:.o=.d)

$(LIBBUILD)/%.o: %.S | $(LIBBUILD)
	$(CC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@

$(LIBBUILD):
	@mkdir -p $@

$(PLATFORMBUILD)/%.o: %.S
	$(CC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@

$(PLATFORMBUILD)/%.s: %.c
	$(CC) -S $(CPPFLAGS) $(CFLAGS) $< -o $@

$(PLATFORMBUILD)/%.s: %.cpp
	@$(CXX) -S $(CPPFLAGS) $(CXXFLAGS) $< -o $@

$(PLATFORMBUILD)/%.s: %.cc
	@$(CXX) -S $(CPPFLAGS) $(CXXFLAGS) $< -o $@

$(PLATFORMBUILD)/%.bin: $(PLATFORMBUILD)/%.elf
	@$(OBJCOPY) -O binary $< $@

$(PLATFORMBUILD)/%.s: $(PLATFORMBUILD)/%.elf
	@$(OBJDUMP) -S $< > $@

$(PLATFORMBUILD)/%.map: $(PLATFORMBUILD)/%.elf
	@$(OBJDUMP) -S $< > $@

# pull in dependencies
-include $(OBJS:.o=.d) $(PATCH_OBJS:.o=.d) $(SOLO_OBJS:.o=.d) $(MULTI_OBJS:.o=.d)

ifneq ($(PDLANG)$(filter pdlang-libs,$(MAKECMDGOALS)),)
include $(BUILDROOT)/pdlang.mk
# a patch with pdlang externals links their libraries
$(PLATFORMBUILD)/$(TARGET).elf: $(PDLANG_EXTLIBS)
endif
