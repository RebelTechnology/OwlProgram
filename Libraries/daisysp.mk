# DaisySP (Electrosmith, MIT), the Libraries/DaisySP submodule.
daisysp_DIR       = $(BUILDROOT)/Libraries/DaisySP/Source
daisysp_SRC       = $(wildcard $(daisysp_DIR)/*/*.cpp)
daisysp_INCLUDES  = $(daisysp_DIR) $(addprefix $(daisysp_DIR)/,Control Drums Dynamics Effects Filters Noise PhysicalModeling Synthesis Utility)
ifneq ($(LIBTARGET),native)
# on the device and the web: OwlProgram's Source/custom_dsp.h in place of DaisySP's Utility/dsp.h
daisysp_DEFS      = -DDSY_CORE_DSP -DDSY_CUSTOM_DSP
endif
daisysp_WEB_WHOLE_ARCHIVE = yes
