# cli: the patch as a command-line program on the host, Build/cli/patch. It processes a 16-bit WAV file
# (make run INPUT=in.wav, or Build/cli/patch in.wav out.wav), or else RUN_BLOCKS blocks of a test signal.
PLATFORM     = cli
HARNESS      = $(BUILDROOT)/TestPatches/PatchRun.cpp
HARNESS_NAME = $(TARGET)
include $(BUILDROOT)/Platforms/host.mk

compile: $(HARNESS_EXE)
	@echo Built $(PATCHNAME) command-line program in $<

run: compile
	@$(RUNENV) $(HARNESS_EXE) $(INPUT)

grind: compile
	valgrind --leak-check=full --show-leak-kinds=all --track-origins=yes $(HARNESS_EXE)
