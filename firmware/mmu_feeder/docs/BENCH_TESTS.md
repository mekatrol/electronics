# Bench Tests

Record the board revision, firmware commit, equipment, wiring, expected and
actual results, and pass/fail for each test. No tests have been performed for
this project yet. TODO: verify on hardware.

## Initial board bring-up

- [ ] Boot image and confirm motor enables and unused heater outputs are safe
      through reset, boot, watchdog reset and unhandled faults.
- [ ] Verify display connector wiring, reset states, display and controls.
- [ ] Verify tick timing, UART loopback, USB CDC, and SD mount/read.
- [ ] Verify I2C voltage levels, ADS1015 addresses and readings with known inputs.

## Feeder commissioning

- [ ] Verify five motor pin maps, direction, enable polarity and current limits
      before connecting the mechanism.
- [ ] Calibrate each filament sensor for tension and compression; test faults
      and disconnected sensors.
- [ ] Test preload, feed, retract, limits, timeouts and deliberate recovery.
- [ ] Test representative light and heavy full spools under supervision.
