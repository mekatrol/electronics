/* The board wiring map expressed as processor pin numbers. Display pins
 * connect to the EXP panel connectors. SD pins here refer to the onboard
 * card slot. The heater, fan and temperature names describe the original
 * board connectors.
 */

#ifndef PINS_H
#define PINS_H

/*
 * LPC1769 pins are encoded as (port * 32 + bit). These assignments follow the
 * published SKR 1.4 Turbo convention.
 * TODO: verify each signal and its inactive level on the actual controller.
 */
#define LPC_PIN(port, bit) (((port) * 32u) + (bit))

/* The Feeder 2 bench test confirmed that on the Y socket DIR low retracts
 * and DIR high feeds, increasing Hall counts over the measured useful travel.
 * All five feeders use this mapping because the owner reports matching
 * assemblies. TODO: verify on hardware during concurrent motion tests.
 */
enum {
  BOARD_FEEDER_DIR_RETRACT_HIGH = 0, /* Drive DIR low to retract. */
  BOARD_FEEDER_DIR_FEED_HIGH = 1, /* Drive DIR high to feed. */
};

/* Native USB full-speed differential pair and pull-up control.
 * TODO: verify P2.9 connection and pull-up behavior on the fitted board.
 */
enum {
  BOARD_USB_DP_PIN = LPC_PIN(0u, 29u),
  BOARD_USB_DM_PIN = LPC_PIN(0u, 30u),
  BOARD_USB_CONNECT_PIN = LPC_PIN(2u, 9u),
};

enum {
  /* EXP display signal assignments include clock, controller commands and
   * encoder inputs.
   */
  BOARD_DISPLAY_SPI_CLOCK_PIN = LPC_PIN(0u, 15u),
  BOARD_DISPLAY_SPI_MOSI_PIN = LPC_PIN(0u, 18u),
  BOARD_DISPLAY_ENCODER_BUTTON_PIN = LPC_PIN(0u, 28u),
  BOARD_DISPLAY_BEEPER_PIN = LPC_PIN(1u, 30u),
  BOARD_DISPLAY_CHIP_SELECT_PIN = LPC_PIN(1u, 18u),
  BOARD_DISPLAY_DATA_COMMAND_PIN = LPC_PIN(1u, 19u),
  BOARD_DISPLAY_RESET_PIN = LPC_PIN(1u, 20u),
  BOARD_DISPLAY_NEOPIXEL_DATA_PIN = LPC_PIN(1u, 21u),
  BOARD_DISPLAY_SD_DETECT_PIN = LPC_PIN(1u, 31u),
  BOARD_DISPLAY_ENCODER_A_PIN = LPC_PIN(3u, 26u),
  BOARD_DISPLAY_ENCODER_B_PIN = LPC_PIN(3u, 25u),
  /* Driver socket logic inputs. STEP advances the driver, DIR selects
   * direction and ENABLE is expected to be inactive high.
   * TODO: verify on hardware, including polarity and levels during reset.
   */
  BOARD_X_STEP_PIN = LPC_PIN(2u, 2u),
  BOARD_X_DIR_PIN = LPC_PIN(2u, 6u),
  BOARD_X_ENABLE_PIN = LPC_PIN(2u, 1u),
  /* Shared transmit/receive line routed by the driver UART jumper.
   * TODO: verify on hardware with the TMC2209 V1.2 installed.
   */
  BOARD_X_DRIVER_UART_PIN = LPC_PIN(1u, 10u),
  /* Dedicated single-wire driver UART routes for the remaining sockets.
   * TODO: verify on hardware with the correct UART jumpers installed.
   */
  BOARD_Y_DRIVER_UART_PIN = LPC_PIN(1u, 9u),
  BOARD_Z_DRIVER_UART_PIN = LPC_PIN(1u, 8u),
  BOARD_E0_DRIVER_UART_PIN = LPC_PIN(1u, 4u),
  BOARD_E1_DRIVER_UART_PIN = LPC_PIN(1u, 1u),
  BOARD_Y_STEP_PIN = LPC_PIN(0u, 19u),
  BOARD_Y_DIR_PIN = LPC_PIN(0u, 20u),
  BOARD_Y_ENABLE_PIN = LPC_PIN(2u, 8u),
  BOARD_Z_STEP_PIN = LPC_PIN(0u, 22u),
  BOARD_Z_DIR_PIN = LPC_PIN(2u, 11u),
  BOARD_Z_ENABLE_PIN = LPC_PIN(0u, 21u),
  BOARD_E0_STEP_PIN = LPC_PIN(2u, 13u),
  BOARD_E0_DIR_PIN = LPC_PIN(0u, 11u),
  BOARD_E0_ENABLE_PIN = LPC_PIN(2u, 12u),
  BOARD_E1_STEP_PIN = LPC_PIN(1u, 15u),
  BOARD_E1_DIR_PIN = LPC_PIN(1u, 14u),
  BOARD_E1_ENABLE_PIN = LPC_PIN(1u, 16u),
  /* Power-switch outputs are named for the original loads and kept inactive
   * by the firmware.
   */
  BOARD_HEATER_0_PIN = LPC_PIN(2u, 7u),
  BOARD_HEATER_1_PIN = LPC_PIN(2u, 4u),
  BOARD_HEATED_BED_PIN = LPC_PIN(2u, 5u),
  BOARD_FAN_0_PIN = LPC_PIN(2u, 3u),
  /* Original thermistor connectors route to analog inputs on the
   * microcontroller.
   */
  BOARD_TEMPERATURE_0_PIN = LPC_PIN(0u, 23u),
  BOARD_TEMPERATURE_1_PIN = LPC_PIN(0u, 24u),
  BOARD_TEMPERATURE_BED_PIN = LPC_PIN(0u, 25u),
  /* I2C carries ADC traffic over separate data and clock wires.
   */
  BOARD_I2C_SDA_PIN = LPC_PIN(0u, 0u),
  BOARD_I2C_SCL_PIN = LPC_PIN(0u, 1u),
  /* UART has one transmit wire and one receive wire.
   */
  BOARD_UART_TX_PIN = LPC_PIN(0u, 2u),
  BOARD_UART_RX_PIN = LPC_PIN(0u, 3u),
  /* The onboard card shares one SPI clock between transmit and receive and
   * has separate data lines.
   */
  BOARD_SD_CHIP_SELECT_PIN = LPC_PIN(0u, 6u),
  BOARD_SD_SPI_CLOCK_PIN = LPC_PIN(0u, 7u),
  BOARD_SD_SPI_MISO_PIN = LPC_PIN(0u, 8u),
  BOARD_SD_SPI_MOSI_PIN = LPC_PIN(0u, 9u),
  BOARD_SD_DETECT_PIN = LPC_PIN(0u, 27u),
};

#endif // PINS_H
