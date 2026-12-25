# OWL3: STM32H7 (Genius, Xibeca)
PLATFORM   = owl3
ARCH_CPU   = cortex-m7
ARCH_FLAGS = -mcpu=$(ARCH_CPU) -mfloat-abi=hard -mfpu=fpv5-d16
DEF_FLAGS  = -DSTM32H7XX -DARM_MATH_CM7 -D__FPU_PRESENT=1 -D__FPU_USED=1U
LDSCRIPT  ?= $(BUILDROOT)/Source/owl3.ld
include $(BUILDROOT)/Platforms/arm.mk
