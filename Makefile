BUILDROOT ?= .
# OWL_DSP: the owl-dsp checkout to build with, by default the Libraries/owl-dsp submodule. The objects and libraries
# don't record which checkout they were built from: give another checkout its own LIBDIR, and make clean on a switch
OWL_DSP ?= $(BUILDROOT)/Libraries/owl-dsp

ifndef CONFIG
# CONFIG is exported, so the suite targets set it here for the per-test makes they run. A TEST is a Debug build here;
# Platforms/arm.mk builds it for an OWL as a patch is (Release), as CONFIG was not given (CONFIG_DEFAULT)
ifneq ($(TEST)$(filter tests sanitize-tests,$(MAKECMDGOALS)),)
  CONFIG=Debug
else
  CONFIG=Release
endif
export CONFIG_DEFAULT := 1
else
export CONFIG_DEFAULT :=
endif

# The platforms, one goal each, Platforms/<platform>.mk: make owl3 builds Build/owl3/patch.bin. Several build from one
# generation of the patch (FAUST, Heavy, ...), and in parallel with -j: make -j owl2 owl3 web.
ALL_PLATFORMS    := owl1 owl2 owl3 web cli test
ARM_PLATFORMS    := owl1 owl2 owl3
# make patch builds the default platform: owl2, or PLATFORM=OWL1 / OWL2 / OWL3 (or owl3, ...), as before
ifdef PLATFORM
  DEFAULT_PLATFORM := $(shell echo $(PLATFORM) | tr A-Z a-z)
  ifeq ($(filter $(DEFAULT_PLATFORM),$(ALL_PLATFORMS)),)
    $(error PLATFORM=$(PLATFORM) not recognized. Known platforms: $(ALL_PLATFORMS))
  endif
endif
DEFAULT_PLATFORM ?= owl2
# this run's platforms: the platform goals given, else the default
PLATFORMS        := $(or $(filter $(ALL_PLATFORMS),$(MAKECMDGOALS)),$(DEFAULT_PLATFORM))
# the one ARM platform that load, store, size, map, as, lint and cppcheck act on
override PLATFORM := $(or $(firstword $(filter $(ARM_PLATFORMS),$(PLATFORMS))),$(filter $(ARM_PLATFORMS),$(DEFAULT_PLATFORM)),owl2)
# sub-makes get the platform resolved here, not the command line's PLATFORM=OWL3
MAKEOVERRIDES    := $(filter-out PLATFORM=%,$(MAKEOVERRIDES))
ifneq ($(words $(filter $(ARM_PLATFORMS),$(PLATFORMS))),1)
ifneq ($(filter load store size map as,$(MAKECMDGOALS)),)
  $(error $(filter load store size map as,$(MAKECMDGOALS)) takes one OWL platform, not $(PLATFORMS))
endif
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
else ifdef PDLANG
# options for pdlang PD compilation (pdlang.mk)
PATCHNAME   ?= $(PDLANG)
PATCHCLASS  ?= PdlangPatch
PATCHFILE   ?= PdlangPatch.hpp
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
# make tests runs OwlProgram's own tests, TestPatches/; owl-dsp's run in owl-dsp (make test there). TEST=<name> also
# finds owl-dsp's, in Libraries/owl-dsp/tests/patches/, to run one on a device
TEST_FILES = $(notdir $(wildcard $(BUILDROOT)/TestPatches/*TestPatch.hpp))
TESTS = $(filter-out Test, $(TEST_FILES:%Patch.hpp=%))

export BUILD BUILDROOT TARGET OWL_DSP
export PATCHNAME PATCHCLASS PATCHSOURCE
export PATCHFILE PATCHIN PATCHOUT
export HEAVYTOKEN HEAVYSERVICETOKEN  HEAVY
export SOUL SOULCLASS SOULFILE SOULHPP
export PDLANG PDLANG_BIN PDLANG_INCLUDE PDLANGMODE PDLANGMATH PDLANGPRECISION PDLANGARGS
export CONFIG

DEPS += $(BUILD)/registerpatch.cpp $(BUILD)/registerpatch.h $(BUILD)/Source/startup.s

all: patch web

.PHONY: .FORCE $(ALL_PLATFORMS) patch libs faust gen heavy pdlang soul maximilian minify map as native run grind sanitize sanitize-tests lint lint-libs cppcheck cppcheck-libs check tables resource size clean realclean sysex load store docs tests help

.FORCE:
	@mkdir -p $(BUILD)/Source

$(BUILD)/registerpatch.cpp: .FORCE
	@echo "REGISTER_PATCH($(PATCHCLASS), \"$(PATCHNAME)\", $(PATCHIN), $(PATCHOUT));" > $@

$(BUILD)/registerpatch.h: .FORCE
	@echo Building patch $(PATCHNAME)
	@echo "#include \"$(PATCHFILE)\"" > $@

$(BUILD)/Source/startup.s: .FORCE
	@printf '.string "%.23s"\r\n' $(PATCHNAME) > $(BUILD)/Source/progname.s

$(BUILD)/%.syx: $(BUILD)/%.bin
	@$(FIRMWARESENDER) -q -d 0 -in $< -save $@

# owl1, owl2, owl3, web, cli, test: build the patch for this platform, in Build/<platform>/
$(ALL_PLATFORMS): $(DEPS)
	@$(MAKE) -s -f Platforms/$@.mk PLATFORM=$@ compile

patch: $(DEFAULT_PLATFORM) ## build patch binary

libs: $(addprefix libs-,$(ALL_PLATFORMS)) ## build patch libraries for all platforms

libs-%: .FORCE
	@$(MAKE) -s -f Platforms/$*.mk PLATFORM=$* libs

pdlang-libs-%: .FORCE ## build the pdlang externals libraries in LIBS for a platform, without a patch (make pdlang-libs-owl3 LIBS="owl-dsp daisysp else")
	@$(MAKE) -s -f Platforms/$*.mk PLATFORM=$* pdlang-libs

webtest: web ## build Javascript patch and run it headless in node
	@$(NODE) Tools/webtest.js $(BUILD)/web/$(TARGET).js

minify: $(DEPS)
	@$(MAKE) -s -f Platforms/web.mk minify

faust: .FORCE
	@$(MAKE) -s -f faust.mk faust

heavy: .FORCE
	@$(MAKE) -s -f heavy.mk heavy

pdlang: .FORCE ## compile the PDLANG= patch with pdlang, for the OWL platform
	@$(MAKE) -s -f Platforms/$(PLATFORM).mk pdlang

gen: .FORCE
	@$(MAKE) -s -f gen.mk gen

maximilian: .FORCE
	@$(MAKE) -s -f maximilian.mk maximilian

soul: .FORCE
	@$(MAKE) -s -f soul.mk soul

SYSEX_PLATFORMS = $(or $(filter $(ARM_PLATFORMS),$(PLATFORMS)),$(PLATFORM))
sysex: $(SYSEX_PLATFORMS) ## package patch binary as MIDI sysex, for each OWL platform given, in Build/<platform>/
	@$(MAKE) -s $(foreach p,$(SYSEX_PLATFORMS),$(BUILD)/$(p)/$(TARGET).syx)
	@echo Built sysex $(PATCHNAME) in $(foreach p,$(SYSEX_PLATFORMS),$(BUILD)/$(p)/$(TARGET).syx)

load: $(PLATFORM) ## upload patch to attached OWL via MIDI
	@echo Sending patch $(PATCHNAME) to $(OWLDEVICE) to load
	@$(FIRMWARESENDER) -q -d 2 -in $(BUILD)/$(PLATFORM)/$(TARGET).bin -out "$(OWLDEVICE)" -run

store: $(PLATFORM) ## upload and save patch to attached OWL
	@echo Sending patch $(PATCHNAME) to $(OWLDEVICE) to store in slot $(SLOT)
	@$(FIRMWARESENDER) -q -d 2 -in $(BUILD)/$(PLATFORM)/$(TARGET).bin -out "$(OWLDEVICE)" -store $(SLOT)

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

size: $(PLATFORM) ## show binary size metrics and large object summary
	@$(MAKE) -s -f Platforms/$(PLATFORM).mk size

map: $(PLATFORM) ## build map file (Build/<platform>/patch.map)
	@$(MAKE) -s -f Platforms/$(PLATFORM).mk map
	@echo Built $(PATCHNAME) map in $(BUILD)/$(PLATFORM)/$(TARGET).map

as: $(PLATFORM) ## build assembly file (Build/<platform>/patch.s)
	@$(MAKE) -s -f Platforms/$(PLATFORM).mk as
	@echo Built $(PATCHNAME) assembly in $(BUILD)/$(PLATFORM)/$(TARGET).s

native: cli # the name of cli before

run: $(DEPS) ## run patch as a command-line program on the host (INPUT=in.wav)
	@$(MAKE) -s -f Platforms/cli.mk run

grind: $(DEPS) ## run valgrind on the command-line program
	@$(MAKE) -s -f Platforms/cli.mk grind

sanitize: $(DEPS) ## run patch (or TEST) on the host with address, leak and undefined behaviour sanitizers
ifdef TEST
	@$(MAKE) -s -f Platforms/test.mk SANITIZE=1 run
else
	@$(MAKE) -s -f Platforms/cli.mk SANITIZE=1 RUN_BLOCKS=$(or $(RUN_BLOCKS),1000) run
endif

sanitize-tests: ## run all unit tests with sanitizers
	@for nm in $(TESTS) ; do \
		$(MAKE) -s TEST=$$nm sanitize || exit;\
	done

lint: $(DEPS) ## static analysis of the patch (clang analyzer, clang-tidy)
	@$(MAKE) -s -f Platforms/$(PLATFORM).mk TOOLCHAIN=llvm lint

lint-libs: $(DEPS) ## static analysis of OwlProgram's runtime and patch API
	@$(MAKE) -s -f Platforms/$(PLATFORM).mk TOOLCHAIN=llvm lint-libs

cppcheck: $(DEPS) ## static analysis of the patch with cppcheck (optional)
	@$(MAKE) -s -f Platforms/$(PLATFORM).mk cppcheck

cppcheck-libs: $(DEPS) ## static analysis of OwlProgram's runtime and patch API with cppcheck (optional)
	@$(MAKE) -s -f Platforms/$(PLATFORM).mk cppcheck-libs

header-check: ## check that every owl-dsp and patch API header compiles on its own
	@$(MAKE) -s -f Platforms/cli.mk header-check

tests: ## run all unit tests
	@for nm in $(TESTS) ; do \
		$(MAKE) -s TEST=$$nm test || exit;\
	done

check: tests header-check ## run test patches, unit tests and the header check
	@unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/CppTest PATCHNAME=CppTest clean patch webtest run
	@unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/DaisySPTest PATCHNAME=DaisySPTest clean patch webtest run
	@unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/GenTest GEN=MIDItestMinMax clean patch webtest run
	@cp FaustSource/*.h TestPatches/FaustTest && unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/FaustTest PATCHNAME=Faust clean patch webtest run
	@unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/SoulTest PATCHNAME=Soul clean patch webtest run
	# hvcc segfaulting in CI @unset PATCHNAME PATCHCLASS PATCHFILE && $(MAKE) PATCHSOURCE=TestPatches/HeavyTest HEAVY=HeavyTest clean patch webtest run

help: ## show this help
	@echo 'Usage: make [target] ...'
	@echo 'Platforms: $(ALL_PLATFORMS) (make -j owl2 owl3 web builds several in parallel)'
	@echo 'Targets:'
	@fgrep -h "##" $(MAKEFILE_LIST) | fgrep -v fgrep | sed -e  's/^\(.*\): .*##\(.*\)/\1:#\2/' | column -t -c 2 -s '#'
