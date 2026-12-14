# BTT SKR 1.4 Turbo

Phase 1 target for the LPC1769-based SKR 1.4 Turbo.

- Core: ARM Cortex-M3.
- Internal flash: 512 KiB.
- Application origin: `0x00004000` after the factory BTT bootloader.
- Phase 1 RAM: 32 KiB local SRAM; AHB SRAM banks are reserved for later work.
- Bootloader update filename: `firmware.bin`.

Startup and linking require hardware verification.

The current image includes clock, GPIO, watchdog, UART, onboard ADC, SPI/SD and
Mini 12864 bring-up code. USB CDC and feeder motor and sensor interfaces are
not implemented. Heater outputs are held low; verify all reset states and motor
connections on hardware before attaching loads.
