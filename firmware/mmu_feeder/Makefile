# MMU feeder firmware build.
# GNU Make and Arm GNU Toolchain are required on both Windows and Linux.

# Select the cross-compiler and binary utilities for the ARM target. HOST_CC
# builds tests for the computer running Make. Override tools on the command
# line when they are installed under different names.
TOOLCHAIN_PREFIX ?= arm-none-eabi-
CC      := $(TOOLCHAIN_PREFIX)gcc
OBJCOPY := $(TOOLCHAIN_PREFIX)objcopy
SIZE    := $(TOOLCHAIN_PREFIX)size
OPENOCD ?= openocd
# Native Windows Python commonly publishes python.exe. Linux and WSL use
# python3 to select Python 3 explicitly. A caller can override either default.
ifeq ($(OS),Windows_NT)
  PYTHON ?= python
else
  PYTHON ?= python3
endif
HOST_CC ?= cc
STLINK_SERIAL ?=
OPENOCD_STLINK_SERIAL_CMD := $(if $(STLINK_SERIAL),-c "adapter serial $(STLINK_SERIAL)",)

PROJECT_NAME := mmu_feeder

MAINBOARD_NAME := btt_skr_1_4_turbo

# Group artifacts under the project and board names. The ELF is the linked
# executable and the map explains address placement. The raw binary is what
# the bootloader can install.
MMU_FEEDER_BUILD := build/$(PROJECT_NAME)/$(MAINBOARD_NAME)

MMU_FEEDER_ELF := $(MMU_FEEDER_BUILD)/$(PROJECT_NAME).elf
MMU_FEEDER_MAP := $(MMU_FEEDER_BUILD)/$(PROJECT_NAME).map
MMU_FEEDER_BIN := $(MMU_FEEDER_BUILD)/firmware.bin
# Build a separate executable for the scheduler and queue tests. These modules
# use no LPC1769 registers.
HOST_RUNTIME_TEST := build/runtime-tests
HOST_RUNTIME_TEST_SRC := tests/test_runtime.c
HOST_RUNTIME_SRCS := $(HOST_RUNTIME_TEST_SRC) \
                     src/runtime/scheduler.c \
                     src/runtime/work_queue.c
HOST_RUNTIME_CFLAGS := -std=c11 -Wall -Wextra -Werror -Isrc/include

# Share controller, menu and filesystem sources with the target build. The
# host test supplies an in-memory substitute for the card driver.
HOST_FEEDER_TEST := build/feeder-tests
HOST_FEEDER_TEST_SRC := tests/test_feeder.c
# Link the timing protocol and shadow controller against mock USB, ADC and clock functions.
HOST_TIMING_TEST := build/feeder-timing-tests
FEEDER_P_SRC := src/feeder/feeder_proportional.c
HOST_TIMING_SRCS := tests/test_feeder_timing.c src/feeder/feeder_timing.c $(FEEDER_P_SRC)
FEEDER_STORAGE_SRCS := src/storage/fat_volume.c src/storage/feeder_settings.c
# Build the home compositor and its artwork on the host for pixel tests.
FEEDER_SRCS := src/feeder/feeder_state.c src/menu/feeder_menu.c src/menu/feeder_home.c src/display/feeder_icons.c src/menu/feeder_ui.c src/menu/status_message.c src/menu/encoder.c

# Include the portable modules and add the board-specific peripherals and
# startup assembly for the firmware image.
MMU_FEEDER_SRCS_C := src/main.c $(FEEDER_SRCS) \
                    src/runtime/scheduler.c \
                    src/runtime/work_queue.c \
                    src/storage/sd_card.c \
                    $(FEEDER_STORAGE_SRCS) \
                    src/hal/clock.c \
                    src/hal/gpio.c \
                    src/hal/hal.c \
                    src/hal/stepper.c \
                    src/hal/tmc2209.c \
                    src/hal/i2c.c \
                    src/sensors/ads1015.c \
                    src/feeder/feeder_timing.c \
                    $(FEEDER_P_SRC) \
                    src/hal/uart.c \
                    src/hal/usb_cdc.c \
                    src/hal/temperature.c \
                    src/hal/spi.c \
                    src/hal/neopixel.c \
                    src/menu/feeder_panel.c \
                    src/display/display.c \
                    src/display/display_font.c
MMU_FEEDER_SRCS_S := src/startup.s

# Mirror each source path in the build directory so objects with the same
# basename in different folders stay distinct.
MMU_FEEDER_OBJS := $(patsubst %.c,$(MMU_FEEDER_BUILD)/%.o,$(MMU_FEEDER_SRCS_C)) \
                  $(patsubst %.s,$(MMU_FEEDER_BUILD)/%.o,$(MMU_FEEDER_SRCS_S))

# The Cortex-M3 executes Thumb instructions. Freestanding compilation avoids
# assuming a host runtime. Per-function and per-data sections let the linker
# discard unused code and data.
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

# These macros translate filesystem operations into commands understood by the
# host shell. Make expands the target directory inside each recipe.
ifeq ($(OS),Windows_NT)
  # These recipes use cmd.exe builtins. Portable Make can find a bundled
  # Unix shell on PATH, so select the matching recipe shell explicitly.
  SHELL := cmd.exe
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

# Provide the compilation database for the editor and then build the firmware.
# The mmu_feeder target can also be used on its own.
all: compile-db mmu_feeder

mmu_feeder: $(MMU_FEEDER_BIN)
	$(SIZE) $(MMU_FEEDER_ELF)

# Print versions to confirm which binaries are selected by the toolchain
# prefix.
toolchain-check:
	$(CC) --version
	$(OBJCOPY) --version
	$(SIZE) --version

# Build and execute the host test programs without downloading anything to
# the board.
test: $(HOST_RUNTIME_TEST) $(HOST_FEEDER_TEST) $(HOST_TIMING_TEST)
	$(HOST_RUNTIME_TEST)
	$(HOST_FEEDER_TEST)
	$(HOST_TIMING_TEST)

# Rebuild the mock protocol test when its sources or hardware interfaces change.
$(HOST_TIMING_TEST): $(HOST_TIMING_SRCS) src/include/feeder_state.h src/include/feeder_timing.h src/include/feeder_proportional.h src/include/usb_cdc.h src/include/ads1015.h src/include/hal.h src/include/feeder_panel.h src/include/feeder_settings.h
	$(call make_output_dir)
	$(HOST_CC) $(HOST_RUNTIME_CFLAGS) $(HOST_TIMING_SRCS) -o $@

# Rebuild the feeder tests when their listed sources or public headers change.
# Link the host card substitutes from the test file.
$(HOST_FEEDER_TEST): $(HOST_FEEDER_TEST_SRC) $(FEEDER_SRCS) $(FEEDER_STORAGE_SRCS) src/include/feeder_state.h src/include/feeder_menu.h src/include/feeder_home.h src/include/feeder_icons.h src/include/feeder_ui.h src/include/display.h src/include/encoder.h src/include/feeder_filament.h src/include/feeder_settings.h src/include/status_message.h src/include/sd_card.h src/include/fat_volume.h
	$(call make_output_dir)
	$(HOST_CC) $(HOST_RUNTIME_CFLAGS) $(HOST_FEEDER_TEST_SRC) $(FEEDER_SRCS) $(FEEDER_STORAGE_SRCS) -o $@

# Compile and link the runtime tests as a single native executable.
$(HOST_RUNTIME_TEST): $(HOST_RUNTIME_SRCS)
	$(call make_output_dir)
	$(HOST_CC) $(HOST_RUNTIME_CFLAGS) $(HOST_RUNTIME_SRCS) -o $@

# Pass distinct target and host compiler argument groups so the editor
# resolves headers and target flags for each file.
compile-db:
	$(PYTHON) tools/write_compile_commands.py \
	  $(CC) $(MMU_FEEDER_CFLAGS) --sources $(MMU_FEEDER_SRCS_C) -- \
	  $(HOST_CC) $(HOST_RUNTIME_CFLAGS) --sources $(HOST_RUNTIME_TEST_SRC) $(HOST_FEEDER_TEST_SRC)

# Program the raw application binary explicitly at 0x00004000. Do not pass an
# ELF to OpenOCD's LPC17xx "program" helper: it may treat the ELF container as
# raw bytes at address zero and overwrite the BTT bootloader.
flash: mmu_feeder
	$(OPENOCD) -f interface/stlink.cfg $(OPENOCD_STLINK_SERIAL_CMD) -f target/lpc17xx.cfg -c "adapter speed 1000; init; reset halt; flash write_image erase $(abspath $(MMU_FEEDER_BIN)) 0x00004000 bin; verify_image $(abspath $(MMU_FEEDER_BIN)) 0x00004000 bin; reset run; shutdown"

# Extract the raw bytes, then insert the vector checksum expected by the LPC
# boot process.
$(MMU_FEEDER_BIN): $(MMU_FEEDER_ELF)
	$(OBJCOPY) -O binary $< $@
	$(PYTHON) tools/lpc_vector_checksum.py $@

# Link the object files at the flash and RAM addresses defined in the board
# linker script and emit a map for inspection. Link GCC's arithmetic support
# after the firmware objects for the PID controller's wide integer divisions.
# Startup and memory initialization still come from the firmware.
$(MMU_FEEDER_ELF): $(MMU_FEEDER_OBJS) $(MMU_FEEDER_LINKER) Makefile
	$(call make_output_dir)
	$(CC) $(MMU_FEEDER_OBJS) $(COMMON_LDFLAGS) -Wl,-Map=$(MMU_FEEDER_MAP) -T$(MMU_FEEDER_LINKER) -lgcc -o $@

# Compile a C translation unit into its corresponding object without linking
# it yet. Rebuild on controller layout changes so all users of the shared
# settings structs agree on their size and member offsets.
$(MMU_FEEDER_BUILD)/%.o: %.c src/include/feeder_state.h
	$(call make_output_dir)
	$(CC) $(MMU_FEEDER_CFLAGS) -c $< -o $@

# Assemble the startup file with the same CPU instruction settings as the C
# sources.
$(MMU_FEEDER_BUILD)/%.o: %.s
	$(call make_output_dir)
	$(CC) $(COMMON_ASFLAGS) -c $< -o $@

# Delete generated build artifacts and the compilation database for a fresh
# build.
clean:
	$(call remove_build_dir)
	$(call remove_compile_db)

# Show the effective tools and output path to help diagnose environment or IDE
# configuration.
print-config:
	@echo PROJECT_NAME=$(PROJECT_NAME)
	@echo MAINBOARD_NAME=$(MAINBOARD_NAME)
	@echo CC=$(CC)
	@echo OPENOCD=$(OPENOCD)
	@echo PYTHON=$(PYTHON)
	@echo HOST_CC=$(HOST_CC)
	@echo STLINK_SERIAL=$(STLINK_SERIAL)
	@echo MMU_FEEDER_BIN=$(MMU_FEEDER_BIN)
