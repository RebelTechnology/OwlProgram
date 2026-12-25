BUILDROOT ?= .
# web: the patch as JavaScript (emscripten), Build/web/patch.js, with the web player (WebSource). TOOLCHAIN does not
# apply: its toolchain is emscripten (Platforms/emcc.mk).
PLATFORM = web
ifeq ($(CONFIG),Debug)
CPPFLAGS   ?= -g
endif

ifeq ($(CONFIG),Release)
CPPFLAGS   ?= -Oz # optimise for size
endif

SOURCE       = $(BUILDROOT)/Source
BUILDSOURCE    = $(BUILD)/Source

# emscripten
include $(BUILDROOT)/Platforms/emcc.mk
CPPFLAGS += -fno-rtti -fno-exceptions
# CPPFLAGS += -s ASSERTIONS=1 -Wall
CPPFLAGS += -I$(SOURCE) -I$(PATCHSOURCE) -I$(BUILDSOURCE) -I$(BUILD)
CPPFLAGS += -I$(BUILD)/Source
CPPFLAGS += -ILibraries -DHV_SIMD_NONE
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

# OwlProgram's web runtime, libowlweb.a
C_SRC   += Source/font.c
CPP_SRC += Source/Patch.cpp
CPP_SRC += Source/PatchProcessor.cpp
CPP_SRC += Source/owlhost.cpp
CPP_SRC += $(addprefix Source/,$(PATCHAPI_SRC))
CPP_SRC += WebSource/web.cpp

ifdef MAXIMILIAN
EMCC_SRC := $(filter-out $(PATCHSOURCE)/$(MAXIMILIAN).cpp, $(EMCC_SRC))
endif
WEBDIR   = $(BUILD)/web

EMLDFLAGS += -s WASM=0 # disables wasm output

CFLAGS   = -std=gnu11
CXXFLAGS = -std=gnu++17
LDFLAGS  = $(CPPFLAGS) $(EMLDFLAGS)

# The web libraries and their objects: Libraries/lib/web/, objects in its obj/
WEBLIBDIR ?= $(BUILDROOT)/Libraries/lib/web$(if $(filter Debug,$(CONFIG)),-debug)
WEBLIBBUILD = $(WEBLIBDIR)/obj
EMCC_OBJS = $(addprefix $(WEBLIBBUILD)/, $(notdir $(CPP_SRC:.cpp=.o)))
EMCC_OBJS += $(addprefix $(WEBLIBBUILD)/, $(notdir $(C_SRC:.c=.o)))

# the libraries (LIBS, Libraries/<name>.mk), each its own archive beside libowlweb.a
LIBTARGET     = web
LIBARCHIVEDIR = $(WEBLIBDIR)
LIBOBJDIR     = $(WEBLIBBUILD)
include $(BUILDROOT)/Libraries/libraries.mk
include $(BUILDROOT)/Source/api.mk
WEBLIBS = $(WEBLIBDIR)/libowlweb.a $(LIBARCHIVES)
# a library with <name>_WEB_WHOLE_ARCHIVE = yes is linked whole
WHOLE_ARCHIVE    = -Wl,--whole-archive
NO_WHOLE_ARCHIVE = -Wl,--no-whole-archive
WEBLINKLIBS = $(WEBLIBDIR)/libowlweb.a $(foreach l,$(LIBS),$(if $(filter yes,$($(l)_WEB_WHOLE_ARCHIVE)),$(WHOLE_ARCHIVE) $(LIBARCHIVEDIR)/lib$(l).a $(NO_WHOLE_ARCHIVE),$(LIBARCHIVEDIR)/lib$(l).a))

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

vpath %.cpp $(SOURCE)
vpath %.c $(SOURCE)
vpath %.s $(SOURCE)
vpath %.cpp $(PATCHSOURCE)
vpath %.c $(PATCHSOURCE)
vpath %.s $(PATCHSOURCE)
vpath %.cpp $(BUILDSOURCE)
vpath %.c $(BUILDSOURCE)
vpath %.s $(BUILDSOURCE)
vpath %.cpp WebSource
vpath %.cpp $(BUILDROOT)/PdlangSource

ifeq ($(CONFIG),Debug)
EMLDFLAGS += -s ASSERTIONS=1
endif

.PHONY: compile libs web minify

# JavaScript minifiers
#CLOSURE = java -jar Tools/node_modules/google-closure-compiler/compiler.jar --language_in=ECMASCRIPT5
UGLIFYJS = Tools/node_modules/uglify-js/bin/uglifyjs

# emscripten 6: link the final module with em++ (not emcc) so the C++ runtime
# (operator new/delete, __cxa_guard_*) is pulled in — emcc no longer links it by
# default for C++ objects.
$(WEBDIR)/$(TARGET).js: $(PATCH_OBJS) $(WEBLIBS)
	$(EMXX) $(LDFLAGS) $(PATCH_OBJS) -o $(WEBDIR)/$(TARGET).js $(WEBLINKLIBS)
	@cp WebSource/*.js WebSource/*.html $(WEBDIR)

$(WEBDIR)/%.min.js: $(WEBDIR)/%.js
	@$(UGLIFYJS) -o $@ $<
#	@$(CLOSURE) --js_output_file=$@ $<

$(WEBLIBDIR)/libowlweb.a: $(EMCC_OBJS)
	@mkdir -p $(@D)
	@rm -f $@
	$(EMAR) rcs $@ $^

libs: $(WEBLIBS)

$(WEBLIBBUILD)/%.o: %.c | $(WEBLIBBUILD)
	@$(EMCC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@
	@$(EMCC) -MM -MT"$@" $(CPPFLAGS) $(CFLAGS) $< > $(@:.o=.d)

$(WEBLIBBUILD)/%.o: %.cpp | $(WEBLIBBUILD)
	@$(EMCC) -c $(CPPFLAGS) $(CXXFLAGS) $< -o $@
	@$(EMCC) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) $< > $(@:.o=.d)

$(WEBLIBBUILD):
	@mkdir -p $@

# compile and generate dependency info
$(WEBDIR)/%.o: %.c
	@$(EMCC) -c $(CPPFLAGS) $(CFLAGS) $< -o $@
	@$(EMCC) -MM -MT"$@" $(CPPFLAGS) $(CFLAGS) $< > $(@:.o=.d)

$(WEBDIR)/%.o: %.cpp
	@$(EMCC) -c $(CPPFLAGS) $(CXXFLAGS) $< -o $@
	@$(EMCC) -MM -MT"$@" $(CPPFLAGS) $(CXXFLAGS) $< > $(@:.o=.d)

$(PATCH_OBJS): | $(WEBDIR)
$(WEBDIR):
	@mkdir -p $@

web: $(WEBDIR)/$(TARGET).js ;

compile: $(WEBDIR)/$(TARGET).js
	@echo Built javascript $(PATCHNAME) in $<

minify: $(WEBDIR)/$(TARGET).min.js ;

# pull in the libraries' dependencies
-include $(EMCC_OBJS:.o=.d) $(PATCH_OBJS:.o=.d)

ifdef PDLANG
include $(BUILDROOT)/pdlang.mk
endif
