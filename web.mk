ifeq ($(CONFIG),Debug)
CPPFLAGS   ?= -g
endif

ifeq ($(CONFIG),Release)
CPPFLAGS   ?= -Oz # optimise for size
endif

LIBSOURCE    = $(BUILDROOT)/LibSource
SOURCE       = $(BUILDROOT)/Source
BUILDSOURCE    = $(BUILD)/Source

# emscripten
EMCC      ?= emcc
EMAR      ?= emar
CPPFLAGS += -fno-rtti -fno-exceptions
# CPPFLAGS += -s ASSERTIONS=1 -Wall
CPPFLAGS += -I$(SOURCE) -I$(PATCHSOURCE) -I$(LIBSOURCE) -I$(BUILDSOURCE) -I$(BUILD)
CPPFLAGS += -I$(BUILD)/Source
CPPFLAGS += -ILibraries -ILibraries/KissFFT -DHV_SIMD_NONE
CPPFLAGS += -DDSY_CORE_DSP -DDSY_CUSTOM_DSP
CPPFLAGS += -Wno-warn-absolute-paths
CPPFLAGS += -Wno-unknown-warning-option
# emscripten 6 / newer clang no longer leaks size_t transitively via <stdint.h>;
# DaisySP headers (allpass.h etc.) use bare size_t. Force-include <stddef.h>
# (C-compatible, unlike <cstddef>, so it works for .c and .cpp TUs alike).
# Proper fix is an upstream DaisySP submodule bump (axis 7).
CPPFLAGS += -include stddef.h
EMLDFLAGS += -s EXPORTED_FUNCTIONS="['_WEB_setup','_WEB_setParameter','_WEB_getParameter','_WEB_processBlock','_WEB_getPatchName','_WEB_getParameterName','_WEB_getMessage','_WEB_getStatus','_WEB_getButtons','_WEB_setButton', '_WEB_processMidi', '_malloc']"
# emscripten >=3.1: EXTRA_EXPORTED_RUNTIME_METHODS was removed; the runtime
# methods go in EXPORTED_RUNTIME_METHODS (no "EXTRA_" prefix). emscripten >=3.1
# also stopped exporting HEAP* typed-array views by default, but OWL's
# WebSource/webaudio.js accesses HEAPF32/HEAP32 directly — export them so the
# web player works (not just cwrap).
EMLDFLAGS += -s "EXPORTED_RUNTIME_METHODS=['cwrap','HEAPF32','HEAP32','HEAPU8']"
CPPFLAGS += "-DPATCHNAME=\"$(PATCHNAME)\""

include $(BUILDROOT)/sources.mk
CPP_SRC += Source/Patch.cpp
CPP_SRC += Source/PatchProcessor.cpp
CPP_SRC += Source/message.cpp
CPP_SRC += WebSource/web.cpp
C_SRC   += Libraries/KissFFT/kiss_fft.c

include $(BUILDROOT)/daisysp.mk

ifdef MAXIMILIAN
EMCC_SRC := $(filter-out $(PATCHSOURCE)/$(MAXIMILIAN).cpp, $(EMCC_SRC))
endif
WEBDIR   = $(BUILD)/web

EMLDFLAGS += -s WASM=0 # disables wasm output

CFLAGS   = -std=gnu11
CXXFLAGS = -std=gnu++17
LDFLAGS  = $(CPPFLAGS) $(EMLDFLAGS)

EMCC_OBJS = $(addprefix $(WEBDIR)/, $(notdir $(CPP_SRC:.cpp=.o)))
EMCC_OBJS += $(addprefix $(WEBDIR)/, $(notdir $(C_SRC:.c=.o)))

EMDAISYSP_CPP_SRC = $(wildcard $(DAISYSP)/*/*.cpp)
EMDAISYSP_OBJS = $(addprefix $(WEBDIR)/, $(notdir $(EMDAISYSP_CPP_SRC:.cpp=.o)))

PATCH_C_SRC  = $(wildcard $(BUILDSOURCE)/*.c)
PATCH_C_SRC  += $(wildcard $(PATCHSOURCE)/*.c)
PATCH_CPP_SRC = $(SOURCE)/PatchProgram.cpp
PATCH_CPP_SRC += $(wildcard $(BUILDSOURCE)/*.cpp)
PATCH_CPP_SRC += $(wildcard $(PATCHSOURCE)/*.cpp)

ifdef PDLANG
# pdlang object for wasm32 (pdlang.mk) and its wrapper from PdlangSource
PDLANGTARGET   = wasm32
PDLANGOBJ      = $(WEBDIR)/pdlang_patch.o
PATCH_CPP_SRC += $(BUILDROOT)/PdlangSource/PdlangPatch.cpp
CPPFLAGS      += -I$(BUILDROOT)/PdlangSource
endif

PATCH_OBJS = $(addprefix $(WEBDIR)/, $(notdir $(PATCH_CPP_SRC:.cpp=.o)))
PATCH_OBJS += $(addprefix $(WEBDIR)/, $(notdir $(PATCH_C_SRC:.c=.o)))
ifdef PDLANG
PATCH_OBJS += $(PDLANGOBJ)
endif

OBJS  = $(addprefix $(BUILD)/,$(notdir $(C_SRC:.c=.o)))
OBJS += $(addprefix $(BUILD)/,$(notdir $(CPP_SRC:.cpp=.o)))
# OBJS += $(addprefix $(BUILD)/,$(notdir $(S_SRC:.S=.o)))

# Set up search path
vpath %.c $(sort $(dir $(C_SRC)))
vpath %.cpp $(sort $(dir $(CPP_SRC)))
vpath %.s $(sort $(dir $(S_SRC)))
vpath %.S $(sort $(dir $(S_SRC)))
vpath %.cpp $(sort $(dir $(EMDAISYSP_CPP_SRC)))

vpath %.cpp $(SOURCE)
vpath %.c $(SOURCE)
vpath %.s $(SOURCE)
vpath %.cpp $(LIBSOURCE)
vpath %.c $(LIBSOURCE)
vpath %.s $(LIBSOURCE)
vpath %.cpp $(PATCHSOURCE)
vpath %.c $(PATCHSOURCE)
vpath %.s $(PATCHSOURCE)
vpath %.cpp $(BUILDSOURCE)
vpath %.c $(BUILDSOURCE)
vpath %.s $(BUILDSOURCE)
vpath %.cpp WebSource
vpath %.cpp $(BUILDROOT)/PdlangSource
vpath %.c Libraries/KissFFT

ifeq ($(CONFIG),Debug)
EMLDFLAGS += -s ASSERTIONS=1
endif

PHONY: libs web minify

# JavaScript minifiers
#CLOSURE = java -jar Tools/node_modules/google-closure-compiler/compiler.jar --language_in=ECMASCRIPT5
UGLIFYJS = Tools/node_modules/uglify-js/bin/uglifyjs

# emscripten 6: link the final module with em++ (not emcc) so the C++ runtime
# (operator new/delete, __cxa_guard_*) is pulled in — emcc no longer links it by
# default for C++ objects.
$(WEBDIR)/$(TARGET).js: $(PATCH_OBJS)
	em++ $(LDFLAGS) $(PATCH_OBJS) -o $(WEBDIR)/$(TARGET).js Libraries/libowlweb.a -Wl,--whole-archive Libraries/libdaisyspweb.a -Wl,--no-whole-archive
	@cp WebSource/*.js WebSource/*.html $(WEBDIR)

$(WEBDIR)/%.min.js: $(WEBDIR)/%.js
	@$(UGLIFYJS) -o $@ $<
#	@$(CLOSURE) --js_output_file=$@ $<

Libraries/libowlweb.a: $(EMCC_OBJS)
	$(EMAR) rcs $@ $^

Libraries/libdaisyspweb.a: $(EMDAISYSP_OBJS)
	$(EMAR) rcs $@ $^

libs: Libraries/libowlweb.a Libraries/libdaisyspweb.a

# compile and generate dependency info
$(WEBDIR)/%.o: %.c
	@$(EMCC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@
	@$(EMCC) -MM -MT"$@" $(CPPFLAGS) $(CFLAGS) $< > $(@:.o=.d)

$(WEBDIR)/%.o: %.cpp
	@$(EMCC) -c $(CPPFLAGS) $(CXXFLAGS) $< -o $@
	@$(EMCC) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) $< > $(@:.o=.d)

web: $(WEBDIR)/$(TARGET).js ;

minify: $(WEBDIR)/$(TARGET).min.js ;

ifdef PDLANG
include $(BUILDROOT)/pdlang.mk
endif
