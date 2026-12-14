BUILDROOT   ?= .
BUILD       ?= $(BUILDROOT)/Build

ifeq ($(CONFIG),Debug)
CPPFLAGS    ?= -g -Wall -Wcpp -Wunused-function -DDEBUG -DUSE_FULL_ASSERT
ASFLAGS      = -g
endif

ifeq ($(CONFIG),Release)
CPPFLAGS    ?= -O3 -ffast-math -DNDEBUG
endif

# Code Paths
SOURCE       = $(BUILDROOT)/Source
LIBSOURCE    = $(BUILDROOT)/LibSource
BUILDSOURCE  = $(BUILD)/Source
TESTPATCHES  = $(BUILDROOT)/TestPatches
CMSIS        = $(BUILDROOT)/Libraries/CMSIS
DSPLIB       = $(BUILDROOT)/Libraries/CMSIS/DSP/Source

# Tool path
# TOOLROOT ?= Tools/gcc-arm-none-eabi-9-2020-q2-update/bin/

# Tools
# TOOLCHAIN=gcc (default): arm-none-eabi-gcc.
# TOOLCHAIN=llvm: clang and ld.lld from LLVMROOT, with newlib, libstdc++ and
# libgcc from the arm-none-eabi-gcc in TOOLROOT, which must also be installed.
TOOLCHAIN ?= gcc
ifeq ($(TOOLCHAIN),llvm)
ifeq ($(origin LLVMROOT),undefined)
# Homebrew's llvm is keg-only: use it if present, else clang from PATH
LLVMROOT := $(if $(wildcard /opt/homebrew/opt/llvm/bin/clang),/opt/homebrew/opt/llvm/bin/)
endif
CC=$(LLVMROOT)clang
LD=$(LLVMROOT)clang
AR=$(LLVMROOT)llvm-ar
AS=$(LLVMROOT)clang
NM=$(LLVMROOT)llvm-nm
CXX=$(LLVMROOT)clang++
SIZE=$(LLVMROOT)llvm-size
RANLIB=$(LLVMROOT)llvm-ranlib
OBJCOPY=$(LLVMROOT)llvm-objcopy
OBJDUMP=$(LLVMROOT)llvm-objdump
else ifeq ($(TOOLCHAIN),gcc)
CC=$(TOOLROOT)arm-none-eabi-gcc
LD=$(TOOLROOT)arm-none-eabi-gcc
AR=$(TOOLROOT)arm-none-eabi-gcc-ar
AS=$(TOOLROOT)arm-none-eabi-as
NM=$(TOOLROOT)arm-none-eabi-nm
CXX=$(TOOLROOT)arm-none-eabi-g++
SIZE=$(TOOLROOT)arm-none-eabi-size
RANLIB=$(TOOLROOT)arm-none-eabi-ranlib
OBJCOPY=$(TOOLROOT)arm-none-eabi-objcopy
OBJDUMP=$(TOOLROOT)arm-none-eabi-objdump
else
$(error TOOLCHAIN="$(TOOLCHAIN)" not recognized. Known toolchains: gcc, llvm)
endif
GDB=$(TOOLROOT)arm-none-eabi-gdb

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

ifeq ($(PLATFORM),OWL0)
## Flags for F1
ARCH_FLAGS = -mcpu=cortex-m0 -mfloat-abi=soft -msoft-float
DEF_FLAGS = -DSTM32F1XX -DARM_MATH_CM0 -D__FPU_PRESENT=0 -D__FPU_USED=0U
LDSCRIPT    ?= $(BUILDROOT)/Source/owl0.ld
else ifeq ($(PLATFORM),OWL1)
## Flags for F40x
ARCH_FLAGS = -mcpu=cortex-m4 -mfloat-abi=hard -mfpu=fpv4-sp-d16
DEF_FLAGS = -DSTM32F4XX -DARM_MATH_CM4 -D__FPU_PRESENT=1 -D__FPU_USED=1U
LDSCRIPT    ?= $(BUILDROOT)/Source/owl1.ld
else ifeq ($(PLATFORM),OWL2)
## Flags for F42x/F43x
ARCH_FLAGS = -mcpu=cortex-m4 -mfloat-abi=hard -mfpu=fpv4-sp-d16
DEF_FLAGS = -DSTM32F4XX -DARM_MATH_CM4 -D__FPU_PRESENT=1 -D__FPU_USED=1U
LDSCRIPT    ?= $(BUILDROOT)/Source/owl2.ld
else ifeq ($(PLATFORM),OWL3)
## Flags for H7
ARCH_FLAGS = -mcpu=cortex-m7 -mfloat-abi=hard -mfpu=fpv5-d16
DEF_FLAGS = -DSTM32H7XX -DARM_MATH_CM7 -D__FPU_PRESENT=1 -D__FPU_USED=1U
LDSCRIPT    ?= $(BUILDROOT)/Source/owl3.ld
else
$(error PLATFORM="$(PLATFORM)" not recognized. Known platforms: OWL0, OWL1, OWL2, OWL3. See README)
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
LINT_HEADERS ?= LibSource/|Source/|$(PATCHSOURCE)/
ANALYZE       = $(CXX) --analyze -Xanalyzer -analyzer-output=text \
                -Xanalyzer -analyzer-checker=optin.cplusplus.UninitializedObject $(LINT_FLAGS) -o /dev/null
TIDY          = $(LLVMROOT)clang-tidy --quiet -checks='$(LINT_CHECKS)' \
                --header-filter='$(LINT_HEADERS)' --exclude-header-filter='Libraries/'

# source files
PATCH_S_SRC    = $(SOURCE)/startup.s
PATCH_C_SRC    = $(wildcard $(PATCHSOURCE)/*.c)
PATCH_CPP_SRC += $(wildcard $(PATCHSOURCE)/*.cpp)
PATCH_CPP_SRC += PatchProgram.cpp
PATCH_C_SRC   += $(wildcard $(BUILDSOURCE)/*.c)
PATCH_CPP_SRC += $(wildcard $(BUILDSOURCE)/*.cpp)
ifdef USE_PATCH_CONTROLS
# Patch, PatchProcessor and PatchParameter change with this flag, and the libraries are built without
# it: the patch carries its own objects, which the linker takes before the libraries' (a patch with
# boxes that have their own controls, see LibSource/PatchControls.h).
CPPFLAGS    += -DUSE_PATCH_CONTROLS
PATCH_CPP_SRC += $(SOURCE)/Patch.cpp $(SOURCE)/PatchProcessor.cpp $(LIBSOURCE)/PatchParameter.cpp
endif
ifdef MAXIMILIAN
PATCH_CPP_SRC := $(filter-out $(PATCHSOURCE)/$(MAXIMILIAN).cpp, $(PATCH_CPP_SRC))
endif
PATCH_OBJS += $(addprefix $(BUILD)/, $(notdir $(PATCH_S_SRC:.s=.o)))
PATCH_OBJS += $(addprefix $(BUILD)/, $(notdir $(PATCH_C_SRC:.c=.o)))
PATCH_OBJS += $(addprefix $(BUILD)/, $(notdir $(PATCH_CPP_SRC:.cpp=.o)))

# OwlProgram's runtime, libowlprg.a: the patch's entry, memory, messages and the OWL interfaces
C_SRC   += $(SOURCE)/font.c
C_SRC   += $(SOURCE)/heap_5.c
CPP_SRC += $(SOURCE)/Patch.cpp
CPP_SRC += $(SOURCE)/PatchProcessor.cpp
CPP_SRC += $(SOURCE)/main.cpp
CPP_SRC += $(SOURCE)/operators.cpp
CPP_SRC += $(SOURCE)/message.cpp
CPP_SRC += $(SOURCE)/system_tables.cpp

# The libraries and their objects are per platform and toolchain: Libraries/lib/<PLATFORM>/ (gcc) or
# Libraries/lib/<PLATFORM>-llvm/, objects in its obj/
ifeq ($(TOOLCHAIN),gcc)
LIBDIR      ?= $(BUILDROOT)/Libraries/lib/$(PLATFORM)
else
LIBDIR      ?= $(BUILDROOT)/Libraries/lib/$(PLATFORM)-$(TOOLCHAIN)
endif
LIBBUILD     = $(LIBDIR)/obj
OBJS = $(addprefix $(LIBBUILD)/,$(notdir $(C_SRC:.c=.o)))
OBJS += $(addprefix $(LIBBUILD)/,$(notdir $(CPP_SRC:.cpp=.o)))
OBJS += $(addprefix $(LIBBUILD)/,$(notdir $(S_SRC:.S=.o)))

# the libraries (LIBS, Libraries/<name>.mk), each its own archive beside libowlprg.a
LIBTARGET     = arm
LIBARCHIVEDIR = $(LIBDIR)
LIBOBJDIR     = $(LIBBUILD)
include $(BUILDROOT)/Libraries/libraries.mk

OWLLIBS = $(LIBARCHIVES) $(LIBDIR)/libowlprg.a
# the libraries and the runtime call each other
LINKLIBS = -Wl,--start-group $(OWLLIBS) -Wl,--end-group

# Set up search path
vpath %.S $(sort $(dir $(S_SRC)))
vpath %.s $(sort $(dir $(S_SRC) $(PATCH_S_SRC)))
vpath %.c $(sort $(dir $(C_SRC) $(PATCH_C_SRC)))
vpath %.cpp $(sort $(dir $(CPP_SRC) $(PATCH_CPP_SRC)))

.PHONY: libs as map compile size

$(BUILD)/ShortPatchProgram.o: $(SOURCE)/ShortPatchProgram.cpp $(DEPS)
	$(CXX) -c $(CPPFLAGS) $(CXXFLAGS) -I$(BUILD) $(SOURCE)/ShortPatchProgram.cpp -o $@
	$(CXX) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) -I$(BUILD) $(SOURCE)/ShortPatchProgram.cpp > $(@:.o=.d)

$(BUILD)/PatchProgram.o: $(SOURCE)/PatchProgram.cpp $(DEPS)
	$(CXX) -c $(CPPFLAGS) $(CXXFLAGS) -I$(BUILD) $(SOURCE)/PatchProgram.cpp -o $@
	$(CXX) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) -I$(BUILD) $(SOURCE)/PatchProgram.cpp > $(@:.o=.d)

$(LIBDIR)/libowlprg.a: $(OBJS)
	@mkdir -p $(@D)
	@rm -f $@
	$(AR) rcs $@ $^

# a patch links its platform's libraries, (re)building them first when they are missing or out of date
$(BUILD)/$(TARGET).elf: $(PATCH_OBJS) $(LDSCRIPT) $(OWLLIBS) $(LIBS_LINKOBJS)
	@$(LD) $(LDFLAGS) -o $@ $(PATCH_OBJS) $(LIBS_LINKOBJS) $(LDLIBS) $(LINKLIBS) $(LDRUNTIME)

libs: $(OWLLIBS) $(LIBS_LINKOBJS)

as: $(BUILD)/$(TARGET).elf
	@$(OBJDUMP) -S $< > $(BUILD)/$(TARGET).s

map: $(PATCH_OBJS) $(LDSCRIPT) $(OWLLIBS) $(LIBS_LINKOBJS)
	@$(LD) $(LDFLAGS) -Wl,-Map=$(BUILD)/$(TARGET).map $(PATCH_OBJS) $(LIBS_LINKOBJS) $(LDLIBS) $(LINKLIBS) $(LDRUNTIME)

compile: $(BUILD)/$(TARGET).bin

size:
	$(NM) --print-size --size-sort $(BUILD)/$(TARGET).elf | tail -n 20
	$(SIZE) $(BUILD)/$(TARGET).elf
	ls -s $(BUILD)/$(TARGET).bin

# the patch: PatchProgram.cpp includes the patch class, plus the patch's own C++ sources
LINT_PATCH_SRC = $(SOURCE)/PatchProgram.cpp $(wildcard $(PATCHSOURCE)/*.cpp)
LINT_LIB_SRC   = $(filter %.cpp,$(owl-dsp_SRC)) $(filter $(SOURCE)/%,$(CPP_SRC))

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
                     $(addprefix --suppress=,$(CPPCHECK_SUPPRESS)) --suppress='*:*Libraries/*' \
                     --template='{file}:{line}: {severity}: {message} [{id}]' $(CPPCHECK_ARGS)
# cppcheck predefines no compiler: CMSIS stops at #error without __GNUC__, and its core headers (CMSIS/Core/Include,
# the device's registers and intrinsics) at others: a configuration that meets an #error is dropped, with no findings
# the patch (through PatchProgram.cpp, which includes the patch class) and its own sources; the libraries' findings are
# cppcheck-libs'
CPPCHECK_PATCH_SRC = $(SOURCE)/PatchProgram.cpp $(wildcard $(PATCHSOURCE)/*.cpp $(PATCHSOURCE)/*.c)
CPPCHECK_LIB_SRC   = $(LIBSOURCE) $(SOURCE)

CPPCHECK_FOUND     = command -v $(CPPCHECK) > /dev/null || { echo "cppcheck not found (e.g. brew install cppcheck, apt install cppcheck)"; exit 1; }
# the start-up code's pointer arithmetic on linker symbols is meant
CPPCHECK_LIB_SUPPRESS = --suppress='subtractPointers:*Source/main.cpp' --suppress='comparePointers:*Source/sbrk.c' \
                        --suppress='preprocessorErrorDirective:*Source/ShortBuffer.hpp'

cppcheck:
	@$(CPPCHECK_FOUND)
	@$(CPPCHECK) $(CPPCHECK_FLAGS) --language=c++ --suppress='*:*LibSource/*' --suppress='*:*/Source/*' --suppress='*:Source/*' $(CPPCHECK_PATCH_SRC)
cppcheck-libs:
	@$(CPPCHECK_FOUND)
	@$(CPPCHECK) $(CPPCHECK_FLAGS) $(CPPCHECK_LIB_SUPPRESS) $(CPPCHECK_LIB_SRC)

# compile and generate dependency info
$(BUILD)/%.o: %.c
	$(CC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@
	$(CC) -MM -MT"$@" $(CPPFLAGS) $(CFLAGS) $< > $(@:.o=.d)

$(BUILD)/%.o: %.cpp
	$(CXX) -c $(CPPFLAGS) $(CXXFLAGS) $< -o $@
	$(CXX) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) $< > $(@:.o=.d)

$(BUILD)/%.o: %.cc
	$(CXX) -c $(CPPFLAGS) $(CXXFLAGS) $< -o $@
	$(CXX) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) $< > $(@:.o=.d)

$(BUILD)/%.o: %.s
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

$(BUILD)/%.o: %.S
	$(CC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@

$(BUILD)/%.s: %.c
	$(CC) -S $(CPPFLAGS) $(CFLAGS) $< -o $@

$(BUILD)/%.s: %.cpp
	@$(CXX) -S $(CPPFLAGS) $(CXXFLAGS) $< -o $@

$(BUILD)/%.s: %.cc
	@$(CXX) -S $(CPPFLAGS) $(CXXFLAGS) $< -o $@

$(BUILD)/%.bin: $(BUILD)/%.elf
	@$(OBJCOPY) -O binary $< $@

$(BUILD)/%.s: $(BUILD)/%.elf
	@$(OBJDUMP) -S $< > $@

$(BUILD)/%.map: $(BUILD)/%.elf
	@$(OBJDUMP) -S $< > $@

# pull in dependencies
-include $(OBJS:.o=.d) $(SOLO_OBJS:.o=.d) $(MULTI_OBJS:.o=.d)
