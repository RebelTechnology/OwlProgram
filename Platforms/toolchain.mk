# The toolchain: TOOLCHAIN=gcc (the default) or llvm, Platforms/<toolchain>.mk
ALL_TOOLCHAINS := gcc llvm
TOOLCHAIN      := $(or $(TOOLCHAIN),gcc)
ifeq ($(filter $(TOOLCHAIN),$(ALL_TOOLCHAINS)),)
$(error TOOLCHAIN=$(TOOLCHAIN) not recognized. Known toolchains: $(ALL_TOOLCHAINS))
endif
include $(BUILDROOT)/Platforms/$(TOOLCHAIN).mk
