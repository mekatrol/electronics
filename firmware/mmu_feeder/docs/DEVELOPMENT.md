# Development Map

The SKR board foundation includes startup, linker, build scripts, scheduler,
queue, GPIO, UART, SPI, SD/FAT32 and display code. Review each component for the feeder before
relying on it. The onboard temperature ADC code is present but is not
a filament sensor implementation. Heater output pins are held low for safety.
USB CDC is not implemented.

| Area | Planned work |
|---|---|
| Build | Verify the single-image build and toolchain on this project. |
| Motor control | Verify five driver slots, pin mapping, enable polarity and current limits; implement bounded step/direction control. |
| Sensing | Verify ADS1015 and KY-035 wiring and electrical compatibility; implement I2C and sensor abstraction for other types. |
| Control | Implement five channel feed/retract, calibration, fault handling and preload. |
| Display | Adapt the Mini 12864 interface for channel status and preload. |
| Communications | Verify UART and SD; implement LPC1769 USB CDC as needed. |

Phase 1 is active. Its build exit check must be recorded for this project.
Physical bench results must be recorded for this project.
