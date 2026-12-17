# TOOLCHAIN=gcc (the default): the GNU tools, named from GCC_ROOT (their folder, with a trailing slash, or empty for
# the PATH) and GCC_PREFIX (e.g. arm-none-eabi-), which the toolset including this file sets.
# GCC_AR: the archiver, gcc-ar (the link-time optimisation plugin's wrapper) unless the toolset says otherwise.
GCC_AR  ?= gcc-ar
CC       = $(GCC_ROOT)$(GCC_PREFIX)gcc
LD       = $(GCC_ROOT)$(GCC_PREFIX)gcc
CXX      = $(GCC_ROOT)$(GCC_PREFIX)g++
AR       = $(GCC_ROOT)$(GCC_PREFIX)$(GCC_AR)
AS       = $(GCC_ROOT)$(GCC_PREFIX)as
NM       = $(GCC_ROOT)$(GCC_PREFIX)nm
SIZE     = $(GCC_ROOT)$(GCC_PREFIX)size
RANLIB   = $(GCC_ROOT)$(GCC_PREFIX)ranlib
OBJCOPY  = $(GCC_ROOT)$(GCC_PREFIX)objcopy
OBJDUMP  = $(GCC_ROOT)$(GCC_PREFIX)objdump
GDB      = $(GCC_ROOT)$(GCC_PREFIX)gdb
