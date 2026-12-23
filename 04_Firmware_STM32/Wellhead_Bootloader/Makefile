###############################################################################
# Makefile for Wellhead_Bootloader (STM32F407VET6, 0x08000000, 32 KB max)
###############################################################################
TARGET    = Wellhead_Bootloader
BUILD_DIR = build

PREFIX  = arm-none-eabi-
CC      = $(PREFIX)gcc
AS      = $(PREFIX)gcc -x assembler-with-cpp
CP      = $(PREFIX)objcopy
SZ      = $(PREFIX)size
HEX     = $(CP) -O ihex
BIN     = $(CP) -O binary -S

THIRD_PARTY = ../ThirdParty
HAL_DIR     = $(THIRD_PARTY)/STM32F4xx_HAL_Driver
CMSIS_DIR   = $(THIRD_PARTY)/CMSIS

CPU    = -mcpu=cortex-m4
FPU    = -mfpu=fpv4-sp-d16
FLOAT  = -mfloat-abi=hard
MCU    = $(CPU) -mthumb $(FPU) $(FLOAT)

C_DEFS = \
-DUSE_HAL_DRIVER \
-DSTM32F407xx

C_INCLUDES = \
-I../Common \
-ICore/Inc \
-I$(HAL_DIR)/Inc \
-I$(CMSIS_DIR)/Device/ST/STM32F4xx/Include \
-I$(CMSIS_DIR)/Include

C_SOURCES = \
Core/Src/main.c \
Core/Src/boot_crc32.c \
Core/Src/boot_w25q64.c \
Core/Src/stm32f4xx_hal_msp.c \
Core/Src/stm32f4xx_it.c \
Core/Src/system_stm32f4xx.c \
Core/Src/syscalls.c \
$(HAL_DIR)/Src/stm32f4xx_hal.c \
$(HAL_DIR)/Src/stm32f4xx_hal_cortex.c \
$(HAL_DIR)/Src/stm32f4xx_hal_dma.c \
$(HAL_DIR)/Src/stm32f4xx_hal_dma_ex.c \
$(HAL_DIR)/Src/stm32f4xx_hal_flash.c \
$(HAL_DIR)/Src/stm32f4xx_hal_flash_ex.c \
$(HAL_DIR)/Src/stm32f4xx_hal_gpio.c \
$(HAL_DIR)/Src/stm32f4xx_hal_pwr.c \
$(HAL_DIR)/Src/stm32f4xx_hal_pwr_ex.c \
$(HAL_DIR)/Src/stm32f4xx_hal_rcc.c \
$(HAL_DIR)/Src/stm32f4xx_hal_rcc_ex.c \
$(HAL_DIR)/Src/stm32f4xx_hal_spi.c \
$(HAL_DIR)/Src/stm32f4xx_hal_uart.c

ASM_SOURCES = \
$(CMSIS_DIR)/Device/ST/STM32F4xx/Source/Templates/gcc/startup_stm32f407xx.s

OPT     = -Os
CFLAGS  = $(MCU) $(C_DEFS) $(C_INCLUDES) $(OPT) -Wall -fdata-sections -ffunction-sections -std=gnu11
ASFLAGS = $(MCU) $(OPT) -Wall -fdata-sections -ffunction-sections

LDSCRIPT = STM32F407VETX_BOOT.ld
LIBS     = -lc -lm -lnosys
LDFLAGS  = $(MCU) --specs=nano.specs --specs=nosys.specs -T$(LDSCRIPT) $(LIBS) \
           -Wl,-Map=$(BUILD_DIR)/$(TARGET).map,--cref -Wl,--gc-sections

OBJECTS  = $(addprefix $(BUILD_DIR)/,$(notdir $(C_SOURCES:.c=.o)))
vpath %.c $(sort $(dir $(C_SOURCES)))
OBJECTS += $(addprefix $(BUILD_DIR)/,$(notdir $(ASM_SOURCES:.s=.o)))
vpath %.s $(sort $(dir $(ASM_SOURCES)))

all: $(BUILD_DIR)/$(TARGET).elf $(BUILD_DIR)/$(TARGET).hex $(BUILD_DIR)/$(TARGET).bin

$(BUILD_DIR)/%.o: %.c Makefile | $(BUILD_DIR)
	$(CC) -c $(CFLAGS) -Wa,-a,-ad,-alms=$(BUILD_DIR)/$(notdir $(<:.c=.lst)) $< -o $@

$(BUILD_DIR)/%.o: %.s Makefile | $(BUILD_DIR)
	$(AS) -c $(ASFLAGS) $< -o $@

$(BUILD_DIR)/$(TARGET).elf: $(OBJECTS) Makefile $(LDSCRIPT)
	$(CC) $(OBJECTS) $(LDFLAGS) -o $@
	$(SZ) $@

$(BUILD_DIR)/%.hex: $(BUILD_DIR)/%.elf | $(BUILD_DIR)
	$(HEX) $< $@

$(BUILD_DIR)/%.bin: $(BUILD_DIR)/%.elf | $(BUILD_DIR)
	$(BIN) $< $@

$(BUILD_DIR):
	mkdir -p $@

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all clean
