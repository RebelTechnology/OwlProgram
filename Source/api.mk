# OwlProgram's patch API, in Source/: Patch, its parameters, resources, screens and the OWL's controls. It is part of
# the runtime, built with it whatever LIBS is. Included by Platforms/arm.mk, web.mk and host.mk.
# OpenWareLibrary.h includes OWL DSP's OwlDsp.h and these headers.
PATCHAPI_SRC     = ColourScreenPatch.cpp MonochromeScreenPatch.cpp PatchParameter.cpp Resource.cpp VoltsPerOctave.cpp
PATCHAPI_HEADERS = basicmaths.h ColourScreenPatch.h Control.h MonochromeScreenPatch.h OpenWareLibrary.h \
                   OpenWareMidiControl.h Patch.h PatchParameter.h Resource.h ScreenBuffer.h StompBox.h TemplatePatch.hpp \
                   VoltsPerOctave.h
