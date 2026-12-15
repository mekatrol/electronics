/* TMC2209 configuration for the selected SKR socket. Each socket has a half-duplex
 * UART (one shared transmit/receive wire). Timer 1 clocks the GPIO serial
 * state machine and Timer 0 remains available for STEP pulse generation.
 * The foreground sends a bounded register sequence and checks IFCNT, the
 * driver's counter of accepted writes. The panel uses this sequence at boot
 * with the motor disabled and again before allowing the socket to energize.
 * During the stall test it uses the same transport to read motor load.
 */
#include <stdint.h>

#include "board_pins.h"
#include "clock.h"
#include "feeder_state.h"
#include "gpio.h"
#include "hal.h"
#include "tmc2209.h"

#define TMC_PCONP (*(volatile uint32_t *)0x400FC0C4u)
#define TMC_PCLKSEL0 (*(volatile uint32_t *)0x400FC1A8u)
#define TIMER1_IR (*(volatile uint32_t *)0x40008000u)
#define TIMER1_TCR (*(volatile uint32_t *)0x40008004u)
#define TIMER1_PR (*(volatile uint32_t *)0x4000800Cu)
#define TIMER1_MCR (*(volatile uint32_t *)0x40008014u)
#define TIMER1_MR0 (*(volatile uint32_t *)0x40008018u)
#define TIMER1_CTCR (*(volatile uint32_t *)0x40008070u)
#define NVIC_ISER0 (*(volatile uint32_t *)0xE000E100u)
#define NVIC_ICPR0 (*(volatile uint32_t *)0xE000E280u)

enum {
  TIMER1_POWER = 1u << 2u, /* System control power bit for Timer 1. */
  TIMER1_CLOCK_MASK = 3u << 4u, /* Clear clock field for CPU clock / 4. */
  TIMER1_IRQ_BIT = 1u << 2u, /* External interrupt 2 on the LPC1769. */
  TIMER_CLOCK_DIVISOR = 4u, /* CPU clocks per Timer 1 peripheral clock. */
  US_PER_SECOND = 1000000u, /* Convert 30 MHz peripheral clock to 1 MHz. */
  TIMER_OFF = 0u, /* Stop the counter, or select timer input in CTCR. */
  TIMER_START = 1u, /* Enable the timer and prescale counters. */
  TIMER_RESET = 2u, /* Hold both counters at zero. */
  TIMER_MATCH_FLAG = 1u, /* Match zero interrupt, cleared by writing one. */
  TIMER_ALL_FLAGS = 0x3Fu, /* All implemented match and capture flags. */
  TIMER_PERIODIC = 3u, /* Interrupt and reset the counters on match zero. */

  SAMPLE_US = 13u, /* 8 samples/bit gives 104 us/bit, about 9600 baud. */
  SAMPLES_PER_BIT = 8u, /* Resolve each start bit to one eighth of a bit. */
  HALF_BIT_SAMPLES = 4u, /* Sample in the middle of start/data/stop bits. */
  REPLY_LIMIT_SAMPLES = 1800u, /* 23.4 ms including maximum reply delay. */
  INTER_FRAME_MS = 3u, /* Release the bus for at least 12 bit times. */
  DATA_BITS = 8u, /* UART sends eight payload bits, least significant first. */
  SERIAL_STOP_BIT = DATA_BITS + 1u, /* Start is position zero, stop is ninth. */

  SYNC_BYTE = 0x05u, /* TMC2209 sync nibble with reserved bits zero. */
  DRIVER_NODE = 0u, /* Address with MS1 and MS2 low, standard single-driver setup. */
  REPLY_ADDRESS = 0xFFu, /* Replies address the UART master. */
  REG_GCONF = 0x00u, /* Global configuration, readable and writable. */
  REG_IFCNT = 0x02u, /* Accepted write counter, wraps modulo 256. */
  REG_IHOLD_IRUN = 0x10u, /* Write-only hold and run current register. */
  REG_TPWMTHRS = 0x13u, /* Upper StealthChop velocity threshold. */
  REG_SG_RESULT = 0x41u, /* Read-only StallGuard4 torque headroom indicator. */
  REG_COOLCONF = 0x42u, /* CoolStep automatic current scaling settings. */
  STALL_RESULT_MASK = 0x3FFu, /* SG_RESULT occupies bits 9 through 0. */
  STEALTHCHOP_ALL_SPEEDS = 0u, /* TPWMTHRS zero prevents a speed-based mode switch. */
  COOLSTEP_DISABLED = 0u, /* SEMIN zero keeps the configured run current fixed. */
  REG_CHOPCONF = 0x6Cu, /* Read/write motor chopper settings, including STEP resolution. */
  WRITE_FLAG = 0x80u, /* High register-address bit selects writes. */
  CRC_POLY = 0x07u, /* CRC-8/ATM, processing each input byte LSB first. */
  CRC_TOP_BIT = 0x80u, /* Bit shifted out of the CRC accumulator. */
  READ_SIZE = 4u, /* Sync, node, register and CRC. */
  LONG_SIZE = 8u, /* Full response or write with four big-endian data bytes. */
  FRAME_SYNC = 0u, /* Offset of sync byte. */
  FRAME_ADDRESS = 1u, /* Offset of destination byte. */
  FRAME_REGISTER = 2u, /* Offset of register and write flag. */
  FRAME_DATA_HIGH = 3u, /* Offset of most significant register byte. */
  FRAME_DATA_LOW = 6u, /* Offset of least significant register byte. */
  GCONF_ANALOG = 1u << 0u, /* Use the carrier's VREF potentiometer. */
  GCONF_INTERNAL_SENSE = 1u << 1u, /* Clear for the V1.2 external resistors. */
  GCONF_SPREADCYCLE = 1u << 2u, /* Clear to select quiet StealthChop current control. */
  GCONF_UART_MODE = 1u << 6u, /* Disable power-down pin function on PDN_UART. */
  GCONF_REGISTER_MICROSTEPS = 1u << 7u, /* Select CHOPCONF.MRES over the MS1/MS2 pin straps. */
  GCONF_TEST_MODE = 1u << 9u, /* Keep ENN operating normally. */
  CHOPCONF_MRES_SHIFT = 24u, /* MRES starts at bit 24 of CHOPCONF. */
  CHOPCONF_MRES_MASK = 0xFu << CHOPCONF_MRES_SHIFT, /* MRES occupies bits 27 through 24. */
  TMC2209_MRES_EIGHTH_STEP = 5u, /* MRES 5 gives eight STEP pulses per motor full step, matching node 0 straps. */
  RUN_CURRENT_SHIFT = 8u, /* IRUN occupies bits 12 through 8. */
  EXPECTED_WRITES = 3u, /* Confirm writes to IHOLD_IRUN, CHOPCONF and GCONF. */
  STALL_EXPECTED_WRITES = EXPECTED_WRITES + 2u, /* Also verify TPWMTHRS and COOLCONF. */
};

/* The timer owns an active datagram. Foreground reads frame results only
 * after the timer stops and publishes a terminal state.
 */
typedef enum {
  WIRE_IDLE,
  WIRE_TX,
  WIRE_RX_START,
  WIRE_RX_DATA,
  WIRE_DONE,
  WIRE_ERROR,
} wire_state_t;

typedef enum {
  CONFIG_IDLE,
  CONFIG_COUNTER,
  CONFIG_GLOBAL,
  CONFIG_CHOPPER,
  CONFIG_WRITE_CURRENT,
  CONFIG_WRITE_CHOPPER,
  CONFIG_WRITE_GLOBAL,
  CONFIG_WRITE_PWM_THRESHOLD,
  CONFIG_WRITE_COOLSTEP,
  CONFIG_VERIFY,
  STALL_READ, /* One load read using the just-configured UART pin. */
} config_stage_t;

static volatile wire_state_t wire;
static volatile uint8_t tx[LONG_SIZE]; /* Request bytes, written by foreground. */
static volatile uint8_t rx[LONG_SIZE]; /* Reply bytes, written in the ISR. */
static volatile uint8_t tx_size; /* Number of request bytes to transmit. */
static volatile uint8_t byte_index; /* Byte position in the active direction. */
static volatile uint8_t bit_index; /* Start/data/stop position within a byte. */
static volatile uint8_t ticks_to_bit; /* Timer samples until next bit event. */
static volatile uint16_t samples_left; /* Remaining response time budget. */
static volatile bool received_start; /* Waiting for the center of a low start. */

/* Each socket has its own GPIO wire. A single configuration sequence owns
 * Timer 1 until it ends or is canceled.
 */
static const uint32_t uart_pins[STEPPER_CHANNEL_COUNT] = {
    [STEPPER_X] = BOARD_X_DRIVER_UART_PIN,
    [STEPPER_Y] = BOARD_Y_DRIVER_UART_PIN,
    [STEPPER_Z] = BOARD_Z_DRIVER_UART_PIN,
    [STEPPER_E0] = BOARD_E0_DRIVER_UART_PIN,
    [STEPPER_E1] = BOARD_E1_DRIVER_UART_PIN,
};
static uint32_t uart_pin; /* GPIO encoded pin, fixed while a frame is active. */
static uint8_t current_scale; /* Hardware field, requested fraction minus one. */
static config_stage_t stage; /* Foreground register-sequence position. */
static uint8_t initial_count; /* IFCNT before the verified configuration writes. */
static bool configure_stall; /* True when the active setup selects StallGuard operation. */
static bool stall_ready; /* True after verified stall setup, until cancellation or failure. */
static uint32_t global_config; /* GCONF with UART and register-selected microstepping enabled. */
static uint32_t chopper_config; /* CHOPCONF with the chosen MRES and other fields preserved. */
static bool in_gap; /* Foreground has observed the frame finish. */
static uint32_t gap_start_ms; /* Timestamp for inter-frame bus idle guard. */

static uint8_t frame_crc(const volatile uint8_t *frame, uint8_t length) {
  uint8_t crc = 0u;
  /* Each input byte enters least-significant-bit first. The top bit of
   * the accumulator determines whether the polynomial is applied.
   */
  for (uint8_t index = 0u; index < length; ++index) {
    uint8_t data = frame[index];
    for (uint8_t bit = 0u; bit < DATA_BITS; ++bit) {
      bool const feedback = ((crc & CRC_TOP_BIT) != 0u) != ((data & 1u) != 0u);
      crc = (uint8_t)(crc << 1u);
      if (feedback) {
        crc ^= CRC_POLY;
      }
      data >>= 1u;
    }
  }
  return crc;
}

static void finish_wire(wire_state_t result) {
  /* Stop sampling, release the wire and then publish the terminal state. */
  TIMER1_TCR = TIMER_OFF;
  gpio_configure_input(uart_pin, true);
  wire = result;
}

static void start_frame(uint8_t reg, bool write, uint32_t value) {
  /* Prepare the byte buffer while Timer 1 is stopped. Register data is
   * big endian across bytes, even though UART sends bits LSB first.
   */
  tx[FRAME_SYNC] = SYNC_BYTE;
  tx[FRAME_ADDRESS] = DRIVER_NODE;
  tx[FRAME_REGISTER] = reg | (write ? WRITE_FLAG : 0u);
  tx_size = write ? LONG_SIZE : READ_SIZE;
  if (write) {
    for (uint8_t index = FRAME_DATA_LOW; index >= FRAME_DATA_HIGH; --index) {
      tx[index] = (uint8_t)value;
      value >>= DATA_BITS;
    }
  }
  tx[tx_size - 1u] = frame_crc(tx, tx_size - 1u);

  /* The first interrupt emits the start bit after the wire is driven high. */
  gpio_configure_output(uart_pin, true);
  byte_index = 0u;
  bit_index = 0u;
  ticks_to_bit = 1u;
  in_gap = false;
  wire = WIRE_TX;
  TIMER1_TCR = TIMER_RESET;
  TIMER1_IR = TIMER_MATCH_FLAG;
  NVIC_ICPR0 = TIMER1_IRQ_BIT;
  TIMER1_TCR = TIMER_START;
}

bool tmc2209_supported(stepper_channel_t channel) {
  /* The owner reports matching TMC2209 modules on all five sockets.
   * Support each mapped socket, but require a successful configuration
   * transaction on its own UART wire before the panel enables it.
   * TODO: verify on hardware the UART jumpers, enable polarity and
   * reference current on each socket.
   */
  return (unsigned)channel < STEPPER_CHANNEL_COUNT;
}

bool tmc2209_configure(stepper_channel_t channel, uint8_t current, bool stall_test) {
  /* Reject unsupported sockets before driving their UART GPIO. The check
   * also prevents an invalid index or current register encoding. A zero
   * setting keeps the driver disabled because the scale register starts
   * at 1/32, encoded as field value zero.
   */
  if (!tmc2209_supported(channel) || stage != CONFIG_IDLE ||
      hal_fault_latched() || current < FEEDER_CURRENT_HARDWARE_MIN ||
      current > FEEDER_CURRENT_MAX) {
    return false;
  }
  /* Bind the transaction to the chosen socket. Only verification can
   * authorize subsequent load reads on that wire.
   */
  uart_pin = uart_pins[channel];
  configure_stall = stall_test;
  stall_ready = false;
  /* IHOLD and IRUN encode (field + 1) / 32 of the VREF current. */
  current_scale = current - 1u;

  /* Timer 1 is dedicated to this link. Enable it with a 1 MHz counter
   * derived from the 30 MHz peripheral clock by dividing by PR + 1.
   */
  TMC_PCONP |= TIMER1_POWER;
  TMC_PCLKSEL0 &= ~TIMER1_CLOCK_MASK;
  TIMER1_TCR = TIMER_RESET;
  TIMER1_CTCR = TIMER_OFF;
  TIMER1_PR = MMU_FEEDER_CORE_CLOCK_HZ / TIMER_CLOCK_DIVISOR / US_PER_SECOND - 1u;
  TIMER1_MR0 = SAMPLE_US;
  TIMER1_MCR = TIMER_PERIODIC;
  TIMER1_IR = TIMER_ALL_FLAGS;
  NVIC_ICPR0 = TIMER1_IRQ_BIT;
  NVIC_ISER0 = TIMER1_IRQ_BIT;

  /* Read the write counter before changing any configuration. A missing
   * jumper, wrong node address or missing driver supply will time out here.
   */
  stage = CONFIG_COUNTER;
  start_frame(REG_IFCNT, false, 0u);
  return true;
}

bool tmc2209_request_stall_sample(void) {
  /* Leave the active transaction alone and refuse reads after a stop or
   * fault. A previous successful read has already observed the bus gap.
   */
  if (!stall_ready || stage != CONFIG_IDLE || hal_fault_latched()) {
    return false;
  }
  stage = STALL_READ;
  start_frame(REG_SG_RESULT, false, 0u);
  return true;
}

void tmc2209_cancel(void) {
  /* An interrupt may otherwise be about to drive the wire for a TX bit.
   * Stop and clear the timer before returning GPIO to its idle input mode.
   */
  stall_ready = false;
  if (stage != CONFIG_IDLE) {
    uint32_t mask;
    __asm volatile("mrs %0, primask\n\tcpsid i" : "=r"(mask) :: "memory");
    finish_wire(WIRE_IDLE);
    TIMER1_IR = TIMER_ALL_FLAGS;
    NVIC_ICPR0 = TIMER1_IRQ_BIT;
    stage = CONFIG_IDLE;
    __asm volatile("msr primask, %0" :: "r"(mask) : "memory");
  }
}

static bool reply_value(uint8_t reg, uint32_t *value) {
  /* Reject invalid framing metadata or CRC before using the payload. */
  if (rx[FRAME_SYNC] != SYNC_BYTE || rx[FRAME_ADDRESS] != REPLY_ADDRESS ||
      rx[FRAME_REGISTER] != reg ||
      rx[LONG_SIZE - 1u] != frame_crc(rx, LONG_SIZE - 1u)) {
    return false;
  }

  /* Reassemble the four-byte register value most-significant byte first. */
  *value = 0u;
  for (uint8_t index = FRAME_DATA_HIGH; index <= FRAME_DATA_LOW; ++index) {
    *value = (*value << DATA_BITS) | rx[index];
  }
  return true;
}

tmc2209_result_t tmc2209_service(uint16_t *stall_load) {
  /* While a frame is on the wire, yield to the foreground schedule. */
  if (stage == CONFIG_IDLE) {
    return TMC2209_IDLE;
  }
  if (wire == WIRE_ERROR) {
    /* Invalidate the stall session when its driver stops responding. */
    stall_ready = false;
    stage = CONFIG_IDLE;
    return TMC2209_FAILED;
  }
  if (wire != WIRE_DONE) {
    return TMC2209_PENDING;
  }

  /* Wait for the TMC2209 to release its transmitter after the last stop
   * bit. The millisecond guard also provides the data sheet's idle gap.
   */
  uint32_t const now = hal_milliseconds();
  if (!in_gap) {
    gap_start_ms = now;
    in_gap = true;
    return TMC2209_PENDING;
  }
  if (now - gap_start_ms < INTER_FRAME_MS) {
    return TMC2209_PENDING;
  }

  uint32_t value;
  switch (stage) {
    case CONFIG_COUNTER:
      /* Snapshot IFCNT before any configuration writes. */
      if (reply_value(REG_IFCNT, &value)) {
        initial_count = (uint8_t)value;
        stage = CONFIG_GLOBAL;
        start_frame(REG_GCONF, false, 0u);
        return TMC2209_PENDING;
      }
      break;
    case CONFIG_GLOBAL:
      /* Preserve unrelated operating flags while selecting the analog
       * reference, UART mode and software control of STEP resolution.
       */
      if (reply_value(REG_GCONF, &value)) {
        global_config = (value | GCONF_ANALOG | GCONF_UART_MODE | GCONF_REGISTER_MICROSTEPS) &
                        ~(GCONF_INTERNAL_SENSE | GCONF_TEST_MODE);
        /* StallGuard4 needs StealthChop, so clear the force-SpreadCycle
         * bit for this test before writing GCONF with the driver inactive.
         */
        if (configure_stall) {
          global_config &= ~(uint32_t)GCONF_SPREADCYCLE;
        }
        stage = CONFIG_CHOPPER;
        start_frame(REG_CHOPCONF, false, 0u);
        return TMC2209_PENDING;
      }
      break;
    case CONFIG_CHOPPER:
      /* Replace only MRES. Preserve interpolation and winding current
       * switching settings from the existing register.
       */
      if (reply_value(REG_CHOPCONF, &value)) {
        chopper_config = (value & ~((uint32_t)CHOPCONF_MRES_MASK)) |
                         ((uint32_t)TMC2209_MRES_EIGHTH_STEP << CHOPCONF_MRES_SHIFT);
        /* Set run and hold current before applying the updated global mode. */
        stage = CONFIG_WRITE_CURRENT;
        start_frame(REG_IHOLD_IRUN, true,
                    ((uint32_t)current_scale << RUN_CURRENT_SHIFT) | current_scale);
        return TMC2209_PENDING;
      }
      break;
    case CONFIG_WRITE_CURRENT:
      /* Stage the intended STEP resolution before GCONF selects it. */
      stage = CONFIG_WRITE_CHOPPER;
      start_frame(REG_CHOPCONF, true, chopper_config);
      return TMC2209_PENDING;
    case CONFIG_WRITE_CHOPPER:
      /* Normal ENN operation and the carrier's external sense resistors
       * take effect before the panel asserts ENABLE.
       */
      stage = CONFIG_WRITE_GLOBAL;
      start_frame(REG_GCONF, true, global_config);
      return TMC2209_PENDING;
    case CONFIG_WRITE_GLOBAL:
      /* Keep StealthChop active at the test speed. Disable CoolStep as
       * well so increasing motor load cannot automatically raise current.
       */
      if (configure_stall) {
        stage = CONFIG_WRITE_PWM_THRESHOLD;
        start_frame(REG_TPWMTHRS, true, STEALTHCHOP_ALL_SPEEDS);
        return TMC2209_PENDING;
      }
      stage = CONFIG_VERIFY;
      start_frame(REG_IFCNT, false, 0u);
      return TMC2209_PENDING;
    case CONFIG_WRITE_PWM_THRESHOLD:
      /* Write the fixed-current settings before checking the write count. */
      stage = CONFIG_WRITE_COOLSTEP;
      start_frame(REG_COOLCONF, true, COOLSTEP_DISABLED);
      return TMC2209_PENDING;
    case CONFIG_WRITE_COOLSTEP:
      /* The stall configuration has now sent all five writes. */
      stage = CONFIG_VERIFY;
      start_frame(REG_IFCNT, false, 0u);
      return TMC2209_PENDING;
    case CONFIG_VERIFY: {
      /* Compare modulo 256 so an IFCNT rollover still confirms the writes. */
      uint8_t const writes = configure_stall ? STALL_EXPECTED_WRITES : EXPECTED_WRITES;
      if (reply_value(REG_IFCNT, &value) &&
          (uint8_t)value == (uint8_t)(initial_count + writes)) {
        stall_ready = configure_stall;
        stage = CONFIG_IDLE;
        return TMC2209_CONFIGURED;
      }
      break;
    }
    case STALL_READ:
      /* This raw number decreases as load rises. Deliver zero as a valid
       * reading if the frame passes the same checks as configuration reads.
       */
      if (reply_value(REG_SG_RESULT, &value)) {
        *stall_load = (uint16_t)(value & STALL_RESULT_MASK);
        stage = CONFIG_IDLE;
        return TMC2209_STALL_SAMPLE;
      }
      break;
    case CONFIG_IDLE:
      break;
  }

  /* A bad response cannot authorize a motor enable. Discard the attempt
   * or provide a load sample. The next enable starts with a fresh counter.
   */
  stall_ready = false;
  stage = CONFIG_IDLE;
  return TMC2209_FAILED;
}

static void transmit_bit(void) {
  /* Wait a bit period after each transition, including the final stop bit
   * before releasing the pin for a read response.
   */
  if (--ticks_to_bit != 0u) {
    return;
  }
  ticks_to_bit = SAMPLES_PER_BIT;
  if (bit_index > SERIAL_STOP_BIT) {
    bit_index = 0u;
    ++byte_index;
  }
  if (byte_index == tx_size) {
    if (tx_size == LONG_SIZE) {
      finish_wire(WIRE_DONE);
    } else {
      /* Switch to input before the driver's configurable reply delay. */
      gpio_configure_input(uart_pin, true);
      byte_index = 0u;
      received_start = false;
      samples_left = REPLY_LIMIT_SAMPLES;
      wire = WIRE_RX_START;
    }
    return;
  }

  /* Drive the low start bit, the byte's data bits, and the high stop bit. */
  bool high = bit_index == SERIAL_STOP_BIT;
  if (bit_index > 0u && bit_index < SERIAL_STOP_BIT) {
    high = ((tx[byte_index] >> (bit_index - 1u)) & 1u) != 0u;
  }
  gpio_write(uart_pin, high);
  ++bit_index;
}

static void receive_sample(void) {
  /* A stuck or disconnected wire must leave the transport idle promptly. */
  if (--samples_left == 0u) {
    finish_wire(WIRE_ERROR);
    return;
  }
  bool const high = gpio_read(uart_pin);
  if (wire == WIRE_RX_START) {
    /* Find each byte's start, then confirm it at the bit center. */
    if (!received_start) {
      if (!high) {
        received_start = true;
        ticks_to_bit = HALF_BIT_SAMPLES;
      }
    } else if (--ticks_to_bit == 0u) {
      if (high) {
        received_start = false;
      } else {
        rx[byte_index] = 0u;
        bit_index = 0u;
        ticks_to_bit = SAMPLES_PER_BIT;
        wire = WIRE_RX_DATA;
      }
    }
    return;
  }

  /* Sample eight bits followed by the required high stop bit. Reset the
   * start detector for each byte so baud error does not accumulate.
   */
  if (--ticks_to_bit != 0u) {
    return;
  }
  ticks_to_bit = SAMPLES_PER_BIT;
  if (bit_index < DATA_BITS) {
    if (high) {
      rx[byte_index] |= (uint8_t)(1u << bit_index);
    }
    ++bit_index;
  } else if (!high) {
    finish_wire(WIRE_ERROR);
  } else if (++byte_index == LONG_SIZE) {
    finish_wire(WIRE_DONE);
  } else {
    received_start = false;
    wire = WIRE_RX_START;
  }
}

void TIMER1_IRQHandler(void) {
  /* Clear the match flag before dispatch. The handler does fixed work for
   * one sample and does not wait for GPIO or interact with the LCD.
   */
  if ((TIMER1_IR & TIMER_MATCH_FLAG) == 0u) {
    return;
  }
  TIMER1_IR = TIMER_MATCH_FLAG;
  __asm volatile("dsb" ::: "memory");
  if (wire == WIRE_TX) {
    transmit_bit();
  } else if (wire == WIRE_RX_START || wire == WIRE_RX_DATA) {
    receive_sample();
  }
}
