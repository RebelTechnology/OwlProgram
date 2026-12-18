# TOOLCHAIN=llvm: clang and the LLVM tools from LLVMROOT (their folder, with a trailing slash). Unless set, LLVMROOT
# is found from llvm-config on the PATH (LLVM_CONFIG=llvm-config-23 for a versioned one), else from Homebrew's llvm
# (keg-only, so not on the PATH), else empty: the tools from the PATH.
ifeq ($(origin LLVMROOT),undefined)
LLVM_CONFIG ?= llvm-config
LLVMROOT := $(or $(shell $(LLVM_CONFIG) --bindir 2>/dev/null),$(shell brew --prefix llvm 2>/dev/null)/bin)
LLVMROOT := $(if $(wildcard $(LLVMROOT)/clang),$(LLVMROOT)/)
endif
CC       = $(LLVMROOT)clang
LD       = $(LLVMROOT)clang
CXX      = $(LLVMROOT)clang++
AR       = $(LLVMROOT)llvm-ar
AS       = $(LLVMROOT)clang
NM       = $(LLVMROOT)llvm-nm
SIZE     = $(LLVMROOT)llvm-size
RANLIB   = $(LLVMROOT)llvm-ranlib
OBJCOPY  = $(LLVMROOT)llvm-objcopy
OBJDUMP  = $(LLVMROOT)llvm-objdump
# a toolset that needs more than clang (the ARM one: llvm-ar, ld.lld, ...) checks for it: an LLVM without the tools
# (Apple's clang) stops here, rather than at the first tool it lacks
LLVM_FOUND = $(if $(shell command -v $(AR)),,$(error LLVM not found (no $(AR)): install llvm, put llvm-config on the PATH or set LLVMROOT))
