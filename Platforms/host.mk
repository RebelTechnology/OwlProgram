# The host toolset of the cli and test platforms (Platforms/cli.mk, test.mk), which set HARNESS (the program's main,
# around the patch) and HARNESS_NAME (its file in Build/<platform>/) and include this file. The patch and its
# libraries' sources are compiled with the harness into one executable.
# TOOLCHAIN=gcc (default): gcc and g++ from HOSTROOT (a folder with a trailing slash, or empty for the PATH).
# TOOLCHAIN=llvm: clang (Platforms/llvm.mk). SANITIZE=1: clang with AddressSanitizer (and LeakSanitizer) and
# UndefinedBehaviorSanitizer, in Build/<platform>-sanitize/.
ifeq ($(CONFIG),Debug)
CPPFLAGS    ?= -g -O0 -Wall -Wcpp -Wunused-function -DDEBUG -DUSE_FULL_ASSERT
endif

ifeq ($(CONFIG),Release)
CPPFLAGS    ?= -Os -ffast-math
endif

BUILDROOT   ?= .
BUILD       ?= $(BUILDROOT)/Build
PATCHSOURCE ?= $(BUILDROOT)/PatchSource
SOURCE       = $(BUILDROOT)/Source
BUILDSOURCE  = $(BUILD)/Source
TESTPATCHES  = $(BUILDROOT)/TestPatches
# owl-dsp's unit test patches, on OwlProgram's TestPatches/TestPatch.hpp (found first)
DSPTESTPATCHES = $(OWL_DSP)/tests/patches
DSPINC       = $(BUILDROOT)/Libraries/CMSIS/DSP/Include
DSPLIB       = $(BUILDROOT)/Libraries/CMSIS/DSP/Source
CPPFLAGS    += -I$(SOURCE)
CPPFLAGS    += -I$(PATCHSOURCE)
CPPFLAGS    += -I$(BUILDSOURCE)
CPPFLAGS    += -I$(TESTPATCHES)
CPPFLAGS    += -I$(DSPTESTPATCHES)
CPPFLAGS    += -I$(DSPINC)
CPPFLAGS    += -ILibraries
# DaisySP headers use bare size_t, which newer clang no longer provides transitively
CPPFLAGS    += -include stddef.h
CPPFLAGS    += -D__PROGRAM_START=1 # prevent compilation of __cmsis_start function
CPPFLAGS    += "-DPATCHNAME=\"$(PATCHNAME)\""
CXXFLAGS     = -std=gnu++17
LDLIBS       = -lm
LDFLAGS      = -Wl,--gc-sections

# the libraries (LIBS, Libraries/<name>.mk): host builds compile their sources with the patch
LIBTARGET    = native
include $(BUILDROOT)/Libraries/libraries.mk
include $(BUILDROOT)/Source/api.mk

# Tools: the host's own, not the ARM toolchain's TOOLROOT. The host's archiver is ar (no archives are built).
ifdef SANITIZE
TOOLCHAIN    = llvm
endif
GCC_ROOT     = $(HOSTROOT)
GCC_PREFIX   =
GCC_AR       = ar
include $(BUILDROOT)/Platforms/toolchain.mk

# SANITIZE=1: objects kept apart from plain host builds. Alignment is not checked: the 64-bit host aligns 8-byte types
# (pointers) where the 32-bit device does not.
ifdef SANITIZE
SANITIZERS  ?= address,undefined
CPPFLAGS    += -fsanitize=$(SANITIZERS) -fno-sanitize=alignment -fno-sanitize-recover=undefined
CPPFLAGS    += -fno-omit-frame-pointer -g -O1
LEAKS       ?= 1
RUNENV       = ASAN_OPTIONS=detect_leaks=$(LEAKS) UBSAN_OPTIONS=print_stacktrace=1
PLATFORMBUILD ?= $(BUILD)/$(PLATFORM)-sanitize
else
PLATFORMBUILD ?= $(BUILD)/$(PLATFORM)
endif
RUN_BLOCKS  ?= 1
CPPFLAGS    += -DRUN_BLOCKS=$(RUN_BLOCKS)

# Uncomment lines below to build in 32-bit mode
# CPPFLAGS += -ILibraries/CMSIS/Include
# CPPFLAGS += -DARM_MATH_CM0
# CPPFLAGS += -fno-builtin -ffreestanding -m32
# C_SRC += $(DSPLIB)/TransformFunctions/arm_bitreversal.c

C_SRC   += Source/font.c
CPP_SRC += $(addprefix Source/,$(PATCHAPI_SRC))
C_SRC   += $(filter %.c,$(LIBS_SRC))
CPP_SRC += $(filter %.cpp,$(LIBS_SRC))
C_SRC   += $(wildcard $(BUILDSOURCE)/*.c)
CPP_SRC += $(wildcard $(BUILDSOURCE)/*.cpp)
C_SRC   += $(wildcard $(PATCHSOURCE)/*.c)
CPP_SRC += $(wildcard $(PATCHSOURCE)/*.cpp)
ifdef MAXIMILIAN
CPP_SRC := $(filter-out $(PATCHSOURCE)/$(MAXIMILIAN).cpp, $(CPP_SRC))
endif
ifdef PDLANG
# pdlang object for the host (pdlang.mk) and its wrapper from PdlangSource
PDLANGTARGET =
PDLANGOBJ    = $(PLATFORMBUILD)/pdlang_patch.o
CPP_SRC     += $(BUILDROOT)/PdlangSource/PdlangPatch.cpp
CPPFLAGS    += -I$(BUILDROOT)/PdlangSource
endif

OBJS = $(addprefix $(PLATFORMBUILD)/,$(notdir $(C_SRC:.c=.o)))
OBJS += $(addprefix $(PLATFORMBUILD)/,$(notdir $(CPP_SRC:.cpp=.o)))
ifdef PDLANG
OBJS += $(PDLANGOBJ)
endif

# Set up search path
vpath %.c $(sort $(dir $(C_SRC)))
vpath %.cpp $(sort $(dir $(CPP_SRC)))
vpath %.cpp $(SOURCE) $(BUILDSOURCE)
vpath %.c $(SOURCE) $(BUILDSOURCE)

.PHONY: compile libs run header-check

HARNESS_EXE = $(PLATFORMBUILD)/$(HARNESS_NAME)

# the harness compiles the patch in through registerpatch.h and .cpp, which the Makefile writes on every run: the
# executable is rebuilt each time, for the patch (or TEST) of this run
$(HARNESS_EXE): $(HARNESS) $(OBJS) $(BUILD)/registerpatch.h $(BUILD)/registerpatch.cpp
	@$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(HARNESS) -I$(BUILD) $(OBJS) $(PDLANG_EXTLIBS) $(PDLANG_EXTLDFLAGS) -o $@

# no library archives: the libraries' sources are compiled with the patch
libs: ;

$(OBJS): | $(PLATFORMBUILD)
$(PLATFORMBUILD):
	@mkdir -p $@

# compile and generate dependency info
$(PLATFORMBUILD)/%.o: %.c
	@$(CC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@
	@$(CC) -MM -MT"$@" $(CPPFLAGS) $(CFLAGS) $< > $(@:.o=.d)

$(PLATFORMBUILD)/%.o: %.cpp
	@$(CXX) -c $(CPPFLAGS) $(CXXFLAGS) $< -o $@
	@$(CXX) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) $< > $(@:.o=.d)

-include $(OBJS:.o=.d)

ifneq ($(PDLANG)$(filter pdlang-libs,$(MAKECMDGOALS)),)
include $(BUILDROOT)/pdlang.mk
# a patch with pdlang externals links their libraries and the runtime
$(HARNESS_EXE): $(PDLANG_EXTLIBS)
endif

# every owl-dsp and patch API header must compile on its own, whatever is included before it
HEADERS ?= $(wildcard $(owl-dsp_DIR)/src/*.h $(owl-dsp_DIR)/src/*.hpp) $(addprefix $(SOURCE)/,$(PATCHAPI_HEADERS)) $(SOURCE)/custom_dsp.h
# without DaisySP's host -includestdlib.h (Libraries/daisysp.mk), which would hide a header's missing #include
HEADER_CPPFLAGS = $(filter-out $(daisysp_DEFS),$(CPPFLAGS))
header-check:
	@for h in $(HEADERS); do \
		echo "#include \"$$(basename $$h)\"" | $(CXX) $(HEADER_CPPFLAGS) $(CXXFLAGS) -fsyntax-only -x c++ - || { echo "$$h does not compile on its own"; exit 1; }; \
	done
	@echo "$(words $(HEADERS)) headers compile on their own"
