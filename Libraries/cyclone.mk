# cyclone (porres/pd-cyclone), packaged for pdlang by the pdlang-cyclone repository: a pdlang externals library.
#   make LIBS="owl-dsp daisysp cyclone" PDLANG=<patch> patch
# The repository's own Makefile builds the library (make lib); pdlang.mk compiles the patch with its descriptors and
# links the library with pdlang's externals runtime. cyclone_DIR is a pdlang-cyclone checkout.
cyclone_DIR      ?= $(BUILDROOT)/Libraries/pdlang-cyclone
cyclone_EXT_PATH  = $(cyclone_DIR)/descriptors
