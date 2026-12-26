# pdlang.mk — compile a Pure Data patch with pdlang (https://github.com/RebelTechnology/pdlang).
#   make PDLANG=<patch> [owl1|owl2|owl3|patch|load|cli|run|web]
# compiles $(PATCHSOURCE)/<patch>.pd for the build's target, wrapped by PdlangSource/PdlangPatch.cpp.
# Options:
#   PDLANG_BIN    compiler path (default: pdlang on PATH)
#   PDLANG_INCLUDE the folder of pdlang.h (default: the include folder of the checkout PDLANG_BIN was built in)
#   PDLANGMODE    -fcompat mode: hvcc (default: fastest on the device), pdlang or libpd (closest to vanilla Pd)
#   PDLANGMATH    -fmath: host (default: the maths come from PdlangPatch.cpp, OWL's fast kernels on the device)
#                 or libm
#   PDLANGPRECISION -fprecision: single (default) or double (the pd modes only)
#   PDLANGARGS    extra pdlang options, e.g. --noise-seed=1 --random-seed=1,2 or -I <dir>
# Included by Platforms/arm.mk, host.mk and web.mk, which set:
#   PDLANGOBJ     the object to build
#   PDLANGTARGET  the pdlang --target triple (empty: the host)
#   PDLANGCPU     the -mcpu for that target (empty: pdlang's default, the Cortex-M4F)

# The top-level Makefile exports these, so unset ones arrive here as empty strings: test for empty, not ?=
ifeq ($(PDLANGFILE),)
PDLANGFILE   = $(PDLANG).pd
endif
ifeq ($(PDLANG_BIN),)
PDLANG_BIN   = pdlang
endif
ifeq ($(PDLANGMODE),)
PDLANGMODE   = hvcc
endif
ifeq ($(PDLANGMATH),)
PDLANGMATH   = host
endif
ifeq ($(PDLANGPRECISION),)
PDLANGPRECISION = single
endif

ifeq ($(shell command -v $(PDLANG_BIN) 2>/dev/null),)
$(error pdlang compiler not found: '$(PDLANG_BIN)'. Build it (cargo build --release in the pdlang checkout) and set PDLANG_BIN to the binary, or put it on the PATH)
endif

# pdlang's C header pdlang.h, the ctx ABI PdlangPatch.cpp includes: the include folder of the pdlang checkout whose
# target/release/pdlang PDLANG_BIN is (or set PDLANG_INCLUDE)
ifeq ($(PDLANG_INCLUDE),)
PDLANG_INCLUDE := $(abspath $(dir $(realpath $(shell command -v $(PDLANG_BIN))))../../include)
endif
ifeq ($(wildcard $(PDLANG_INCLUDE)/pdlang.h),)
$(error pdlang.h not found in '$(PDLANG_INCLUDE)'. Set PDLANG_INCLUDE to the include folder of the pdlang checkout)
endif
CPPFLAGS += -I$(PDLANG_INCLUDE)

# The OWL parameter and button receives PdlangPatch.cpp sends to (plain receives are internal to the patch otherwise)
PDLANG_HOST_RECEIVES = Channel-A,Channel-B,Channel-C,Channel-D,Channel-E,Channel-Push

PDLANGFLAGS  = -c -O2 -fcompat=$(PDLANGMODE) -fmath=$(PDLANGMATH) -fprecision=$(PDLANGPRECISION) -I $(PATCHSOURCE)
PDLANGFLAGS += --host-receive=$(PDLANG_HOST_RECEIVES) -Wno-unused-host-receive
# PdlangPatch sends its receivers one float each (parameters, buttons): no bang, symbol or selector arms
PDLANGFLAGS += --host-atoms=float
# max~ / min~ / clip~ inline instead of NaN-checking fmaxf / fminf calls (the Cortex-M4 has no min / max
# instruction), as GCC does for C / C++ patches under -ffast-math. pdlang supports it in hvcc mode only.
ifeq ($(PDLANGMODE),hvcc)
PDLANGFLAGS += -ffinite-math-only
endif
ifneq ($(PDLANGTARGET),)
PDLANGFLAGS += --target=$(PDLANGTARGET)
endif
ifneq ($(PDLANGCPU),)
PDLANGFLAGS += -mcpu=$(PDLANGCPU)
endif

# pdlang externals libraries (Libraries/<name>.mk with <name>_EXT_PATH, e.g. LIBS="owl-dsp daisysp cyclone"): the patch
# is compiled with their descriptors, and linked with each library, built by its own repository's Makefile. A device
# build compiles the libraries for the platform's core: pdlang's externals/build.sh compiles them for the Cortex-M4,
# with no double-precision FPU, so on OWL3 (the M7's FPv5-D16) a library's double arithmetic would be software calls
# (ELSE's pluck~: one string 32% of a Genius in the M4 build, 18% in the M7 build). The platform's flags come last on
# the compiler's line (an arm-none-eabi-gcc in PDLANG_EXTDIR/bin, build.sh's ARM_GNU_BIN), after build.sh's and the
# library's own.
# pdlang's externals runtime: the device's object carries it (-fextrt=embed, which needs a pdlang built with clang and
# the Arm GNU toolchain's headers); a native object imports it (-fextrt=external: a macOS object cannot carry it), and the
# native link adds libpdlang_extrt.a, built by the pdlang checkout's externals/build.sh. PDLANG_EXTRT overrides either.
PDLANG_SRC     ?= $(abspath $(PDLANG_INCLUDE)/..)
PDLANG_EXTLIBNAMES = $(strip $(foreach l,$(LIBS),$(if $($(l)_EXT_PATH),$(l))))
ifneq ($(PDLANG_EXTLIBNAMES),)
PDLANGFLAGS += $(addprefix --ext-path=,$(foreach l,$(PDLANG_EXTLIBNAMES),$($(l)_EXT_PATH)))
ifeq ($(PDLANGTARGET),thumbv7em-none-eabihf)
PDLANG_EXTTARGET = arm
else ifeq ($(PDLANGTARGET),)
PDLANG_EXTTARGET = native
else
$(error pdlang externals libraries ($(PDLANG_EXTLIBNAMES)) are built for the device and native builds only)
endif
# per platform, as the OWL libraries are: Libraries/lib/<platform>/pdlang-ext
PDLANG_EXTDIR  ?= $(BUILDROOT)/Libraries/lib/$(PLATFORM)/pdlang-ext
ifeq ($(PDLANG_EXTTARGET),arm)
PDLANG_EXTRT   ?= embed
else
PDLANG_EXTRT   ?= external
endif
PDLANGFLAGS += -fextrt=$(PDLANG_EXTRT)
# PDLANG_EXTRTFLAGS: C flags for libpdlang_extrt.a (build.sh --extrt-flags; set PDLANG_EXTDIR too, to keep that
# runtime apart)
# a library's shared helpers that call what the runtime does not define (a Pd array's) drop out at a link that removes
# unused sections (the device's link does; a native one is told to)
ifeq ($(PDLANG_EXTTARGET),native)
ifeq ($(shell uname -s),Darwin)
PDLANG_EXTLDFLAGS = -Wl,-dead_strip
else
PDLANG_EXTLDFLAGS = -Wl,--gc-sections
endif
endif
PDLANG_EXTLIBS  = $(foreach l,$(PDLANG_EXTLIBNAMES),$(PDLANG_EXTDIR)/lib$(l).a)
ifeq ($(PDLANG_EXTRT),external)
PDLANG_EXTLIBS += $(PDLANG_EXTDIR)/libpdlang_extrt.a
endif

ifeq ($(PDLANG_EXTTARGET),arm)
# the Arm GNU compiler with the platform's core flags after the caller's, and its archiver
PDLANG_EXTBIN   = $(abspath $(PDLANG_EXTDIR))/bin
PDLANG_EXTTOOLS = $(PDLANG_EXTBIN)/arm-none-eabi-gcc $(PDLANG_EXTBIN)/arm-none-eabi-ar
PDLANG_EXTENV   = ARM_GNU_BIN=$(PDLANG_EXTBIN)
$(PDLANG_EXTBIN)/arm-none-eabi-gcc:
	@mkdir -p $(@D)
	@printf '#!/bin/sh\nexec "%s" "$$@" %s\n' "$(shell command -v $(TOOLROOT)arm-none-eabi-gcc)" "$(filter -mcpu=% -mfpu=% -mfloat-abi=%,$(ARCH_FLAGS))" > $@
	@chmod +x $@
$(PDLANG_EXTBIN)/arm-none-eabi-ar:
	@mkdir -p $(@D)
	@ln -sf "$(shell command -v $(TOOLROOT)arm-none-eabi-ar)" $@
endif

define pdlang_extlib
$$(PDLANG_EXTDIR)/lib$(1).a: $$(PDLANG_EXTTOOLS)
	@mkdir -p $$(@D)
	@$$(PDLANG_EXTENV) $$(MAKE) -s -C $$($(1)_DIR) lib TARGET=$$(PDLANG_EXTTARGET) PDLANG=$$(PDLANG_SRC) O=$$(abspath $$(PDLANG_EXTDIR)/$(1)) > $$(PDLANG_EXTDIR)/$(1).log 2>&1 \
	  || { tail -3 $$(PDLANG_EXTDIR)/$(1).log; exit 1; }
	@cp $$(PDLANG_EXTDIR)/$(1)/lib/$$(PDLANG_EXTTARGET)/lib*.a $$@
endef
$(foreach l,$(PDLANG_EXTLIBNAMES),$(eval $(call pdlang_extlib,$(l))))

$(PDLANG_EXTDIR)/libpdlang_extrt.a:
	@mkdir -p $(@D)
	@sh $(PDLANG_SRC)/externals/build.sh $(PDLANG_EXTTARGET) $(PDLANG_EXTDIR)/extrt --extrt-only $(if $(PDLANG_EXTRTFLAGS),--extrt-flags "$(PDLANG_EXTRTFLAGS)") > $(PDLANG_EXTDIR)/extrt.log 2>&1 \
	  || { tail -3 $(PDLANG_EXTDIR)/extrt.log; exit 1; }
	@cp $(PDLANG_EXTDIR)/extrt/libpdlang_extrt.a $@
endif

$(PDLANGOBJ): $(PATCHSOURCE)/$(PDLANGFILE) .FORCE
	@mkdir -p $(dir $@)
	@$(PDLANG_BIN) $(PDLANGFLAGS) $(PDLANGARGS) $< -o $@

.FORCE:

pdlang: $(PDLANGOBJ)

# make pdlang-libs-<platform> (the Makefile): the externals libraries of LIBS, and the runtime a native link needs,
# without a patch
pdlang-libs: $(PDLANG_EXTLIBS)
