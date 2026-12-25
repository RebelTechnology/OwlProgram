# The libraries a patch is built with: LIBS, one Libraries/<name>.mk each. Included by Platforms/arm.mk, web.mk and
# host.mk, which set first:
#   LIBTARGET      arm, web or native
#   CC, CXX, AR, CPPFLAGS, CFLAGS, CXXFLAGS   the compilers and flags of the target, used for the libraries too
#   LIBARCHIVEDIR  where the archives go (arm and web): lib<name>.a
#   LIBOBJDIR      where their objects go, in <name>/<source path>.o
#
# A Libraries/<name>.mk sets, for the LIBTARGET being built:
#   <name>_SRC       its C, C++ and assembler (.S) sources, paths from $(BUILDROOT)
#   <name>_INCLUDES  include directories, for the library and for the patches that use it
#   <name>_DEFS      preprocessor flags, for the library and for the patches that use it
#   <name>_LINK_SRC  those of its sources whose objects are linked as objects, ahead of the C library, not archived
#                    (arm), and compiled without link-time optimisation: a definition there takes the place of the C
#                    library's
#   <name>_WEB_WHOLE_ARCHIVE  yes: link the whole web archive (--whole-archive)
# A pdlang externals library (cyclone.mk, else.mk) sets instead:
#   <name>_DIR       a checkout of its repository, whose Makefile builds it (make lib TARGET=... PDLANG=... O=...)
#   <name>_EXT_PATH  its descriptors, for pdlang's --ext-path (pdlang.mk builds and links it)
# and nothing else: no rules, no changes to the caller's variables.

LIBS ?= owl-dsp daisysp

include $(foreach l,$(LIBS),$(BUILDROOT)/Libraries/$(l).mk)

CPPFLAGS += $(foreach l,$(LIBS),$(addprefix -I,$($(l)_INCLUDES)) $($(l)_DEFS))

# every library's sources (host.mk compiles them with the patch)
LIBS_SRC = $(foreach l,$(LIBS),$($(l)_SRC))

# arm and web: one archive per library with sources, and the objects linked as objects (<name>_LINK_SRC)
LIBS_WITH_SRC = $(foreach l,$(LIBS),$(if $($(l)_SRC),$(l)))
LIBARCHIVES = $(foreach l,$(LIBS_WITH_SRC),$(LIBARCHIVEDIR)/lib$(l).a)
LIBS_LINKOBJS = $(foreach l,$(LIBS),$($(l)_LINKOBJS))

# a source's object path under LIBOBJDIR/<name>/: its path from $(BUILDROOT), or, for a source outside it (an
# OWL_DSP checkout given as an absolute path), its absolute path without the leading /
libobj_path = $(patsubst /%,%,$(patsubst $(BUILDROOT)/%,%,$(1)))

define library_rules
$(1)_OBJS := $$(addprefix $$(LIBOBJDIR)/$(1)/,$$(addsuffix .o,$$(basename $$(call libobj_path,$$($(1)_SRC)))))
$(1)_LINKOBJS := $$(addprefix $$(LIBOBJDIR)/$(1)/,$$(addsuffix .o,$$(basename $$(call libobj_path,$$($(1)_LINK_SRC)))))
# a definition of a C library function: not that builtin, and outside link-time optimisation, which would drop a
# definition that only the C library's own objects (newlib's j1f calls cosf) reference
$$($(1)_LINKOBJS): CPPFLAGS += -fno-builtin -fno-lto

$$(LIBARCHIVEDIR)/lib$(1).a: $$(filter-out $$($(1)_LINKOBJS),$$($(1)_OBJS))
	@mkdir -p $$(@D)
	@rm -f $$@
	$$(AR) rcs $$@ $$^

$$(LIBOBJDIR)/$(1)/%.o: $$(BUILDROOT)/%.cpp
	@mkdir -p $$(@D)
	$$(CXX) -c $$(CPPFLAGS) $$(CXXFLAGS) -MMD -MP $$< -o $$@

$$(LIBOBJDIR)/$(1)/%.o: /%.cpp
	@mkdir -p $$(@D)
	$$(CXX) -c $$(CPPFLAGS) $$(CXXFLAGS) -MMD -MP $$< -o $$@

$$(LIBOBJDIR)/$(1)/%.o: $$(BUILDROOT)/%.c
	@mkdir -p $$(@D)
	$$(CC) -c $$(CPPFLAGS) $$(CFLAGS) -MMD -MP $$< -o $$@

$$(LIBOBJDIR)/$(1)/%.o: /%.c
	@mkdir -p $$(@D)
	$$(CC) -c $$(CPPFLAGS) $$(CFLAGS) -MMD -MP $$< -o $$@

$$(LIBOBJDIR)/$(1)/%.o: $$(BUILDROOT)/%.S
	@mkdir -p $$(@D)
	$$(CC) -c $$(CPPFLAGS) $$(CFLAGS) $$< -o $$@

$$(LIBOBJDIR)/$(1)/%.o: /%.S
	@mkdir -p $$(@D)
	$$(CC) -c $$(CPPFLAGS) $$(CFLAGS) $$< -o $$@

-include $$($(1)_OBJS:.o=.d)
endef

ifneq ($(LIBTARGET),native)
$(foreach l,$(LIBS_WITH_SRC),$(eval $(call library_rules,$(l))))
endif
