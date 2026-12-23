"""Extra build flags for the STM32F407:
- turn on the Cortex-M4 hardware FPU for every compiled file and the link (FreeRTOS ARM_CM4F port);
- keep printf's floating-point support (newlib-nano drops it unless _printf_float is referenced).
"""
Import("env")

FPU_FLAGS = ["-mfpu=fpv4-sp-d16", "-mfloat-abi=hard"]

for scope in (env, DefaultEnvironment()):
    scope.Append(CCFLAGS=FPU_FLAGS, ASFLAGS=FPU_FLAGS, LINKFLAGS=FPU_FLAGS)
    scope.Append(LINKFLAGS=["-u", "_printf_float"])
