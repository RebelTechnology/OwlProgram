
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
LIBSOURCE    = $(BUILDROOT)/LibSource
BUILDSOURCE  = $(BUILD)/Source
TESTPATCHES  = $(BUILDROOT)/TestPatches
DSPINC       = $(BUILDROOT)/Libraries/CMSIS/DSP/Include
DSPLIB       = $(BUILDROOT)/Libraries/CMSIS/DSP/Source
CPPFLAGS    += -I$(SOURCE)
CPPFLAGS    += -I$(PATCHSOURCE)
CPPFLAGS    += -I$(BUILDSOURCE)
CPPFLAGS    += -I$(TESTPATCHES)
CPPFLAGS    += -I$(DSPINC)
CPPFLAGS    += -ILibraries
# DaisySP headers use bare size_t, which newer clang no longer provides transitively
CPPFLAGS    += -include stddef.h
CPPFLAGS    += -D__PROGRAM_START=1 # prevent compilation of __cmsis_start function
CPPFLAGS    += "-DPATCHNAME=\"$(PATCHNAME)\""
CXXFLAGS     = -std=gnu++17
LDLIBS       = -lm
LDFLAGS      = -Wl,--gc-sections

# the libraries (LIBS, Libraries/<name>.mk): native builds compile their sources with the patch
LIBTARGET    = native
include $(BUILDROOT)/Libraries/libraries.mk

# Tools
CC=$(TOOLROOT)gcc
LD=$(TOOLROOT)gcc
AR=$(TOOLROOT)ar
AS=$(TOOLROOT)as
NM=$(TOOLROOT)nm
CXX=$(TOOLROOT)g++
GDB=$(TOOLROOT)gdb
SIZE=$(TOOLROOT)size
RANLIB=$(TOOLROOT)ranlib
OBJCOPY=$(TOOLROOT)objcopy
OBJDUMP=$(TOOLROOT)objdump

# make sanitize: clang with AddressSanitizer (and LeakSanitizer) and UndefinedBehaviorSanitizer,
# objects kept apart from plain native builds. Alignment is not checked: the 64-bit host aligns
# 8-byte types (pointers) where the 32-bit device does not.
ifdef SANITIZE
ifeq ($(origin LLVMROOT),undefined)
LLVMROOT := $(if $(wildcard /opt/homebrew/opt/llvm/bin/clang),/opt/homebrew/opt/llvm/bin/)
endif
CC=$(LLVMROOT)clang
LD=$(LLVMROOT)clang
CXX=$(LLVMROOT)clang++
SANITIZERS  ?= address,undefined
CPPFLAGS    += -fsanitize=$(SANITIZERS) -fno-sanitize=alignment -fno-sanitize-recover=undefined
CPPFLAGS    += -fno-omit-frame-pointer -g -O1
LEAKS       ?= 1
RUNENV       = ASAN_OPTIONS=detect_leaks=$(LEAKS) UBSAN_OPTIONS=print_stacktrace=1
TESTBUILD    = $(BUILD)/Sanitize
else
TESTBUILD    = $(BUILD)/Test
endif
RUN_BLOCKS  ?= 1
CPPFLAGS    += -DRUN_BLOCKS=$(RUN_BLOCKS)

# Uncomment lines below to build in 32-bit mode
# CPPFLAGS += -ILibraries/CMSIS/Include
# CPPFLAGS += -DARM_MATH_CM0
# CPPFLAGS += -fno-builtin -ffreestanding -m32
# C_SRC += $(DSPLIB)/TransformFunctions/arm_bitreversal.c

C_SRC   += Source/font.c
C_SRC   += $(filter %.c,$(LIBS_SRC))
CPP_SRC += $(filter %.cpp,$(LIBS_SRC))
C_SRC   += $(wildcard $(BUILDSOURCE)/*.c)
CPP_SRC += $(wildcard $(BUILDSOURCE)/*.cpp)
C_SRC   += $(wildcard $(PATCHSOURCE)/*.c)
CPP_SRC += $(wildcard $(PATCHSOURCE)/*.cpp)
ifdef MAXIMILIAN
CPP_SRC := $(filter-out $(PATCHSOURCE)/$(MAXIMILIAN).cpp, $(CPP_SRC))
endif

# Set up search path
OBJS = $(addprefix $(TESTBUILD)/,$(notdir $(C_SRC:.c=.o)))
OBJS += $(addprefix $(TESTBUILD)/,$(notdir $(CPP_SRC:.cpp=.o)))

vpath %.c $(sort $(dir $(C_SRC)))
vpath %.cpp $(sort $(dir $(CPP_SRC)))
vpath %.cpp $(SOURCE) $(LIBSOURCE) $(BUILDSOURCE)
vpath %.c $(SOURCE) $(LIBSOURCE) $(BUILDSOURCE)

.PHONY: native run test header-check header-tests

native: $(TESTPATCHES)/PatchRun.cpp $(DEPS) $(OBJS)
	@$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(TESTPATCHES)/PatchRun.cpp -I$(BUILD) $(OBJS) -o $(TESTBUILD)/patch
	echo Built $(PATCHNAME) native executable in $(TESTBUILD)/patch

run: native
	@$(RUNENV) $(TESTBUILD)/patch $(INPUT)

grind: native
	valgrind --leak-check=full --show-leak-kinds=all --track-origins=yes $(TESTBUILD)/patch

test: $(TESTPATCHES)/PatchTest.cpp $(DEPS) $(OBJS)
	@$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(TESTPATCHES)/PatchTest.cpp -I$(BUILD) $(OBJS) -o $(TESTBUILD)/$@
	@$(RUNENV) $(TESTBUILD)/$@

# each TestPatches/HeaderTests/*.cpp is a translation unit that includes one header first.
# _GLIBCXX_MATH_H marks libstdc++'s <math.h> wrapper as already included, so <math.h> no
# longer puts std::isfinite, std::fabs and the other <cmath> overloads in the global
# namespace. A patch library build that gets its maths from <cmath> alone has no global
# isfinite either: an unqualified call fails there ("'isfinite' was not declared"), and
# here (StrictMathHeaderTest.cpp checks the flag still has that effect).
HEADER_TEST_FLAGS = -D_GLIBCXX_MATH_H
HEADER_TESTS = $(wildcard $(TESTPATCHES)/HeaderTests/*.cpp)
header-tests:
	@for src in $(HEADER_TESTS) ; do \
		$(CXX) -fsyntax-only $(CPPFLAGS) $(CXXFLAGS) $(HEADER_TEST_FLAGS) $$src || exit 1;\
	done

# compile and generate dependency info
$(TESTBUILD)/%.o: %.c
	@$(CC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@
	@$(CC) -MM -MT"$@" $(CPPFLAGS) $(CFLAGS) $< > $(@:.o=.d)

$(TESTBUILD)/%.o: %.cpp
	@$(CXX) -c $(CPPFLAGS) $(CXXFLAGS) $< -o $@
	@$(CXX) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) $< > $(@:.o=.d)

-include $(OBJS:.o=.d) $(SOLO_OBJS:.o=.d) $(MULTI_OBJS:.o=.d)

# every library header must compile on its own, whatever is included before it
HEADERS ?= $(wildcard $(LIBSOURCE)/*.h $(LIBSOURCE)/*.hpp)
header-check:
	@for h in $(HEADERS); do \
		echo "#include \"$$(basename $$h)\"" | $(CXX) $(CPPFLAGS) $(CXXFLAGS) -fsyntax-only -x c++ - || { echo "$$h does not compile on its own"; exit 1; }; \
	done
	@echo "$(words $(HEADERS)) headers compile on their own"
