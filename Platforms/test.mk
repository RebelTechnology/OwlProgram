# test: the patch (a TEST=<name> unit test, TestPatches/<name>Patch.hpp or Libraries/owl-dsp/tests/patches/<name>Patch.hpp) with the unit-test harness, on the host:
# Build/test/test, built and run
PLATFORM     = test
HARNESS      = $(BUILDROOT)/TestPatches/PatchTest.cpp
HARNESS_NAME = test
include $(BUILDROOT)/Platforms/host.mk

compile: run

run: $(HARNESS_EXE)
	@$(RUNENV) $(HARNESS_EXE)
