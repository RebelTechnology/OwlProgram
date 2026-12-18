# The host build for programs that bring their own main and rules and read this file with -f native.mk,
# such as owl-fx's fxhost: Platforms/host.mk, its objects in TESTBUILD when given.
BUILDROOT    ?= .
PLATFORM      = native
PLATFORMBUILD = $(or $(TESTBUILD),$(BUILD)/$(PLATFORM))
HARNESS       = $(BUILDROOT)/TestPatches/PatchRun.cpp
HARNESS_NAME  = patch
include $(BUILDROOT)/Platforms/host.mk
