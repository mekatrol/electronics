/* LPC1769 full-speed USB device transport and CDC Abstract Control Model
 * (ACM) class. UM10360 chapters 4 and 11 describe the dedicated 48 MHz
 * clock and the Serial Interface Engine (SIE) register handshake.
 *
 * Endpoint zero handles enumeration and virtual serial settings. Bulk
 * endpoints use independent one-packet foreground mailboxes. The controller NAKs
 * (asks the host to retry) when its receive buffers fill. No interrupt
 * waits for a transaction from the host or has access to feeder controls.
 */

#include "usb_cdc.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board_pins.h"

/* System control and pin function registers. PLL1 is independent of the
 * internal oscillator and PLL0 used by the CPU and timers.
 */
#define REG32(address) (*(volatile uint32_t *)(address))
#define PLL1_CONTROL REG32(0x400FC0A0u)
#define PLL1_CONFIG REG32(0x400FC0A4u)
#define PLL1_STATUS REG32(0x400FC0A8u)
#define PLL1_FEED REG32(0x400FC0ACu)
#define PERIPHERAL_POWER REG32(0x400FC0C4u)
#define SYSTEM_CONTROLS REG32(0x400FC1A0u)
#define PIN_FUNCTIONS ((volatile uint32_t *)0x4002C000u)

/* USB device register offsets from UM10360. Use programmed I/O through the
 * dedicated packet RAM. DMA (direct memory access) is disabled explicitly
 * in case the bootloader left the controller configured.
 */
#define USB_REG(offset) REG32(0x5000C200u + (offset))
#define DEVICE_EVENTS USB_REG(0x00u)
#define DEVICE_ENABLE USB_REG(0x04u)
#define DEVICE_CLEAR USB_REG(0x08u)
#define COMMAND_CODE USB_REG(0x10u)
#define COMMAND_DATA USB_REG(0x14u)
#define RECEIVE_DATA USB_REG(0x18u)
#define TRANSMIT_DATA USB_REG(0x1Cu)
#define RECEIVE_LENGTH USB_REG(0x20u)
#define TRANSMIT_LENGTH USB_REG(0x24u)
#define FIFO_CONTROL USB_REG(0x28u)
#define ENDPOINT_EVENTS USB_REG(0x30u)
#define ENDPOINT_ENABLE USB_REG(0x34u)
#define ENDPOINT_CLEAR USB_REG(0x38u)
#define ENDPOINT_PRIORITY USB_REG(0x40u)
#define ENDPOINT_REALIZE USB_REG(0x44u)
#define ENDPOINT_INDEX USB_REG(0x48u)
#define ENDPOINT_SIZE USB_REG(0x4Cu)
#define ENDPOINT_DMA_DISABLE USB_REG(0x8Cu)
#define DMA_INTERRUPT_ENABLE USB_REG(0x94u)
#define USB_INTERRUPT_STATUS REG32(0x5000C1C0u)
#define USB_CLOCK_CONTROL REG32(0x5000CFF4u)
#define USB_CLOCK_STATUS REG32(0x5000CFF8u)
#define NVIC_ENABLE REG32(0xE000E100u)
#define NVIC_DISABLE REG32(0xE000E180u)
#define NVIC_PEND REG32(0xE000E200u)
#define NVIC_CLEAR REG32(0xE000E280u)
#define NVIC_PRIORITY ((volatile uint8_t *)0xE000E400u)
#define BIT(index) (1u << (index))

enum {
  USB_IRQ_NUMBER = 24u, /* LPC1769 external USB interrupt slot. */
  USB_IRQ_BIT = BIT(USB_IRQ_NUMBER),
  USB_INTERRUPT_GATE = BIT(31),        /* Route USB interrupt sources to NVIC. */
  USB_IRQ_PRIORITY = 0xA0u,            /* Lower urgency than default Timer 0/1. */
  OSC_RANGE_HIGH = BIT(4),             /* Clear for a 12 MHz crystal (1–20 MHz). */
  OSC_ENABLE = BIT(5),                 /* Start the main crystal oscillator. */
  OSC_READY = BIT(6),                  /* Main oscillator is stable. */
  PLL_ENABLE = BIT(0),                 /* Run PLL1 before connecting its output. */
  PLL_CONNECT = BIT(1),                /* Route PLL1 to USB. */
  PLL_CONNECTED = BIT(9),              /* PLL1 output selected. */
  PLL_LOCKED = BIT(10),                /* PLL1 frequency stabilized. */
  PLL_MULTIPLY_4 = 3u,                 /* MSEL encodes M minus one (12 x 4 MHz). */
  PLL_P_2 = BIT(5),                    /* PSEL=1 gives internal 192 MHz VCO. */
  PLL_FEED_FIRST = 0xAAu,              /* First unlock byte for a PLL update. */
  PLL_FEED_SECOND = 0x55u,             /* Second unlock byte commits the update. */
  USB_POWER = BIT(31),                 /* Power gate for the USB block. */
  USB_DEVICE_CLOCKS = BIT(1) | BIT(4), /* Device engine and AHB bus clocks. */
  STARTUP_POLLS = 1000000u,            /* Iteration cap for crystal/PLL startup. */
  HANDSHAKE_POLLS = 256u,              /* Cap for local USB register handshakes. */
  PIN_FIELDS_PER_REGISTER = 16u,       /* Two bits per pin function field. */
  PIN_FIELD_BITS = 2u,                 /* Field width in bits in PINSEL. */
  PIN_FIELD_MASK = 3u,                 /* Mask for one function field. */
  PIN_USB_FUNCTION = 1u,               /* USB alternate function for all 3 pins. */
};

enum {
  EVENT_ENDPOINT = BIT(2),         /* Slow endpoint event (all active pipes). */
  EVENT_STATUS = BIT(3),           /* Connection, reset or suspend changed. */
  EVENT_CODE_EMPTY = BIT(4),       /* SIE accepted a command or write byte. */
  EVENT_DATA_FULL = BIT(5),        /* Command response byte is available. */
  EVENT_REALIZED = BIT(8),         /* Packet memory configuration completed. */
  PHASE_COMMAND = 0x0500u,         /* Select the SIE operation. */
  PHASE_WRITE = 0x0100u,           /* Send a parameter to that operation. */
  PHASE_READ = 0x0200u,            /* Request the operation's response. */
  COMMAND_BYTE_SHIFT = 16u,        /* SIE command or parameter field. */
  CMD_ADDRESS = 0xD0u,             /* Set device address and enable reception. */
  CMD_CONFIGURE = 0xD8u,           /* Enable/disable non-control endpoints. */
  CMD_MODE = 0xF3u,                /* Set endpoint interrupt generation mode. */
  CMD_DEVICE_STATUS = 0xFEu,       /* Read bus state or control the pull-up. */
  CMD_ENDPOINT_STATUS = 0x40u,     /* Base command plus physical endpoint. */
  CMD_CLEAR_BUFFER = 0xF2u,        /* Return the selected OUT buffer to USB. */
  CMD_VALIDATE_BUFFER = 0xFAu,     /* Publish the selected IN buffer to USB. */
  DEVICE_CONNECTED = BIT(0),       /* Assert pull-up / current connect state. */
  DEVICE_CONNECT_CHANGE = BIT(1),  /* Connection status changed. */
  DEVICE_BUS_RESET = BIT(4),       /* Bus reset returns the device to address 0. */
  ADDRESS_ENABLE = BIT(7),         /* SIE device-enable bit in address command. */
  ADDRESS_MAX = 127u,              /* USB addresses have seven bits. */
  BUFFER_OVERWRITTEN = BIT(0),     /* Clear Buffer reply: a new SETUP won. */
  ENDPOINT_SETUP = BIT(2),         /* EP0 OUT received a SETUP packet. */
  ENDPOINT_FULL = BIT(0),          /* An OUT receive buffer holds a packet. */
  ENDPOINT_STALL = BIT(0),         /* Stall a non-control endpoint. */
  ENDPOINT_CONTROL_STALL = BIT(7), /* Control stall clears on next SETUP. */
  FIFO_READ = BIT(0),              /* Select and read a logical endpoint FIFO. */
  FIFO_WRITE = BIT(1),             /* Select and write a logical endpoint FIFO. */
  FIFO_ENDPOINT_SHIFT = 2u,        /* Logical endpoint field in FIFO control. */
  PACKET_READY = BIT(11),          /* Receive length is ready to read. */
  PACKET_LENGTH_MASK = 0x3FFu,     /* Receive length field in bytes. */
  FIFO_WORD_BYTES = 4u,            /* Bytes packed per FIFO register access. */
  BYTE_BITS = 8u,                  /* Bits per packed byte, least significant first. */
};

enum {
  EP_CONTROL_OUT = 0u, /* Physical indices are twice the logical number. */
  EP_CONTROL_IN = 1u,  /* IN indices are one higher than OUT indices. */
  EP_NOTIFY_IN = 3u,   /* Logical endpoint 1 is fixed to interrupt type. */
  EP_DATA_OUT = 4u,    /* Logical endpoint 2 is fixed to bulk type. */
  EP_DATA_IN = 5u,
  CONTROL_ENDPOINTS = BIT(EP_CONTROL_OUT) | BIT(EP_CONTROL_IN),
  DATA_ENDPOINTS = BIT(EP_NOTIFY_IN) | BIT(EP_DATA_OUT) | BIT(EP_DATA_IN),
  PACKET_BYTES = USB_CDC_PACKET_BYTES,           /* Maximum full-speed bulk and EP0 packet bytes. */
  NOTIFY_BYTES = 16u,           /* Notification endpoint maximum packet bytes. */
  SETUP_BYTES = 8u,             /* USB setup packet has two bytes and three LE words. */
  LINE_CODING_BYTES = 7u,       /* CDC baud rate (4), stop, parity, data bits. */
  CONFIGURATION = 1u,           /* The only configuration value advertised. */
  INTERFACE_CONTROL = 0u,       /* CDC settings interface. */
  INTERFACE_DATA = 1u,          /* CDC bulk data interface. */
  ENDPOINT_IN_ADDRESS = BIT(7), /* Direction bit in descriptor addresses. */
  USB_CONFIG_LENGTH = 67u,      /* Total configuration descriptor bytes. */
  DESCRIPTOR_DEVICE = 1u,       /* USB descriptor type for device identity. */
  DESCRIPTOR_CONFIG = 2u,       /* USB descriptor type for configuration tree. */
  DESCRIPTOR_STRING = 3u,       /* USB descriptor type for UTF-16LE strings. */
};

/* Byte arrays use the USB descriptor field order defined in chapter 9 of
 * the USB specification and in the CDC ACM class specification. Multi-byte
 * fields place their low byte first. NXP's example CDC identity is used for
 * local bench bring-up. Assign a project-owned VID/PID before distribution.
 */
static const uint8_t device_descriptor[] = {
    /* Length/type, USB 2.0, device-wide CDC class, EP0 max packet size. */
    18u,
    DESCRIPTOR_DEVICE,
    0u,
    2u,
    2u,
    0u,
    0u,
    PACKET_BYTES,
    /* VID 1fc9, PID 0083, release 1.00, no maker/serial, product string 1. */
    0xC9u,
    0x1Fu,
    0x83u,
    0u,
    0u,
    1u,
    0u,
    1u,
    0u,
    CONFIGURATION,
};
static const uint8_t configuration_descriptor[] = {
    /* Configuration header: two interfaces, bus-powered, up to 100 mA. */
    9u,
    DESCRIPTOR_CONFIG,
    USB_CONFIG_LENGTH,
    0u,
    2u,
    CONFIGURATION,
    0u,
    0x80u,
    50u,
    /* CDC control interface: alternate 0, one interrupt IN, ACM subclass. */
    9u,
    4u,
    INTERFACE_CONTROL,
    0u,
    1u,
    2u,
    2u,
    0u,
    0u,
    /* CDC header (version 1.10), call management, ACM, and interface union. */
    5u,
    0x24u,
    0u,
    0x10u,
    1u,
    5u,
    0x24u,
    1u,
    0u,
    INTERFACE_DATA,
    4u,
    0x24u,
    2u,
    2u, /* ACM line coding and control-line requests. */
    5u,
    0x24u,
    6u,
    INTERFACE_CONTROL,
    INTERFACE_DATA,
    /* Interrupt IN endpoint, polled by the host every 16 ms. */
    7u,
    5u,
    ENDPOINT_IN_ADDRESS | (EP_NOTIFY_IN / 2u),
    3u,
    NOTIFY_BYTES,
    0u,
    16u,
    /* Data interface: alternate 0, two bulk endpoints, CDC data class. */
    9u,
    4u,
    INTERFACE_DATA,
    0u,
    2u,
    0x0Au,
    0u,
    0u,
    0u,
    7u,
    5u,
    EP_DATA_OUT / 2u,
    2u,
    PACKET_BYTES,
    0u,
    0u,
    7u,
    5u,
    ENDPOINT_IN_ADDRESS | (EP_DATA_IN / 2u),
    2u,
    PACKET_BYTES,
    0u,
    0u,
};
_Static_assert(sizeof(configuration_descriptor) == USB_CONFIG_LENGTH,
               "USB configuration length must cover all descriptors");

/* String zero lists supported language IDs (US English). String one
 * identifies the feeder in host device listings.
 */
static const uint8_t language_descriptor[] = {4u, DESCRIPTOR_STRING, 9u, 4u};
static const uint8_t product_descriptor[] = {
    22u, DESCRIPTOR_STRING, 'M', 0u, 'M', 0u, 'U', 0u, ' ', 0u, 'F', 0u, 'e', 0u, 'e', 0u, 'd', 0u, 'e', 0u, 'r', 0u,
};
static const uint8_t default_line_coding[LINE_CODING_BYTES] = {
    0u, 0xC2u, 1u, 0u, 0u, 0u, 8u, /* 115200 baud, one stop, no parity, 8 bits. */
};

typedef enum {
  MAILBOX_EMPTY,    /* IRQ can receive one OUT packet into the mailbox. */
  MAILBOX_RECEIVED, /* Foreground owns the pending receive packet. */
} mailbox_state_t;

typedef enum {
  CONTROL_IDLE,     /* No data or status packet to queue on IN completion. */
  CONTROL_SEND,     /* More descriptor or class data may need transmitting. */
  CONTROL_LINE_OUT, /* Await the seven-byte CDC line-coding payload. */
} control_state_t;

/* After initialization, only the ISR accesses SIE or FIFO registers. The
 * foreground changes mailbox ownership with the USB IRQ alone masked.
 */
static volatile bool usb_running;
static volatile mailbox_state_t mailbox;
static uint8_t bulk_packet[PACKET_BYTES];
static uint8_t bulk_length;
static uint8_t transmit_packet[PACKET_BYTES];
static volatile uint8_t transmit_length; /* Zero frees the foreground IN mailbox. */
static volatile uint32_t connection_epoch; /* Changes whenever the stream closes. */
static bool terminal_open; /* Tracks host DTR (Data Terminal Ready) for close detection. */
static bool bulk_in_busy;
static bool bulk_needs_terminator;
static uint32_t halted_endpoints;
static uint8_t configuration;
static uint8_t line_coding[LINE_CODING_BYTES];
static control_state_t control_state;
static const uint8_t *control_data;
static uint16_t control_remaining;
static bool control_needs_terminator;
static uint8_t control_reply[2];

/* Hardware handshakes wait for local clocks or register logic only. On a
 * timeout callers leave the rest of the feeder operational.
 */
static bool wait_bits(volatile const uint32_t *reg, uint32_t bits, uint32_t polls) {
  for (uint32_t attempt = 0u; attempt < polls; ++attempt) {
    if ((*reg & bits) == bits) {
      return true;
    }
  }
  return false;
}

static void pll_commit(void) {
  /* Interrupts are masked during startup so the feed writes stay adjacent. */
  PLL1_FEED = PLL_FEED_FIRST;
  PLL1_FEED = PLL_FEED_SECOND;
}

static bool start_usb_clock(void) {
  /* TODO: verify on hardware the 12 MHz main crystal and USB clock accuracy.
   * Leave the CPU clock source untouched. PLL1 always uses the main crystal.
   */
  PLL1_CONTROL = 0u;
  pll_commit();
  SYSTEM_CONTROLS = (SYSTEM_CONTROLS & ~OSC_RANGE_HIGH) | OSC_ENABLE;
  if (!wait_bits(&SYSTEM_CONTROLS, OSC_READY, STARTUP_POLLS)) {
    return false;
  }

  /* Configure the multiplier and wait for lock before routing its output. */
  PLL1_CONFIG = PLL_MULTIPLY_4 | PLL_P_2;
  pll_commit();
  PLL1_CONTROL = PLL_ENABLE;
  pll_commit();
  if (!wait_bits(&PLL1_STATUS, PLL_LOCKED, STARTUP_POLLS)) {
    return false;
  }
  PLL1_CONTROL = PLL_ENABLE | PLL_CONNECT;
  pll_commit();
  if (!wait_bits(&PLL1_STATUS, PLL_CONNECTED, STARTUP_POLLS)) {
    return false;
  }

  /* Enable only the USB device clock and its CPU bus interface. */
  PERIPHERAL_POWER |= USB_POWER;
  USB_CLOCK_CONTROL = USB_DEVICE_CLOCKS;
  return wait_bits(&USB_CLOCK_STATUS, USB_DEVICE_CLOCKS, STARTUP_POLLS);
}

static void mux_usb_pin(uint32_t pin) {
  /* Preserve the neighboring pins in the same two-bit function register. */
  const uint32_t index = pin / PIN_FIELDS_PER_REGISTER;
  const uint32_t shift = (pin % PIN_FIELDS_PER_REGISTER) * PIN_FIELD_BITS;
  PIN_FUNCTIONS[index] = (PIN_FUNCTIONS[index] & ~(PIN_FIELD_MASK << shift)) | (PIN_USB_FUNCTION << shift);
}

static bool sie_phase(uint32_t phase, uint8_t value, uint32_t ready) {
  /* Clear stale flags before starting each command, then wait for its
   * completion flag. The response byte stays readable until the next phase.
   */
  DEVICE_CLEAR = EVENT_CODE_EMPTY | EVENT_DATA_FULL;
  COMMAND_CODE = phase | ((uint32_t)value << COMMAND_BYTE_SHIFT);
  return wait_bits(&DEVICE_EVENTS, ready, HANDSHAKE_POLLS);
}

static bool sie_command(uint8_t command) {
  /* Commands without a parameter need only the command phase. */
  return sie_phase(PHASE_COMMAND, command, EVENT_CODE_EMPTY);
}

static bool sie_write(uint8_t command, uint8_t value) {
  /* Supply data only once the command byte has been accepted. */
  return sie_command(command) && sie_phase(PHASE_WRITE, value, EVENT_CODE_EMPTY);
}

static bool sie_read(uint8_t command, uint8_t *value) {
  /* Ask for one response byte after the command has been accepted. */
  if (!sie_command(command) || !sie_phase(PHASE_READ, command, EVENT_DATA_FULL)) {
    return false;
  }
  *value = (uint8_t)COMMAND_DATA;
  return true;
}

static bool endpoint_event(uint8_t endpoint, uint8_t *status) {
  /* Clearing this bit initiates an SIE Select Endpoint/Clear Interrupt
   * command. Its returned status retains the SETUP bit for EP0 OUT.
   */
  DEVICE_CLEAR = EVENT_DATA_FULL;
  ENDPOINT_CLEAR = BIT(endpoint);
  if (!wait_bits(&DEVICE_EVENTS, EVENT_DATA_FULL, HANDSHAKE_POLLS)) {
    return false;
  }
  *status = (uint8_t)COMMAND_DATA;
  return true;
}

static bool realize(uint8_t endpoint, uint8_t size) {
  /* The endpoint index and max packet size allocate USB packet memory. */
  DEVICE_CLEAR = EVENT_REALIZED;
  ENDPOINT_REALIZE |= BIT(endpoint);
  ENDPOINT_INDEX = endpoint;
  ENDPOINT_SIZE = size;
  return wait_bits(&DEVICE_EVENTS, EVENT_REALIZED, HANDSHAKE_POLLS);
}

static bool write_packet(uint8_t endpoint, const uint8_t *data, uint8_t length) {
  /* FIFO control uses the logical endpoint number. Pack up to four bytes at
   * a time and pad the final word without reading beyond the caller's data.
   */
  FIFO_CONTROL = ((endpoint / 2u) << FIFO_ENDPOINT_SHIFT) | FIFO_WRITE;
  TRANSMIT_LENGTH = length;
  for (uint8_t offset = 0u; offset < length;) {
    uint32_t word = 0u;
    for (uint8_t lane = 0u; lane < FIFO_WORD_BYTES && offset < length; ++lane) {
      word |= (uint32_t)data[offset++] << (lane * BYTE_BITS);
    }
    TRANSMIT_DATA = word;
  }
  FIFO_CONTROL = 0u;

  /* The host may read this buffer only after SIE validation. */
  return sie_command(endpoint) && sie_command(CMD_VALIDATE_BUFFER);
}

static bool read_packet(uint8_t endpoint, uint8_t *data, uint8_t *length, uint8_t *clear_status) {
  /* EP0 and bulk OUT are both configured for at most 64 bytes. Reject a
   * controller inconsistency before entering the copy loop.
   */
  FIFO_CONTROL = ((endpoint / 2u) << FIFO_ENDPOINT_SHIFT) | FIFO_READ;
  if (!wait_bits(&RECEIVE_LENGTH, PACKET_READY, HANDSHAKE_POLLS)) {
    FIFO_CONTROL = 0u;
    return false;
  }
  const uint32_t size = RECEIVE_LENGTH & PACKET_LENGTH_MASK;
  if (size > PACKET_BYTES) {
    FIFO_CONTROL = 0u;
    return false;
  }

  /* Drain only the bytes belonging to this packet, including a partial word. */
  for (uint8_t offset = 0u; offset < size;) {
    uint32_t word = RECEIVE_DATA;
    for (uint8_t lane = 0u; lane < FIFO_WORD_BYTES && offset < size; ++lane) {
      data[offset++] = (uint8_t)word;
      word >>= BYTE_BITS;
    }
  }
  FIFO_CONTROL = 0u;
  *length = (uint8_t)size;

  /* Release the oldest OUT buffer so the host can send another packet. */
  if (!sie_command(endpoint)) {
    return false;
  }
  if (clear_status != NULL) {
    /* EP0 must detect a SETUP that arrived while the CPU read this buffer. */
    return sie_read(CMD_CLEAR_BUFFER, clear_status);
  }
  return sie_command(CMD_CLEAR_BUFFER);
}

static void reset_line_coding(void) {
  /* The settings are metadata for host serial APIs. They never set a UART
   * baud rate or control hardware pins.
   */
  for (uint8_t offset = 0u; offset < LINE_CODING_BYTES; ++offset) {
    line_coding[offset] = default_line_coding[offset];
  }
}

static bool configure_data(uint8_t value) {
  /* Close old pipes first so reset and reconfiguration discard any pending
   * stream bytes, endpoint stalls and data toggles from the previous session.
   */
  ENDPOINT_ENABLE = CONTROL_ENDPOINTS;
  if (!sie_write(CMD_CONFIGURE, 0u)) {
    return false;
  }
  ENDPOINT_REALIZE = CONTROL_ENDPOINTS;
  ENDPOINT_CLEAR = DATA_ENDPOINTS;
  configuration = 0u;
  halted_endpoints = 0u;
  mailbox = MAILBOX_EMPTY;
  transmit_length = 0u;
  terminal_open = false;
  ++connection_epoch;
  bulk_in_busy = false;
  bulk_needs_terminator = false;

  /* Configuration zero leaves just EP0 active. Allocate the three CDC
   * endpoints for configuration one and clear each endpoint's state.
   */
  if (value == 0u) {
    return true;
  }
  if (!realize(EP_NOTIFY_IN, NOTIFY_BYTES) || !realize(EP_DATA_OUT, PACKET_BYTES) ||
      !realize(EP_DATA_IN, PACKET_BYTES) || !sie_write(CMD_ENDPOINT_STATUS + EP_NOTIFY_IN, 0u) ||
      !sie_write(CMD_ENDPOINT_STATUS + EP_DATA_OUT, 0u) || !sie_write(CMD_ENDPOINT_STATUS + EP_DATA_IN, 0u) ||
      !sie_write(CMD_CONFIGURE, CONFIGURATION)) {
    return false;
  }

  /* Only bulk endpoints generate useful events. The notification pipe
   * remains empty because the feeder has no serial modem signals.
   */
  configuration = value;
  ENDPOINT_ENABLE = CONTROL_ENDPOINTS | BIT(EP_DATA_OUT) | BIT(EP_DATA_IN);
  return true;
}

static bool reset_bus(void) {
  /* Discard stale transfers, restore the control pipes and return to the
   * default address. The host can then enumerate the device again.
   */
  control_state = CONTROL_IDLE;
  reset_line_coding();
  if (!configure_data(0u)) {
    return false;
  }
  ENDPOINT_CLEAR = UINT32_MAX;
  DEVICE_CLEAR = UINT32_MAX;
  return realize(EP_CONTROL_OUT, PACKET_BYTES) && realize(EP_CONTROL_IN, PACKET_BYTES) &&
         sie_write(CMD_ENDPOINT_STATUS + EP_CONTROL_OUT, 0u) && sie_write(CMD_ENDPOINT_STATUS + EP_CONTROL_IN, 0u) &&
         sie_write(CMD_ADDRESS, ADDRESS_ENABLE);
}

static bool control_next_packet(void) {
  /* Send up to one EP0 packet per call. A short packet, possibly empty,
   * terminates a reply shorter than the amount the host requested.
   */
  const uint8_t size = control_remaining > PACKET_BYTES ? PACKET_BYTES : (uint8_t)control_remaining;
  if (control_remaining == 0u) {
    control_state = CONTROL_IDLE;
    if (!control_needs_terminator) {
      return true;
    }
    control_needs_terminator = false;
    return write_packet(EP_CONTROL_IN, NULL, 0u);
  }
  if (!write_packet(EP_CONTROL_IN, control_data, size)) {
    return false;
  }
  control_data += size;
  control_remaining -= size;
  return true;
}

static bool control_send(const uint8_t *data, uint16_t size, uint16_t requested) {
  /* Truncate the response to wLength and remember whether an extra empty
   * packet is required. The data pointer refers to static storage.
   */
  control_data = data;
  control_remaining = size < requested ? size : requested;
  control_needs_terminator = size < requested && size % PACKET_BYTES == 0u;
  control_state = CONTROL_SEND;
  return control_next_packet();
}

static bool control_ack(void) {
  /* A host-to-device request completes with an empty device-to-host packet. */
  control_state = CONTROL_IDLE;
  return write_packet(EP_CONTROL_IN, NULL, 0u);
}

static bool control_stall(void) {
  /* Conditional stall rejects the current transfer and lets a new SETUP
   * packet recover EP0 without a bus reset.
   */
  control_state = CONTROL_IDLE;
  return sie_write(CMD_ENDPOINT_STATUS + EP_CONTROL_OUT, ENDPOINT_STALL | ENDPOINT_CONTROL_STALL);
}

enum {
  SETUP_TYPE_OFFSET = 0u,    /* bmRequestType: direction, class, recipient. */
  SETUP_REQUEST_OFFSET = 1u, /* bRequest: standard or CDC operation. */
  SETUP_VALUE_OFFSET = 2u,   /* wValue: request-specific parameter. */
  SETUP_INDEX_OFFSET = 4u,   /* wIndex: interface, endpoint or language. */
  SETUP_LENGTH_OFFSET = 6u,  /* wLength: data stage size in bytes. */
  STATUS_BYTES = 2u,         /* GET_STATUS replies with a 16-bit bitmap. */
  EN_STATUS_HALT = 1u,       /* Endpoint feature selector uses zero, status bit 0. */
  FEATURE_ENDPOINT_HALT = 0u,
  GET_STATUS = 0u,
  CLEAR_FEATURE = 1u,
  SET_FEATURE = 3u,
  SET_ADDRESS = 5u,
  GET_DESCRIPTOR = 6u,
  GET_CONFIGURATION = 8u,
  SET_CONFIGURATION = 9u,
  GET_INTERFACE = 10u,
  SET_INTERFACE = 11u,
  CDC_SET_LINE_CODING = 0x20u,
  CDC_GET_LINE_CODING = 0x21u,
  CDC_DTR = BIT(0), /* Host opens the terminal by asserting Data Terminal Ready. */
  CDC_SET_CONTROL_LINE_STATE = 0x22u,
  REQ_DEVICE_OUT = 0x00u,    /* Standard host-to-device, device recipient. */
  REQ_DEVICE_IN = 0x80u,     /* Standard device-to-host, device recipient. */
  REQ_INTERFACE_OUT = 0x01u, /* Standard host-to-device, interface recipient. */
  REQ_INTERFACE_IN = 0x81u,  /* Standard device-to-host, interface recipient. */
  REQ_ENDPOINT_OUT = 0x02u,  /* Standard host-to-device, endpoint recipient. */
  REQ_ENDPOINT_IN = 0x82u,   /* Standard device-to-host, endpoint recipient. */
  REQ_CDC_OUT = 0x21u,       /* Class host-to-device, interface recipient. */
  REQ_CDC_IN = 0xA1u,        /* Class device-to-host, interface recipient. */
  CDC_CONTROL_LINES = 3u,    /* DTR and RTS occupy the low two bits. */
  STRING_PRODUCT_INDEX = 1u,
  LANGUAGE_US_ENGLISH = 0x0409u,
};

static uint16_t setup_word(const uint8_t *data, uint8_t offset) {
  /* USB setup words are little-endian and may be unaligned in memory. */
  return (uint16_t)data[offset] | ((uint16_t)data[offset + 1u] << BYTE_BITS);
}

static bool descriptor_reply(uint16_t value, uint16_t index, uint16_t length) {
  /* The descriptor type is the high byte and its index is the low byte.
   * Full-speed-only devices stall optional requests such as Device Qualifier.
   */
  const uint8_t number = (uint8_t)value;
  switch (value >> BYTE_BITS) {
  case DESCRIPTOR_DEVICE:
    if (number == 0u && index == 0u) {
      return control_send(device_descriptor, sizeof(device_descriptor), length);
    }
    break;
  case DESCRIPTOR_CONFIG:
    if (number == 0u && index == 0u) {
      return control_send(configuration_descriptor, sizeof(configuration_descriptor), length);
    }
    break;
  case DESCRIPTOR_STRING:
    if (number == 0u && index == 0u) {
      return control_send(language_descriptor, sizeof(language_descriptor), length);
    }
    if (number == STRING_PRODUCT_INDEX && index == LANGUAGE_US_ENGLISH) {
      return control_send(product_descriptor, sizeof(product_descriptor), length);
    }
    break;
  default:
    break;
  }
  return control_stall();
}

static bool endpoint_request(uint8_t type, uint8_t request, uint16_t value, uint16_t address, uint16_t length) {
  /* Convert the host's endpoint address to a physical endpoint index after
   * checking that it names an active pipe with the correct direction.
   */
  const uint16_t number = address & ~ENDPOINT_IN_ADDRESS;
  if (number > EP_DATA_IN / 2u) {
    return control_stall();
  }
  const uint8_t endpoint = (uint8_t)(number * 2u + ((address & ENDPOINT_IN_ADDRESS) != 0u));
  const uint32_t bit = BIT(endpoint);
  const bool data_pipe = configuration != 0u && (bit & DATA_ENDPOINTS) != 0u;
  if (!data_pipe && (bit & CONTROL_ENDPOINTS) == 0u) {
    return control_stall();
  }

  /* Device endpoint status reports a halt in bit zero. Only configured
   * non-control endpoints accept an explicit halt or clear-halt request.
   */
  if (type == REQ_ENDPOINT_IN && request == GET_STATUS && value == 0u && length == STATUS_BYTES) {
    control_reply[0] = (halted_endpoints & bit) != 0u ? EN_STATUS_HALT : 0u;
    control_reply[1] = 0u;
    return control_send(control_reply, STATUS_BYTES, length);
  }
  if (type != REQ_ENDPOINT_OUT || !data_pipe || value != FEATURE_ENDPOINT_HALT || length != 0u) {
    return control_stall();
  }
  if (request == SET_FEATURE) {
    halted_endpoints |= bit;
    return sie_write(CMD_ENDPOINT_STATUS + endpoint, ENDPOINT_STALL) && control_ack();
  }
  if (request == CLEAR_FEATURE) {
    /* Reset the endpoint toggle and let a subsequent IRQ resume bulk work. */
    halted_endpoints &= ~bit;
    if (endpoint == EP_DATA_IN) {
      bulk_in_busy = false;
      bulk_needs_terminator = false;
    }
    return sie_write(CMD_ENDPOINT_STATUS + endpoint, 0u) && control_ack();
  }
  return control_stall();
}

static bool handle_setup(const uint8_t *data) {
  /* Every SETUP supersedes the earlier control transfer. Decode and validate
   * the request fields before accepting a data or status stage.
   */
  control_state = CONTROL_IDLE;
  const uint8_t type = data[SETUP_TYPE_OFFSET];
  const uint8_t request = data[SETUP_REQUEST_OFFSET];
  const uint16_t value = setup_word(data, SETUP_VALUE_OFFSET);
  const uint16_t index = setup_word(data, SETUP_INDEX_OFFSET);
  const uint16_t length = setup_word(data, SETUP_LENGTH_OFFSET);

  /* Enumeration requests select descriptors, the USB address and the single
   * configuration. The LPC1769 applies a programmed address after the
   * EP0 IN status handshake, per UM10360 Set Address.
   */
  if (type == REQ_DEVICE_IN && request == GET_DESCRIPTOR) {
    return descriptor_reply(value, index, length);
  }
  if (type == REQ_DEVICE_OUT && index == 0u && length == 0u) {
    if (request == SET_ADDRESS && value <= ADDRESS_MAX && configuration == 0u) {
      return sie_write(CMD_ADDRESS, ADDRESS_ENABLE | value) && control_ack();
    }
    if (request == SET_CONFIGURATION && value <= CONFIGURATION) {
      return configure_data((uint8_t)value) && control_ack();
    }
  }
  if (type == REQ_DEVICE_IN && request == GET_CONFIGURATION && index == 0u && value == 0u &&
      length == sizeof(configuration)) {
    return control_send(&configuration, sizeof(configuration), length);
  }
  if (type == REQ_ENDPOINT_IN || type == REQ_ENDPOINT_OUT) {
    return endpoint_request(type, request, value, index, length);
  }

  /* The device advertises no remote wakeup and each interface has only
   * alternate setting zero. Device/interface GET_STATUS returns zero.
   */
  const bool valid_interface = configuration != 0u && index <= INTERFACE_DATA;
  if (request == GET_STATUS && value == 0u && length == STATUS_BYTES &&
      ((type == REQ_DEVICE_IN && index == 0u) || (type == REQ_INTERFACE_IN && valid_interface))) {
    control_reply[0] = 0u;
    control_reply[1] = 0u;
    return control_send(control_reply, STATUS_BYTES, length);
  }
  if (valid_interface && value == 0u) {
    if (type == REQ_INTERFACE_IN && request == GET_INTERFACE && length == 1u) {
      control_reply[0] = 0u;
      return control_send(control_reply, 1u, length);
    }
    if (type == REQ_INTERFACE_OUT && request == SET_INTERFACE && length == 0u) {
      return control_ack();
    }
  }

  /* CDC requests exercised by the host virtual serial driver. DTR (data
   * terminal ready) tracks terminal close. RTS (request to send) is metadata.
   */
  if (configuration != 0u && index == INTERFACE_CONTROL) {
    if (type == REQ_CDC_IN && request == CDC_GET_LINE_CODING && value == 0u && length == LINE_CODING_BYTES) {
      return control_send(line_coding, sizeof(line_coding), length);
    }
    if (type == REQ_CDC_OUT && request == CDC_SET_LINE_CODING && value == 0u && length == LINE_CODING_BYTES) {
      control_state = CONTROL_LINE_OUT;
      return true;
    }
    if (type == REQ_CDC_OUT && request == CDC_SET_CONTROL_LINE_STATE && value <= CDC_CONTROL_LINES && length == 0u) {
      /* A port close can leave USB configured. Invalidate the stream and
       * discard software mailboxes so reopening needs a fresh session.
       */
      bool open = (value & CDC_DTR) != 0u;
      if (terminal_open && !open) {
        ++connection_epoch;
        mailbox = MAILBOX_EMPTY;
        transmit_length = 0u;
      }
      terminal_open = open;
      return control_ack();
    }
  }

  /* Reject unsupported types, recipients or malformed request fields. */
  return control_stall();
}

static bool control_out(uint8_t status) {
  uint8_t bytes[PACKET_BYTES];
  uint8_t size;
  uint8_t clear_status;

  /* An endpoint event can exist without a queued packet, for example when
   * the host attempted a stalled transfer. Only read setup or full buffers.
   */
  if ((status & (ENDPOINT_SETUP | ENDPOINT_FULL)) == 0u) {
    return true;
  }
  if (!read_packet(EP_CONTROL_OUT, bytes, &size, &clear_status)) {
    return false;
  }
  if ((clear_status & BUFFER_OVERWRITTEN) != 0u) {
    /* The new SETUP has its own pending endpoint event. Ignore the previous
     * request and let the next IRQ handle the new buffer from the start.
     */
    control_state = CONTROL_IDLE;
    return true;
  }
  if ((status & ENDPOINT_SETUP) != 0u) {
    return size == SETUP_BYTES ? handle_setup(bytes) : control_stall();
  }

  /* Commit line coding only after the complete data stage. An empty OUT
   * packet is the status stage of a device-to-host transfer.
   */
  if (control_state == CONTROL_LINE_OUT) {
    if (size != LINE_CODING_BYTES) {
      return control_stall();
    }
    for (uint8_t offset = 0u; offset < LINE_CODING_BYTES; ++offset) {
      line_coding[offset] = bytes[offset];
    }
    return control_ack();
  }
  control_state = CONTROL_IDLE;
  return size == 0u ? true : control_stall();
}

static bool service_endpoints(uint32_t events) {
  uint8_t out_status = 0u;
  uint8_t status;

  /* Capture both EP0 events before using the SIE to send a reply. A new
   * SETUP takes precedence over completion from the previous IN transfer.
   */
  if ((events & BIT(EP_CONTROL_OUT)) != 0u && !endpoint_event(EP_CONTROL_OUT, &out_status)) {
    return false;
  }
  if ((events & BIT(EP_CONTROL_IN)) != 0u) {
    if (!endpoint_event(EP_CONTROL_IN, &status)) {
      return false;
    }
    if ((out_status & ENDPOINT_SETUP) == 0u && control_state == CONTROL_SEND && !control_next_packet()) {
      return false;
    }
  }
  if (!control_out(out_status)) {
    return false;
  }

  /* EP0 may just have changed configuration and discarded old bulk events.
   * Read the live endpoint flags before acknowledging data endpoints.
   */
  events = ENDPOINT_EVENTS & ENDPOINT_ENABLE;
  if ((events & BIT(EP_DATA_OUT)) != 0u && !endpoint_event(EP_DATA_OUT, &status)) {
    return false;
  }
  if ((events & BIT(EP_DATA_IN)) != 0u) {
    if (!endpoint_event(EP_DATA_IN, &status)) {
      return false;
    }
    bulk_in_busy = false;
  }
  return true;
}

static bool service_bulk(void) {
  /* If the host stops reading, retain the reply in the IN FIFO or mailbox.
   * With a full mailbox the OUT FIFOs fill and hardware NAKs further writes.
   */
  if (configuration == 0u) {
    return true;
  }
  if (!bulk_in_busy && (halted_endpoints & BIT(EP_DATA_IN)) == 0u) {
    if (bulk_needs_terminator) {
      /* A full 64-byte packet needs a short packet so larger host reads
       * complete even when the stream currently has no more bytes.
       */
      if (!write_packet(EP_DATA_IN, NULL, 0u)) {
        return false;
      }
      bulk_needs_terminator = false;
      bulk_in_busy = true;
    } else if (transmit_length != 0u) {
      if (!write_packet(EP_DATA_IN, transmit_packet, transmit_length)) {
        return false;
      }
      bulk_needs_terminator = transmit_length == PACKET_BYTES;
      bulk_in_busy = true;
      transmit_length = 0u;
    }
  }

  /* Check the actual buffer state because the host may already have filled
   * a second hardware buffer while the foreground held the mailbox.
   */
  if (mailbox == MAILBOX_EMPTY && (halted_endpoints & BIT(EP_DATA_OUT)) == 0u) {
    uint8_t status;
    if (!sie_read(EP_DATA_OUT, &status)) {
      return false;
    }
    if ((status & ENDPOINT_FULL) != 0u) {
      if (!read_packet(EP_DATA_OUT, bulk_packet, &bulk_length, NULL)) {
        return false;
      }
      if (bulk_length != 0u) {
        mailbox = MAILBOX_RECEIVED;
      } else {
        /* An empty OUT packet has no stream bytes. Recheck the second
         * buffer on another IRQ in case both arrivals shared one event.
         */
        NVIC_PEND = USB_IRQ_BIT;
      }
    }
  }
  return true;
}

static void stop_usb(void) {
  /* Disable just this IRQ after a controller timeout. Try to detach so a
   * waiting host can observe the failure. Recover by resetting the board.
   */
  NVIC_DISABLE = USB_IRQ_BIT;
  DEVICE_ENABLE = 0u;
  usb_running = false;
  ++connection_epoch;
  (void)sie_write(CMD_DEVICE_STATUS, 0u);
}

void USB_IRQHandler(void) {
  /* Give bus reset or detach precedence over transfers from the old session.
   * A suspend event by itself preserves the session for resume.
   */
  if ((DEVICE_EVENTS & EVENT_STATUS) != 0u) {
    uint8_t status;
    DEVICE_CLEAR = EVENT_STATUS;
    if (!sie_read(CMD_DEVICE_STATUS, &status)) {
      stop_usb();
      return;
    }
    const bool detached = (status & (DEVICE_CONNECT_CHANGE | DEVICE_CONNECTED)) == DEVICE_CONNECT_CHANGE;
    if ((status & DEVICE_BUS_RESET) != 0u || detached) {
      if (!reset_bus()) {
        stop_usb();
      }
      return;
    }
  }

  /* Process one endpoint snapshot and up to one bulk receive and transmit.
   * New endpoint events can retrigger the IRQ after higher-priority timers.
   */
  DEVICE_CLEAR = EVENT_ENDPOINT;
  if (!service_endpoints(ENDPOINT_EVENTS & ENDPOINT_ENABLE) || !service_bulk()) {
    stop_usb();
  }
}

void usb_cdc_initialize(void) {
  /* Do not touch USB device registers until their clocks are available. */
  NVIC_DISABLE = USB_IRQ_BIT;
  if (!start_usb_clock()) {
    return;
  }

  /* Take over from any USB state the bootloader left. Detach before muxing
   * the pull-up control and initialize programmed I/O with NAK IRQs off.
   */
  DEVICE_ENABLE = 0u;
  DMA_INTERRUPT_ENABLE = 0u;
  ENDPOINT_DMA_DISABLE = UINT32_MAX;
  ENDPOINT_PRIORITY = 0u;
  if (!sie_write(CMD_DEVICE_STATUS, 0u) || !sie_write(CMD_MODE, 0u) || !reset_bus()) {
    stop_usb();
    return;
  }
  mux_usb_pin(BOARD_USB_DP_PIN);
  mux_usb_pin(BOARD_USB_DM_PIN);
  mux_usb_pin(BOARD_USB_CONNECT_PIN);

  /* Install the lower priority before attaching the device. The IRQ remains
   * globally masked until the rest of feeder startup completes.
   */
  NVIC_PRIORITY[USB_IRQ_NUMBER] = USB_IRQ_PRIORITY;
  NVIC_CLEAR = USB_IRQ_BIT;
  USB_INTERRUPT_STATUS = USB_INTERRUPT_GATE;
  DEVICE_ENABLE = EVENT_STATUS | EVENT_ENDPOINT;
  if (!sie_write(CMD_DEVICE_STATUS, DEVICE_CONNECTED)) {
    stop_usb();
    return;
  }
  usb_running = true;
  NVIC_ENABLE = USB_IRQ_BIT;
}

uint32_t usb_cdc_epoch(void) {
  /* The ISR publishes one aligned word that the foreground can read atomically. */
  return connection_epoch;
}

static void lock_stream(void) {
  /* Mask only USB while copying a mailbox. The barrier ensures the IRQ
   * cannot change mailbox ownership after the foreground starts copying.
   */
  NVIC_DISABLE = USB_IRQ_BIT;
  __asm volatile("dsb\n\tisb" ::: "memory");
}

static void unlock_stream(void) {
  /* A transport fault disables USB independently of the foreground. */
  if (usb_running) {
    NVIC_ENABLE = USB_IRQ_BIT;
  }
}

uint8_t usb_cdc_receive(uint32_t epoch, uint8_t bytes[USB_CDC_PACKET_BYTES]) {
  uint8_t length = 0u;

  /* Copy at most one packet. Recheck the epoch under the mask so bytes
   * arriving after a reset cannot join the previous stream's partial line.
   */
  lock_stream();
  if (usb_running && epoch == connection_epoch && mailbox == MAILBOX_RECEIVED) {
    length = bulk_length;
    for (uint8_t offset = 0u; offset < length; ++offset) {
      bytes[offset] = bulk_packet[offset];
    }
    mailbox = MAILBOX_EMPTY;
    NVIC_PEND = USB_IRQ_BIT;
  }
  unlock_stream();
  return length;
}

bool usb_cdc_transmit(uint32_t epoch, const uint8_t *bytes, uint8_t length) {
  bool queued = false;

  /* If a prior packet is still waiting, return immediately. The application
   * decides whether to retain an acknowledgment or replace old telemetry.
   */
  lock_stream();
  if (usb_running && epoch == connection_epoch && configuration != 0u &&
      transmit_length == 0u && length != 0u && length <= PACKET_BYTES) {
    for (uint8_t offset = 0u; offset < length; ++offset) {
      transmit_packet[offset] = bytes[offset];
    }
    transmit_length = length;
    queued = true;
    NVIC_PEND = USB_IRQ_BIT;
  }
  unlock_stream();
  return queued;
}
