# ELSE (porres/pd-else), packaged for pdlang by the pdlang-else repository: a pdlang externals library.
#   make LIBS="owl-dsp daisysp else" PDLANG=<patch> patch
# The repository's own Makefile builds the library (make lib); pdlang.mk compiles the patch with its descriptors and
# links the library with pdlang's externals runtime. else_DIR is a pdlang-else checkout.
else_DIR      ?= $(BUILDROOT)/Libraries/pdlang-else
else_EXT_PATH  = $(else_DIR)/descriptors
