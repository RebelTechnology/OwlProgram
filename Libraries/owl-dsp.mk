# OWL DSP, the Libraries/owl-dsp submodule (github.com/RebelTechnology/owl-dsp), and on Cortex-M the CMSIS-DSP functions
# it uses. The default library. The patch API it is used with (Patch.h, PatchParameter, Resource, ...) is OwlProgram's
# own, in Source/.
OWL_DSP ?= $(BUILDROOT)/Libraries/owl-dsp
owl-dsp_DIR  = $(OWL_DSP)
owl-dsp_SRC  = $(wildcard $(owl-dsp_DIR)/src/*.c) $(wildcard $(owl-dsp_DIR)/src/*.cpp)
owl-dsp_INCLUDES = $(owl-dsp_DIR)/src $(owl-dsp_DIR)/third_party

ifeq ($(LIBTARGET),arm)
owl-dsp_INCLUDES += $(BUILDROOT)/Libraries/CMSIS/DSP/Include $(BUILDROOT)/Libraries/CMSIS/DSP/PrivateInclude
owl-dsp_DEFS = -DARM_MATH_LOOPUNROLL
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/TransformFunctions/arm_bitreversal2.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FastMathFunctions/arm_sin_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FastMathFunctions/arm_cos_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/CommonTables/arm_common_tables.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/CommonTables/arm_const_structs.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_conj_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_dot_prod_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_mag_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_mag_squared_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_mult_cmplx_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_mult_real_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/TransformFunctions/arm_cfft_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/TransformFunctions/arm_cfft_radix8_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/TransformFunctions/arm_rfft_fast_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/TransformFunctions/arm_rfft_init_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/TransformFunctions/arm_rfft_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/TransformFunctions/arm_cfft_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/TransformFunctions/arm_cfft_radix4_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_biquad_cascade_df1_init_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_biquad_cascade_df1_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_biquad_cascade_df2T_init_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_biquad_cascade_df2T_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_correlate_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_conv_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_conv_partial_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_lms_init_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_lms_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_lms_norm_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_lms_norm_init_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_init_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_decimate_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_decimate_init_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_interpolate_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_interpolate_init_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/SupportFunctions/arm_float_to_q31.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/SupportFunctions/arm_q31_to_float.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/SupportFunctions/arm_float_to_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/SupportFunctions/arm_q15_to_float.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/SupportFunctions/arm_copy_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/SupportFunctions/arm_fill_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/SupportFunctions/arm_q15_to_q31.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/SupportFunctions/arm_q31_to_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_abs_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_add_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_dot_prod_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_mult_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_negate_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_scale_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_sub_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_max_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_mean_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_min_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_power_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_rms_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_std_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_var_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FastMathFunctions/arm_sin_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FastMathFunctions/arm_cos_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FastMathFunctions/arm_sqrt_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_conj_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_dot_prod_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_mag_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_mag_squared_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_mult_cmplx_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/ComplexMathFunctions/arm_cmplx_mult_real_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_correlate_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_conv_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_conv_partial_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_lms_init_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_lms_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_lms_norm_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_lms_norm_init_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_init_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_decimate_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_decimate_init_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_interpolate_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/FilteringFunctions/arm_fir_interpolate_init_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/SupportFunctions/arm_copy_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/SupportFunctions/arm_fill_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_abs_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_add_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_dot_prod_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_mult_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_negate_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_scale_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_sub_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_shift_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_max_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_mean_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_min_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_power_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_rms_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_std_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/StatisticsFunctions/arm_var_q15.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_add_q31.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/BasicMathFunctions/arm_shift_q31.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/SupportFunctions/arm_fill_q31.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/MatrixFunctions/arm_mat_init_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/MatrixFunctions/arm_mat_add_f32.c
owl-dsp_SRC += $(BUILDROOT)/Libraries/CMSIS/DSP/Source/MatrixFunctions/arm_mat_mult_f32.c
# OWL's fast maths in place of the C library's: owl-dsp's owlmath.c defines sinf, expf, ..., linked ahead of the C
# library, so every call to them resolves there. OWLMATH=no keeps the C library's.
OWLMATH ?= yes
ifeq ($(OWLMATH),yes)
owl-dsp_LINK_SRC = $(owl-dsp_DIR)/src/owlmath.c
else
owl-dsp_SRC := $(filter-out %/owlmath.c,$(owl-dsp_SRC))
endif
else
# the FFT of the native and web builds
owl-dsp_SRC += $(owl-dsp_DIR)/third_party/kissfft/kiss_fft.c
owl-dsp_INCLUDES += $(owl-dsp_DIR)/third_party/kissfft
endif
