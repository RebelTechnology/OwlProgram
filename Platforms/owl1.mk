# OWL1: STM32F40x (Legacy OWL Pedal and OWL Modular)
PLATFORM   = owl1
ARCH_CPU   = cortex-m4
ARCH_FLAGS = -mcpu=$(ARCH_CPU) -mfloat-abi=hard -mfpu=fpv4-sp-d16
DEF_FLAGS  = -DSTM32F4XX -DARM_MATH_CM4 -D__FPU_PRESENT=1 -D__FPU_USED=1U
LDSCRIPT  ?= $(BUILDROOT)/Source/owl1.ld
include $(BUILDROOT)/Platforms/arm.mk
