BUILDROOT ?= .

ifndef CONFIG
# CONFIG is exported, so the suite targets set it here for the per-test makes they run
ifneq ($(TEST)$(filter tests sanitize-tests,$(MAKECMDGOALS)),)
  CONFIG=Debug
else
  CONFIG=Release
endif
endif

ifndef PLATFORM
  PLATFORM=OWL2
endif

DEPS = .FORCE
TARGET ?= patch
NODE ?= $(or $(EMSDK_NODE),node)

ifdef FAUST
# options for FAUST compilation
PATCHNAME   ?= $(FAUST)
PATCHCLASS  ?= FaustPatch
PATCHFILE   ?= FaustPatch.hpp
DEPS        += faust
else ifdef HEAVY
# options for Heavy PD compilation
# PATCHFILE is c2owl's native output name (hvcc -g owl emits HeavyOWL_owl.hpp),
# consumed directly — no rename step in heavy.mk.
PATCHNAME   ?= $(HEAVY)
PATCHCLASS  ?= HeavyPatch
PATCHFILE   ?= HeavyOWL_owl.hpp
DEPS        += heavy
else ifdef GEN
# options for Max/MSP Gen compilation
PATCHNAME   ?= $(GEN)
PATCHCLASS  ?= GenPatch
PATCHFILE   ?= GenPatch.hpp
DEPS        += gen
else ifdef MAXIMILIAN
# options for Maximilian compilation
PATCHNAME   ?= $(MAXIMILIAN)
PATCHCLASS  ?= MaximilianPatch
PATCHFILE   ?= MaximilianPatch.hpp
DEPS        += maximilian
else ifdef SOUL
# options for SOUL patch compilation
PATCHNAME   ?= $(SOUL)
PATCHCLASS  ?= SoulPatch
PATCHFILE   ?= SoulPatch.hpp
SOULCLASS   ?= $(SOUL)
ifneq ("$(wildcard $(PATCHSOURCE)/$(SOUL).soulpatch)","")
SOULFILE    ?= $(SOUL).soulpatch
else
SOULFILE    ?= $(SOUL).soul
endif
SOULHPP     ?= $(SOUL).hpp
DEPS        += soul
else ifdef TEST
PATCHNAME   = $(TEST)
PATCHCLASS  = $(PATCHNAME)Patch
PATCHFILE   = $(PATCHNAME)Patch.hpp
else
# options for C++ compilation
PATCHNAME   ?= "Template"
PATCHCLASS  ?= $(PATCHNAME)Patch
PATCHFILE   ?= $(PATCHNAME)Patch.hpp
endif

PATCHIN     ?= 2
PATCHOUT    ?= 2
SLOT        ?= 0
OWLDEVICE   ?= OWL*
BUILD       ?= $(BUILDROOT)/Build
PATCHSOURCE ?= $(BUILDROOT)/PatchSource
FIRMWARESENDER ?= Tools/FirmwareSender

# set up tests
TEST_FILES = $(notdir $(wildcard $(BUILDROOT)/TestPatches/*TestPatch.hpp))
TESTS = $(filter-out ShortFastFourierTest, $(TEST_FILES:%Patch.hpp=%))

export BUILD BUILDROOT TARGET
export PATCHNAME PATCHCLASS PATCHSOURCE
export PATCHFILE PATCHIN PATCHOUT
export HEAVYTOKEN HEAVYSERVICETOKEN  HEAVY
export SOUL SOULCLASS SOULFILE SOULHPP
export CONFIG PLATFORM

DEPS += $(BUILD)/registerpatch.cpp $(BUILD)/registerpatch.h $(BUILD)/Source/startup.s

all: libs patch web

.PHONY: .FORCE patchcontrolstest compositepatchtest patch libs faust gen heavy soul maximilian web minify map as native test run sanitize sanitize-tests lint lint-libs cppcheck cppcheck-libs check tables resource size clean realclean sysex load store docs tests help

.FORCE:
	@mkdir -p $(BUILD)/Source
	@mkdir -p $(BUILD)/web
	@mkdir -p $(BUILD)/Test
	@mkdir -p $(BUILD)/Sanitize

$(BUILD)/registerpatch.cpp: .FORCE
	@echo "REGISTER_PATCH($(PATCHCLASS), \"$(PATCHNAME)\", $(PATCHIN), $(PATCHOUT));" > $@

$(BUILD)/registerpatch.h: .FORCE
	@echo Building patch $(PATCHNAME)
	@echo "#include \"$(PATCHFILE)\"" > $@

$(BUILD)/Source/startup.s: .FORCE
	@printf '.string "%.23s"\r\n' $(PATCHNAME) > $(BUILD)/Source/progname.s

$(BUILD)/%.syx: $(BUILD)/%.bin
	@$(FIRMWARESENDER) -q -d 0 -in $< -save $@

patch: $(DEPS) ## build patch binary
	@$(MAKE) -s -f compile.mk compile

libs: .FORCE ## build patch libraries
	@$(MAKE) -s -f compile.mk libs
	@$(MAKE) -s -f web.mk libs

web: $(DEPS) ## build Javascript patch
	@$(MAKE) -s -f web.mk web
	@echo Built javascript $(PATCHNAME) in $(BUILD)/web/$(TARGET).js

webtest: web ## build Javascript patch and run it headless in node
	@$(NODE) Tools/webtest.js $(BUILD)/web/$(TARGET).js

minify: $(DEPS)
	@$(MAKE) -s -f web.mk minify

faust: .FORCE
	@$(MAKE) -s -f faust.mk faust

heavy: .FORCE
	@$(MAKE) -s -f heavy.mk heavy

gen: .FORCE
	@$(MAKE) -s -f gen.mk gen

maximilian: .FORCE
	@$(MAKE) -s -f maximilian.mk maximilian

soul: .FORCE
	@$(MAKE) -s -f soul.mk soul

sysex: patch $(BUILD)/$(TARGET).syx ## package patch binary as MIDI sysex
	@echo Built sysex $(PATCHNAME) in $(BUILD)/$(TARGET).syx

load: patch ## upload patch to attached OWL via MIDI
	@echo Sending patch $(PATCHNAME) to $(OWLDEVICE) to load
	@$(FIRMWARESENDER) -q -d 2 -in $(BUILD)/$(TARGET).bin -out "$(OWLDEVICE)" -run

store: patch ## upload and save patch to attached OWL
	@echo Sending patch $(PATCHNAME) to $(OWLDEVICE) to store in slot $(SLOT)
	@$(FIRMWARESENDER) -q -d 2 -in $(BUILD)/$(TARGET).bin -out "$(OWLDEVICE)" -store $(SLOT)

resource: $(RESOURCE) ## upload and save resource to attached OWL
	@echo Sending resource $(RESOURCE) to $(OWLDEVICE) to store in slot $(SLOT)
	@$(FIRMWARESENDER) -q -d 2 -in $(RESOURCE) -out "$(OWLDEVICE)" -store $(SLOT)

docs: ## generate HTML documentation
	@doxygen Doxyfile

tables: ## compile tools and generate lookup tables
	@$(MAKE) -s -f tables.mk tables

clean: ## remove generated patch files
	@rm -rf $(BUILD)/*

realclean: clean ## remove the libraries of every platform
	@rm -rf Libraries/lib
	@find Libraries/ -maxdepth 1 -name '*.[a|o]' -delete # the libraries' old location

size: patch ## show binary size metrics and large object summary
	@$(MAKE) -s -f compile.mk size

map: patch ## build map file (Build/patch.map)
	@$(MAKE) -s -f compile.mk map
	@echo Built $(PATCHNAME) map in $(BUILD)/$(TARGET).map

as: patch ## build assembly file (Build/patch.s)
	@$(MAKE) -s -f compile.mk as
	@echo Built $(PATCHNAME) assembly in $(BUILD)/$(TARGET).s

native: $(DEPS) ## build native executable of patch
	@$(MAKE) -s -f native.mk native

test: $(DEPS) ## test patch natively
	@$(MAKE) -s -f native.mk test

run: $(DEPS) ## run patch natively
	@$(MAKE) -s -f native.mk run

sanitize: $(DEPS) ## run patch (or TEST) natively with address, leak and undefined behaviour sanitizers
ifdef TEST
	@$(MAKE) -s -f native.mk SANITIZE=1 test
else
	@$(MAKE) -s -f native.mk SANITIZE=1 RUN_BLOCKS=$(or $(RUN_BLOCKS),1000) run
endif

sanitize-tests: ## run all unit tests with sanitizers
	@for nm in $(TESTS) ; do \
		$(MAKE) -s TEST=$$nm sanitize || exit;\
	done

lint: $(DEPS) ## static analysis of the patch (clang analyzer, clang-tidy)
	@$(MAKE) -s -f compile.mk TOOLCHAIN=llvm lint

lint-libs: $(DEPS) ## static analysis of the patch libraries
	@$(MAKE) -s -f compile.mk TOOLCHAIN=llvm lint-libs

cppcheck: $(DEPS) ## static analysis of the patch with cppcheck (optional)
	@$(MAKE) -s -f compile.mk cppcheck

cppcheck-libs: $(DEPS) ## static analysis of the patch libraries with cppcheck (optional)
	@$(MAKE) -s -f compile.mk cppcheck-libs

grind: $(DEPS) ## run valgrind on patch natively
	@$(MAKE) -s -f native.mk grind

header-check: ## check that every LibSource header compiles on its own
	@$(MAKE) -s -f native.mk header-check

tests: ## run all unit tests
	@for nm in $(TESTS) ; do \
		$(MAKE) -s TEST=$$nm test || exit;\
	done

patchcontrolstest: ## test patches with their own controls (host-side, no hardware)
	@mkdir -p $(BUILD)/Test
	@for f in basicmaths fastlog fastpow; do \
		gcc -c -std=gnu11 -ILibSource -ISource -ILibraries LibSource/$$f.c -o $(BUILD)/Test/pc_$$f.o || exit; done
	@g++ -std=gnu++17 -DUSE_PATCH_CONTROLS -include stddef.h -D__PROGRAM_START=1 \
		-ISource -ILibSource -ILibraries -ILibraries/CMSIS/DSP/Include \
		Tests/PatchControlsTest.cpp Source/Patch.cpp Source/PatchProcessor.cpp \
		LibSource/FloatArray.cpp LibSource/Resource.cpp LibSource/SimpleValue.cpp LibSource/PatchParameter.cpp \
		$(BUILD)/Test/pc_basicmaths.o $(BUILD)/Test/pc_fastlog.o $(BUILD)/Test/pc_fastpow.o \
		-lm -o $(BUILD)/Test/patchcontrolstest
	@$(BUILD)/Test/patchcontrolstest

compositepatchtest: ## test host patches that run other patches in place (host-side, no hardware)
	@mkdir -p $(BUILD)/Test
	@for f in basicmaths fastlog fastpow; do \
		gcc -c -std=gnu11 -ILibSource -ISource -ILibraries LibSource/$$f.c -o $(BUILD)/Test/pc_$$f.o || exit; done
	@g++ -std=gnu++17 -DUSE_PATCH_CONTROLS -include stddef.h -D__PROGRAM_START=1 \
		-ISource -ILibSource -ILibraries -ILibraries/CMSIS/DSP/Include \
		Tests/CompositePatchTest.cpp Source/Patch.cpp Source/PatchProcessor.cpp \
		LibSource/FloatArray.cpp LibSource/Resource.cpp LibSource/SimpleValue.cpp LibSource/PatchParameter.cpp \
		$(BUILD)/Test/pc_basicmaths.o $(BUILD)/Test/pc_fastlog.o $(BUILD)/Test/pc_fastpow.o \
		-lm -o $(BUILD)/Test/compositepatchtest
	@$(BUILD)/Test/compositepatchtest

check: tests header-check patchcontrolstest compositepatchtest ## run test patches, unit tests and the header check
	@unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/CppTest PATCHNAME=CppTest clean patch webtest run
	@unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) USE_PATCH_CONTROLS=1 PATCHSOURCE=TestPatches/CppTest PATCHNAME=CppTest clean patch webtest run
	@unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/DaisySPTest PATCHNAME=DaisySPTest clean patch webtest run
	@unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/GenTest GEN=MIDItestMinMax clean patch webtest run
	@cp FaustSource/*.h TestPatches/FaustTest && unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/FaustTest PATCHNAME=Faust clean patch webtest run
	@unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/SoulTest PATCHNAME=Soul clean patch webtest run
	# hvcc segfaulting in CI @unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/HeavyTest HEAVY=HeavyTest clean patch webtest run

help: ## show this help
	@echo 'Usage: make [target] ...'
	@echo 'Targets:'
	@fgrep -h "##" $(MAKEFILE_LIST) | fgrep -v fgrep | sed -e  's/^\(.*\): .*##\(.*\)/\1:#\2/' | column -t -c 2 -s '#'
