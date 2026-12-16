# The emscripten toolchain, for the web platform (Platforms/web.mk): emcc, em++ and emar from EMSDKROOT (their folder,
# with a trailing slash, or empty for the PATH, as emsdk_env sets it). Not a TOOLCHAIN choice: it builds only for the
# web.
EMCC     ?= $(EMSDKROOT)emcc
EMXX     ?= $(EMSDKROOT)em++
EMAR     ?= $(EMSDKROOT)emar
CC        = $(EMCC)
CXX       = $(EMCC)
AR        = $(EMAR)
