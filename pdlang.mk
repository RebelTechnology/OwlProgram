# pdlang.mk — compile a Pure Data patch with pdlang (https://github.com/pingdynasty/pdlang).
#   make PDLANG=<patch> [patch|native|test|run|web]
# compiles $(PATCHSOURCE)/<patch>.pd for the build's target, wrapped by PdlangSource/PdlangPatch.cpp.
# Options:
#   PDLANG_BIN    compiler path (default: pdlang on PATH)
#   PDLANGMODE    -fcompat mode: hvcc (default: fastest on the device), pdlang or libpd (closest to vanilla Pd)
#   PDLANGMATH    -fmath: host (default: the maths come from PdlangPatch.cpp, OWL's fast kernels on the device)
#                 or libm
#   PDLANGPRECISION -fprecision: single (default) or double (the pd modes only)
#   PDLANGARGS    extra pdlang options, e.g. --noise-seed=1 --random-seed=1,2 or -I <dir>
# Included by compile.mk, native.mk and web.mk, which set:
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

# The OWL parameter and button receives PdlangPatch.cpp sends to (plain receives are internal to the patch otherwise)
PDLANG_HOST_RECEIVES = Channel-A,Channel-B,Channel-C,Channel-D,Channel-E,Channel-Push

PDLANGFLAGS  = -c -O2 -fcompat=$(PDLANGMODE) -fmath=$(PDLANGMATH) -fprecision=$(PDLANGPRECISION) -I $(PATCHSOURCE)
PDLANGFLAGS += --host-receive=$(PDLANG_HOST_RECEIVES) -Wno-unused-host-receive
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

$(PDLANGOBJ): $(PATCHSOURCE)/$(PDLANGFILE) .FORCE
	@mkdir -p $(dir $@)
	@$(PDLANG_BIN) $(PDLANGFLAGS) $(PDLANGARGS) $< -o $@

.FORCE:

pdlang: $(PDLANGOBJ)
