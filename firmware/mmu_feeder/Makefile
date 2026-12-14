# MMU feeder firmware build.
# GNU Make and Arm GNU Toolchain are required on both Windows and Linux.

TOOLCHAIN_PREFIX ?= arm-none-eabi-
CC      := $(TOOLCHAIN_PREFIX)gcc
OBJCOPY := $(TOOLCHAIN_PREFIX)objcopy
SIZE    := $(TOOLCHAIN_PREFIX)size
OPENOCD ?= openocd
PYTHON ?= python3
HOST_CC ?= cc
STLINK_SERIAL ?=
OPENOCD_STLINK_SERIAL_CMD := $(if $(STLINK_SERIAL),-c "adapter serial $(STLINK_SERIAL)",)

PROJECT_NAME := mmu_feeder

MAINBOARD_NAME := btt_skr_1_4_turbo

MMU_FEEDER_BUILD := build/$(PROJECT_NAME)/$(MAINBOARD_NAME)

MMU_FEEDER_ELF := $(MMU_FEEDER_BUILD)/$(PROJECT_NAME).elf
MMU_FEEDER_MAP := $(MMU_FEEDER_BUILD)/$(PROJECT_NAME).map
MMU_FEEDER_BIN := $(MMU_FEEDER_BUILD)/firmware.bin
HOST_RUNTIME_TEST := build/runtime-tests
HOST_RUNTIME_TEST_SRC := tests/test_runtime.c
HOST_RUNTIME_SRCS := $(HOST_RUNTIME_TEST_SRC) \
                     src/runtime/scheduler.c \
                     src/runtime/work_queue.c
HOST_RUNTIME_CFLAGS := -std=c11 -Wall -Wextra -Werror -Isrc/include

HOST_FEEDER_TEST := build/feeder-tests
HOST_FEEDER_TEST_SRC := tests/test_feeder.c
FEEDER_STORAGE_SRCS := src/storage/fat_volume.c src/storage/feeder_settings.c
FEEDER_SRCS := src/feeder/feeder_state.c src/menu/feeder_menu.c src/menu/feeder_home.c src/menu/feeder_ui.c src/menu/encoder.c

MMU_FEEDER_SRCS_C := src/main.c $(FEEDER_SRCS) \
                    src/runtime/scheduler.c \
                    src/runtime/work_queue.c \
                    src/storage/sd_card.c \
                    $(FEEDER_STORAGE_SRCS) \
                    src/hal/clock.c \
                    src/hal/gpio.c \
                    src/hal/hal.c \
                    src/hal/i2c.c \
                    src/sensors/ads1015.c \
                    src/hal/uart.c \
                    src/hal/temperature.c \
                    src/hal/spi.c \
                    src/hal/neopixel.c \
                    src/menu/feeder_panel.c \
                    src/display/display.c \
                    src/display/display_font.c
MMU_FEEDER_SRCS_S := src/startup.s

MMU_FEEDER_OBJS := $(patsubst %.c,$(MMU_FEEDER_BUILD)/%.o,$(MMU_FEEDER_SRCS_C)) \
                  $(patsubst %.s,$(MMU_FEEDER_BUILD)/%.o,$(MMU_FEEDER_SRCS_S))

CPUFLAGS := -mcpu=cortex-m3 -mthumb
COMMON_CFLAGS := $(CPUFLAGS) -std=c11 -Wall -Wextra -Werror -Os \
                 -ffreestanding -fdata-sections -ffunction-sections
COMMON_ASFLAGS := $(CPUFLAGS) -ffreestanding
COMMON_LDFLAGS := $(CPUFLAGS) -nostdlib -Wl,--gc-sections

MMU_FEEDER_CFLAGS := $(COMMON_CFLAGS) \
                    -Isrc/include \
                    -Isrc/display \
                    -Isrc/runtime \
                    -Isrc/storage

MMU_FEEDER_LINKER := src/linker.ld

ifeq ($(OS),Windows_NT)
  define make_output_dir
	@if not exist "$(subst /,\,$(@D))" mkdir "$(subst /,\,$(@D))"
  endef
  define remove_build_dir
	@if exist "build" rmdir /S /Q "build"
  endef
  define remove_compile_db
	@if exist "compile_commands.json" del /Q "compile_commands.json"
  endef
else
  define make_output_dir
	@mkdir -p "$(@D)"
  endef
  define remove_build_dir
	@rm -rf "build"
  endef
  define remove_compile_db
	@rm -f "compile_commands.json"
  endef
endif

.DEFAULT_GOAL := all

.PHONY: all mmu_feeder flash clean print-config toolchain-check test compile-db

all: compile-db mmu_feeder

mmu_feeder: $(MMU_FEEDER_BIN)
	$(SIZE) $(MMU_FEEDER_ELF)

toolchain-check:
	$(CC) --version
	$(OBJCOPY) --version
	$(SIZE) --version

test: $(HOST_RUNTIME_TEST) $(HOST_FEEDER_TEST)
	$(HOST_RUNTIME_TEST)
	$(HOST_FEEDER_TEST)

$(HOST_FEEDER_TEST): $(HOST_FEEDER_TEST_SRC) $(FEEDER_SRCS) $(FEEDER_STORAGE_SRCS) src/include/feeder_state.h src/include/feeder_menu.h src/include/feeder_home.h src/include/feeder_ui.h src/include/encoder.h src/include/feeder_filament.h src/include/feeder_settings.h src/include/sd_card.h src/include/fat_volume.h
	$(call make_output_dir)
	$(HOST_CC) $(HOST_RUNTIME_CFLAGS) $(HOST_FEEDER_TEST_SRC) $(FEEDER_SRCS) $(FEEDER_STORAGE_SRCS) -o $@

$(HOST_RUNTIME_TEST): $(HOST_RUNTIME_SRCS)
	$(call make_output_dir)
	$(HOST_CC) $(HOST_RUNTIME_CFLAGS) $(HOST_RUNTIME_SRCS) -o $@

compile-db:
	$(PYTHON) tools/write_compile_commands.py \
	  $(CC) $(MMU_FEEDER_CFLAGS) --sources $(MMU_FEEDER_SRCS_C) -- \
	  $(HOST_CC) $(HOST_RUNTIME_CFLAGS) --sources $(HOST_RUNTIME_TEST_SRC) $(HOST_FEEDER_TEST_SRC)

# Program the raw application binary explicitly at 0x00004000. Do not pass an
# ELF to OpenOCD's LPC17xx "program" helper: it may treat the ELF container as
# raw bytes at address zero and overwrite the BTT bootloader.
flash: mmu_feeder
	$(OPENOCD) -f interface/stlink.cfg $(OPENOCD_STLINK_SERIAL_CMD) -f target/lpc17xx.cfg -c "adapter speed 1000; init; reset halt; flash write_image erase $(abspath $(MMU_FEEDER_BIN)) 0x00004000 bin; verify_image $(abspath $(MMU_FEEDER_BIN)) 0x00004000 bin; reset run; shutdown"

$(MMU_FEEDER_BIN): $(MMU_FEEDER_ELF)
	$(OBJCOPY) -O binary $< $@
	$(PYTHON) tools/lpc_vector_checksum.py $@

$(MMU_FEEDER_ELF): $(MMU_FEEDER_OBJS) $(MMU_FEEDER_LINKER)
	$(call make_output_dir)
	$(CC) $(MMU_FEEDER_OBJS) $(COMMON_LDFLAGS) -Wl,-Map=$(MMU_FEEDER_MAP) -T$(MMU_FEEDER_LINKER) -o $@

$(MMU_FEEDER_BUILD)/%.o: %.c
	$(call make_output_dir)
	$(CC) $(MMU_FEEDER_CFLAGS) -c $< -o $@

$(MMU_FEEDER_BUILD)/%.o: %.s
	$(call make_output_dir)
	$(CC) $(COMMON_ASFLAGS) -c $< -o $@

clean:
	$(call remove_build_dir)
	$(call remove_compile_db)

print-config:
	@echo PROJECT_NAME=$(PROJECT_NAME)
	@echo MAINBOARD_NAME=$(MAINBOARD_NAME)
	@echo CC=$(CC)
	@echo OPENOCD=$(OPENOCD)
	@echo PYTHON=$(PYTHON)
	@echo HOST_CC=$(HOST_CC)
	@echo STLINK_SERIAL=$(STLINK_SERIAL)
	@echo MMU_FEEDER_BIN=$(MMU_FEEDER_BIN)
