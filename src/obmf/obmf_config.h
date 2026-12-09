/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * OBMF-ICP 1.0.0 with Errata 1 config tool definitions, limited to Channel 0 and the GPIO,
 * Serial and I2C Controller channel types. Page and table numbers refer to obmf-icp-1-0-0.pdf.
 * Errata 1 adds GPIO_DEFAULT_OUTPUT Hi-Z, GPIO_DIRECTION Disabled, the I2C fields at 0x02-0x06
 * and a read-write OBMF_DEVICE_NAME.
 *
 * Multi-byte wire fields are byte arrays and are read and written with obmf_le16/32 and
 * obmf_put_le16/32, so the layouts do not depend on host endianness or alignment.
 */

#ifndef OBMF_CONFIG_H
#define OBMF_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <libusb-1.0/libusb.h>

#define OBMF_CH_NAME_LEN 16 /* Table 65 */
#define OBMF_DEVICE_NAME_LEN 32 /* Table 64 */
#define OBMF_INTERFACE_ID_MAX 64
#define OBMF_MAX_CHANNELS 256 /* channel numbers are one byte; index 0 (Channel 0) is unused */
/* Sizes of local buffers that hold a field label and a formatted mismatch/error message. */
#define OBMF_MSG_FIELD_LEN 64
#define OBMF_MSG_DETAIL_LEN 160
#define OBMF_YAML_SCHEMA_VERSION 1

/* Sizes of the packed wire structures, from the OBMF-ICP specification. */
#define OBMF_USB_FUNC_DESC_SIZE 14 /* OCP_OBMF_FUNCTIONAL descriptor */
#define OBMF_MSG_HEADER_SIZE 4
#define OBMF_MMIO_HEADER_SIZE 2
#define OBMF_MMIO_SHORT_READ_REQ_SIZE 8
#define OBMF_MMIO_SHORT_WRITE_REQ_SIZE 6
#define OBMF_CH0_REGS_SIZE 0x30 /* Table 64: the CHANNEL_OFFSET table starts here */
#define OBMF_CHCFG_HDR_SIZE 0x24 /* Table 65: CONFIGURATION_DATA starts here */
#define OBMF_GPIO_CFG_HDR_SIZE 2
#define OBMF_GPIO_ENTRY_SIZE 50 /* Table 77 */
#define OBMF_SERIAL_CFG_SIZE 7
#define OBMF_I2C_CFG_SIZE 7 /* Table 79 */

/*
 * Largest vendor-defined blob this tool writes to, or reads from, the Channel 0 vendor region.
 * The spec does not define the region's size, so this is a limit of the tool, not of the
 * protocol.
 */
#define OBMF_VENDOR_MAX_BYTES 1024

#define OBMF_USB_TIMEOUT_MS 1000
/* Max wait for one response; also the hard cap on drain_bulk_in() if IN never goes quiet. */
#define OBMF_USB_RESPONSE_TIMEOUT_MS 1000
/* drain_bulk_in treats this much IN silence as "empty". */
#define OBMF_USB_DRAIN_QUIET_MS 50

/*
 * From the OBMF-ICP over USB class specification (obmf-icp-over-usb-1-0)
 */
#define OBMF_USB_EP_MIN_SIZE 64
#define OBMF_USB_EP_MAX_SIZE 1024 /* SuperSpeed bulk wMaxPacketSize */

#define OBMF_USB_CLASS 0xef
#define OBMF_USB_SUBCLASS 0x09
#define OBMF_USB_PROTOCOL 0x01

/* bNumEndpoints: Bulk IN/OUT, plus optional Interrupt IN and/or OUT */
#define OBMF_USB_NUM_ENDPOINTS_MIN 2
#define OBMF_USB_NUM_ENDPOINTS_MAX 4

/* OCP_OBMF_FUNCTIONAL class-specific descriptor (spec 5.2) */
#define OBMF_USB_CS_INTERFACE 0x24
#define OBMF_USB_FUNC_SUBTYPE 0x01

#define OBMF_CH0_ID 0

/* Message header flags (Table 3, p26) */
#define OBMF_MSG_RQRESP_BIT 0x80
#define OBMF_MSG_STATUS_MASK 0x7f

/* Generic status codes (Table 4, p26) */
#define OBMF_STATUS_SUCCESS 0x00
#define OBMF_STATUS_INVALID 0x01
#define OBMF_STATUS_TIMEOUT 0x02
#define OBMF_STATUS_BUSY 0x03
#define OBMF_STATUS_PERMANENT_ERROR 0x04
#define OBMF_STATUS_UNKNOWN_CHANNEL 0x05
#define OBMF_STATUS_SIZE_UNSUPPORTED 0x06

/* Channel-specific status codes, 0x40-0x7f */
#define OBMF_STATUS_MMIO_ADDR_RANGE 0x40 /* Table 7, p27 */
#define OBMF_STATUS_MMIO_ACCESS_DENIED 0x41
#define OBMF_STATUS_GPIO_INDEX 0x40 /* Table 17, p30 */
#define OBMF_STATUS_GPIO_NO_INTERRUPT 0x41
#define OBMF_STATUS_GPIO_BAD_OP 0x42 /* Read on OUT, Write on IN, or any operation on DISABLED */
#define OBMF_STATUS_GPIO_PARTIAL 0x43 /* operation failed for at least one requested GPIO */
#define OBMF_STATUS_SERIAL_LINE_TIMEOUT 0x40 /* Table 21, p34 */
#define OBMF_STATUS_I2C_TIMEOUT 0x40 /* Table 25, p37 */
#define OBMF_STATUS_I2C_ARB_LOST 0x41
#define OBMF_STATUS_I2C_BUS_BUSY 0x42
#define OBMF_STATUS_I2C_NACK 0x43

/* Set in obmf_config_error when failure was not an OBMF status byte in the response. */
#define OBMF_STATUS_NONE 0xff

/* MMIO Short transactions: the only way Channel 0 is accessed (Tables 5-11, p27-28) */
#define OBMF_MMIO_SHORT_READ 0
#define OBMF_MMIO_SHORT_WRITE 1
#define OBMF_MMIO_TXN_MASK 0x07

/*
 * Channel 0 guarantees 64 byte Short Read/Write payloads (p13, requirement 30). The 64 bytes
 * is assumed to include the MMIO header, so usable data per transaction is smaller.
 * The Short Read response is assumed to carry the 2 byte MMIO header too (Table 9 does not
 * say); verify on a device.
 */
#define OBMF_CH0_PAYLOAD_MIN 64
#define OBMF_MMIO_SHORT_WRITE_OVERHEAD (sizeof(struct obmf_mmio_short_write_req))
#define OBMF_MMIO_SHORT_READ_RESP_OVERHEAD (sizeof(struct obmf_mmio_hdr))

/* CONFIG_STATUS bits (16-bit, read-only) */
#define OBMF_CFGSTAT_LOCK_SUPPORTED 0x0001
#define OBMF_CFGSTAT_LOCKED 0x0002 /* MANUF_CONFIG_LOCKED: Channel 0 and all channels locked */
#define OBMF_CFGSTAT_RUNTIME_SUPPORTED 0x0004
#define OBMF_CFGSTAT_MANUF_VALID 0x0008
#define OBMF_CFGSTAT_RUNTIME_APPLIED 0x0010
#define OBMF_CFGSTAT_CONFIG_VALID 0x0020 /* Channel 0 */
#define OBMF_CFGSTAT_CONFIG_LOCKED 0x0040 /* Channel 0 */

/*
 * CONFIG_CONTROL bits (16-bit). Write exact values, never read-modify-write.
 * Bit 0 RUNTIME_CONFIG_DISABLE is deliberately not defined: this tool must never set it.
 * Bit 1 MANUF_PERSIST_ON_APPLY is defined only so a pending request can be refused before an
 * apply. This tool must never write it.
 */
#define OBMF_CFGCTL_PERSIST_ON_APPLY 0x0002 /* read only, never write */
#define OBMF_CFGCTL_APPLY 0x0004 /* write-1, self-clearing */
#define OBMF_CFGCTL_LOCK_REQUEST 0x0008 /* Channel 0 lock selection */
#define OBMF_CFGCTL_LOCK_COMMIT 0x0010 /* global commit, write-1, self-clearing */

/*
 * Channel configuration space common header (Table 65). Its register offsets are relative to
 * the CHANNEL_OFFSET[N] value in Channel 0 space.
 */

/* Channel type bytes. Only CONFIG, GPIO, SERIAL and I2C_CONTROLLER are supported by the tool. */
#define OBMF_CH_TYPE_CONFIG 0x00 /* Channel 0, never appears in the offset table */
#define OBMF_CH_TYPE_MMIO 0x01
#define OBMF_CH_TYPE_GPIO 0x02
#define OBMF_CH_TYPE_SERIAL 0x03
#define OBMF_CH_TYPE_I2C_CONTROLLER 0x04
#define OBMF_CH_TYPE_I2C_TARGET 0x05
#define OBMF_CH_TYPE_I3C_CONTROLLER 0x06
#define OBMF_CH_TYPE_IPMI 0x07
#define OBMF_CH_TYPE_SPI_CONTROLLER 0x08
#define OBMF_CH_TYPE_IO 0x09
#define OBMF_CH_TYPE_MEMORY_DEVICE 0x0a
#define OBMF_CH_TYPE_TPM 0x0b
#define OBMF_CH_TYPE_RTC 0x0c
#define OBMF_CH_TYPE_RESERVED_MIN 0x0d
#define OBMF_CH_TYPE_RESERVED_MAX 0xf7
#define OBMF_CH_TYPE_OEM_MIN 0xf8

/* DEVICE_ROLE (read-only). 3-255 is reserved. */
#define OBMF_ROLE_PRODUCER 0
#define OBMF_ROLE_CONSUMER 1
#define OBMF_ROLE_SYMMETRIC 2

/* CHANNEL_STATUS (16-bit, all read-only) */
#define OBMF_CHSTAT_HEALTH_MASK 0x000f
#define OBMF_CHSTAT_RESET_DONE 0x0010 /* clears on read */
#define OBMF_CHSTAT_CONFIG_VALID 0x0020
#define OBMF_CHSTAT_CONFIG_LOCKED 0x0040 /* per-channel persistent lock */
#define OBMF_CHSTAT_ERROR 0x0080
#define OBMF_CHSTAT_RUNTIME_SUPPORTED 0x0100
#define OBMF_CHSTAT_ENABLED 0x0200 /* CHANNEL_ENABLED: state after the last apply or reset */

#define OBMF_HEALTH_UNKNOWN 0
#define OBMF_HEALTH_OK 1
#define OBMF_HEALTH_DISABLED 2
#define OBMF_HEALTH_NOT_READY 3 /* not ready, config absent or in error */
#define OBMF_HEALTH_ERROR 15

/*
 * CHANNEL_CONTROL (16-bit, rw). Write exact values, never read-modify-write.
 * Bit 5 RUNTIME_CONFIG_DISABLE is deliberately not defined: this tool must never set it.
 */
#define OBMF_CHCTL_ENABLE \
	0x0001 /* write-1, self-clearing after apply or reset; state is CHSTAT_ENABLED */
#define OBMF_CHCTL_RESET 0x0002 /* write-1, self-clearing */
#define OBMF_CHCTL_APPLY 0x0004 /* write-1, self-clearing; result in CONFIG_VALID */
#define OBMF_CHCTL_LOCK_REQUEST 0x0008 /* MANUF_CONFIG_LOCK_REQUEST, select for global commit */
#define OBMF_CHCTL_CLEAR_ERROR 0x0010

/* Channel-specific status/control bytes (Tables 67-69, p66-67) */
/* GPIO */
#define OBMF_GPIO_STAT_INDEX_ERROR 0x01
#define OBMF_GPIO_STAT_INTERRUPT_PENDING 0x02
#define OBMF_GPIO_STAT_OUTPUT_PERSIST_ACTIVE 0x04
#define OBMF_GPIO_CTL_CLEAR_STATUS 0x01
/* Serial: SERIAL_STATUS is reserved */
#define OBMF_SERIAL_CTL_RX_STATE 0x01
#define OBMF_SERIAL_CTL_TX_STATE 0x02
#define OBMF_SERIAL_CTL_RX_OVERRIDE_ENABLE 0x04
#define OBMF_SERIAL_CTL_TX_OVERRIDE_ENABLE 0x08
/* I2C Controller */
#define OBMF_I2C_STAT_SDA_LOW_TIMEOUT 0x01
#define OBMF_I2C_STAT_SCL_LOW_TIMEOUT 0x02
#define OBMF_I2C_STAT_BUS_RECOVERY_FAILED 0x04
#define OBMF_I2C_STAT_BUS_RECOVERY_SUCCESS 0x08
#define OBMF_I2C_CTL_SDA_STATE 0x01
#define OBMF_I2C_CTL_SCL_STATE 0x02
#define OBMF_I2C_CTL_TRIGGER_BUS_RECOVERY 0x04
#define OBMF_I2C_CTL_CLEAR_STATUS 0x08
#define OBMF_I2C_CTL_AUTO_BUS_RECOVERY_ENABLE 0x10
#define OBMF_I2C_CTL_SDA_OVERRIDE_ENABLE 0x20
#define OBMF_I2C_CTL_SCL_OVERRIDE_ENABLE 0x40

/* GPIO config wire layout (Tables 76-77, p70-71) */
#define OBMF_GPIO_NAME_LEN 32
#define OBMF_GPIO_MAX_COUNT 4096
#define OBMF_GPIO_INDEX_MASK 0x0fff /* bits 15:12 reserved, write 0 */

#define OBMF_GPIO_DIR_OUTPUT 0
#define OBMF_GPIO_DIR_INPUT 1
#define OBMF_GPIO_DIR_DISABLED 2
#define OBMF_GPIO_OUT_LOW 0
#define OBMF_GPIO_OUT_HIGH 1
#define OBMF_GPIO_OUT_HIZ 2
#define OBMF_GPIO_DRIVE_PUSH_PULL 0
#define OBMF_GPIO_DRIVE_OPEN_DRAIN 1
#define OBMF_GPIO_DRIVE_OPEN_SOURCE 2
#define OBMF_GPIO_BIAS_NONE 0
#define OBMF_GPIO_BIAS_PULL_UP 1
#define OBMF_GPIO_BIAS_PULL_DOWN 2

/* GPIO numeric fields */
#define OBMF_GPIO_BIAS_PULL_OHM_STEP 16u
#define OBMF_GPIO_BIAS_PULL_OHM_MAX (65535u * OBMF_GPIO_BIAS_PULL_OHM_STEP)
#define OBMF_GPIO_WIRE_U16_MAX 65535u

/* Entry i starts at 0x02 + 0x32 * i (Table 76) */
#define OBMF_GPIO_CFG_SIZE(count)                   \
	(sizeof(struct obmf_gpio_config_hdr_wire) + \
	 (size_t)(count) * sizeof(struct obmf_gpio_entry_wire))

/* Serial config wire layout (Table 78, p71-72) */
#define OBMF_SERIAL_PARITY_MASK 0x0f
#define OBMF_SERIAL_FLOW_SHIFT 4
#define OBMF_SERIAL_FLOW_MASK 0xf0

#define OBMF_PARITY_NONE 0
#define OBMF_PARITY_ODD 1
#define OBMF_PARITY_EVEN 2
#define OBMF_PARITY_MARK 3
#define OBMF_PARITY_SPACE 4

#define OBMF_FLOW_NONE 0
#define OBMF_FLOW_XON_XOFF 1
#define OBMF_FLOW_RTS_CTS 2
#define OBMF_FLOW_DSR_DTR 3

/*
 * The OBMF spec gives no range for data or stop bits; these are carried over
 * from LSTP as a tool choice.
 */
#define OBMF_SERIAL_DATA_BITS_MIN 5
#define OBMF_SERIAL_DATA_BITS_MAX 8
#define OBMF_SERIAL_STOP_BITS_MIN 1
#define OBMF_SERIAL_STOP_BITS_MAX 2

/* I2C Controller config wire layout (Table 79, p72, as amended by Errata 1) */
#define OBMF_I2C_SPEED_100K 0
#define OBMF_I2C_SPEED_400K 1
#define OBMF_I2C_SPEED_1M 2
#define OBMF_I2C_SPEED_3P4M 3 /* 4-255 reserved */

#define OBMF_I2C_OPT_BUS_RECOVERY_SUPPORTED 0x01
#define OBMF_I2C_OPT_AUTO_BUS_RECOVERY_SUPPORTED 0x02
#define OBMF_I2C_OPT_BUS_OVERRIDE_SUPPORTED 0x04

/* YAML and wire use the same contiguous 0-255 range (uint8). */
#define OBMF_I2C_BUS_LIMIT_MAX 255u
/* GLITCH_FILTER_WIDTH_NS is a 16-bit little-endian field. */
#define OBMF_I2C_GLITCH_FILTER_MAX 65535u

/* Channel 0 read/write limits and retries */
/* Largest config is GPIO: 2 + 50 * 4096 = 204802 bytes, ~3531 chunks at 58 bytes. */
#define OBMF_CFG_MAX_READ_LOOPS 4096
/* Writes send each GPIO entry's 47 read-write bytes as its own chunk: up to 4096 chunks. */
#define OBMF_CFG_MAX_WRITE_LOOPS 8192
#define OBMF_USB_EXCHANGE_RETRIES 3

/* After APPLY_CONFIGURATION: poll CONFIGURATION_VALID / HEALTH_STATUS for this long. */
#define OBMF_APPLY_TIMEOUT_MS 1000
#define OBMF_APPLY_POLL_MS 10

/* Sysfs paths */
#define OBMF_USB_SYSFS_DEVICES "/sys/bus/usb/devices"
#define OBMF_DRIVER_SYSFS_OBMF "/sys/bus/usb/drivers/obmf" /* TODO: confirm driver name */
#define OBMF_SYSFS_PATH_MAX 512

enum obmf_config_op {
	OBMF_CFG_OP_NONE = 0,
	OBMF_CFG_OP_READ_DEVICE_INFO,
	OBMF_CFG_OP_READ_CHANNEL_HDR,
	OBMF_CFG_OP_READ_CONFIG,
	OBMF_CFG_OP_WRITE_CONFIG,
	OBMF_CFG_OP_WRITE_CHANNEL_CONTROL,
	OBMF_CFG_OP_APPLY_CHANNEL,
	OBMF_CFG_OP_READ_CONFIG_STATUS,
	OBMF_CFG_OP_SELECT_LOCK,
	OBMF_CFG_OP_COMMIT_LOCK,
	OBMF_CFG_OP_VALIDATE_CH0,
	OBMF_CFG_OP_WRITE_VENDOR,
	OBMF_CFG_OP_READ_VENDOR,
};

struct obmf_config_error {
	int err;
	uint8_t ch_id;
	uint8_t ch_type;
	uint8_t ch_flags; /* CHANNEL_CONTROL */
	uint8_t obmf_status;
	uint8_t health_status; /* last HEALTH_STATUS read, if applicable */
	uint32_t offset; /* offset within the channel configuration space */
	uint16_t chunk_len;
	char ch_name[OBMF_CH_NAME_LEN + 1];
	enum obmf_config_op op;
};

struct obmf_config_error_meta {
	uint8_t ch_type;
	uint16_t chunk_len;
	uint8_t ch_flags;
	const char *ch_name;
};

/* Message header (Table 3, p26) */
struct obmf_msg_header {
	uint8_t channel;
	uint8_t status_rqresp; /* [6:0] status (0 in a request), [7] RqResp */
	uint8_t size[2]; /* payload bytes, little endian */
} __attribute__((packed));

/* Start of every MMIO channel payload (Table 5, p27) */
struct obmf_mmio_hdr {
	uint8_t txn; /* [2:0] transaction type, rest reserved 0 */
	uint8_t reserved;
} __attribute__((packed));

/* Table 8, p28 */
struct obmf_mmio_short_read_req {
	struct obmf_mmio_hdr hdr;
	uint8_t addr[4];
	uint8_t len[2];
} __attribute__((packed));

/* Table 10, p28: data[] follows; Size in the message header covers hdr + addr + data */
struct obmf_mmio_short_write_req {
	struct obmf_mmio_hdr hdr;
	uint8_t addr[4];
} __attribute__((packed));

/* Channel 0 register map (Table 64) */
struct obmf_ch0_regs_wire {
	uint8_t version_minor_bcd;
	uint8_t version_major_bcd;
	uint8_t vendor_id[2];
	uint8_t device_id[2];
	char device_name[OBMF_DEVICE_NAME_LEN];
	uint8_t num_channels;
	uint8_t reserved; /* 0x27, reserved for alignment, read as 0 */
	uint8_t config_status[2]; /* 0x28 */
	uint8_t config_control[2]; /* 0x2a */
	uint8_t vendor_cfg_offset[4]; /* 0x2c */
} __attribute__((packed));

/* Channel configuration space common header (Table 65) */
struct obmf_chcfg_hdr_wire {
	uint8_t type;
	uint8_t number;
	char name[OBMF_CH_NAME_LEN];
	uint8_t device_role; /* 0x12 */
	uint8_t reserved0; /* 0x13, reserved for alignment, read as 0 */
	uint8_t status[2]; /* 0x14 */
	uint8_t control[2]; /* 0x16 */
	uint8_t specific_status; /* 0x18 */
	uint8_t specific_control; /* 0x19 */
	uint8_t max_req_payload[2]; /* 0x1a */
	uint8_t max_resp_payload[2]; /* 0x1c */
	uint8_t reserved1[2]; /* 0x1e, reserved for future common-header expansion */
	uint8_t config_size[4]; /* 0x20 */
} __attribute__((packed));

struct obmf_gpio_config_hdr_wire {
	uint8_t count[2]; /* GPIO_COUNT, read-only */
} __attribute__((packed));

struct obmf_gpio_entry_wire {
	uint8_t index[2]; /* [11:0] GPIO_INDEX */
	char name[OBMF_GPIO_NAME_LEN];
	uint8_t direction; /* 0x22 */
	uint8_t default_output; /* 0x23 */
	uint8_t output_drive; /* 0x24 */
	uint8_t output_persist_state; /* 0x25 */
	uint8_t bias_pull_config; /* 0x26 */
	uint8_t reserved0; /* 0x27 reserved for alignment */
	uint8_t bias_pull_strength[2]; /* 0x28, 16 ohm steps */
	uint8_t output_drive_strength[2]; /* 0x2A, mA */
	uint8_t slew_rate[2]; /* 0x2C, 0.1 ns steps */
	uint8_t input_debounce_time[2]; /* 0x2E, us */
	uint8_t reserved1[2]; /* 0x30 reserved for alignment */
} __attribute__((packed));

struct obmf_serial_config_wire {
	uint8_t speed_hz[4];
	uint8_t data_bits;
	uint8_t stop_bits;
	uint8_t line_control; /* [3:0] parity, [7:4] flow control */
} __attribute__((packed));

struct obmf_i2c_config_wire {
	uint8_t speed; /* 0x00 */
	uint8_t options; /* 0x01, read-only capability bits (OBMF_I2C_OPT_*) */
	uint8_t glitch_filter_width_ns[2]; /* 0x02, little-endian */
	uint8_t scl_low_timeout_ms; /* 0x04 */
	uint8_t sda_low_timeout_ms; /* 0x05 */
	uint8_t arbitration_retries; /* 0x06 */
} __attribute__((packed));

/* OCP_OBMF_FUNCTIONAL descriptor (OBMF-ICP over USB spec 5.2, p10-11) */
struct obmf_usb_func_desc {
	uint8_t length; /* 0x0e */
	uint8_t descriptor_type; /* OBMF_USB_CS_INTERFACE */
	uint8_t descriptor_subtype; /* OBMF_USB_FUNC_SUBTYPE */
	uint8_t multimessage_support; /* 0: one message per transfer; others reserved */
	uint8_t max_wr_transfer[2]; /* Bulk OUT, bytes */
	uint8_t max_rd_transfer[2]; /* Bulk IN, bytes */
	uint8_t max_wr_interrupt[2];
	uint8_t max_rd_interrupt[2];
	uint8_t bcd_obmf_version[2];
} __attribute__((packed));

_Static_assert(sizeof(struct obmf_usb_func_desc) == OBMF_USB_FUNC_DESC_SIZE,
	       "OBMF functional descriptor");

_Static_assert(sizeof(struct obmf_msg_header) == OBMF_MSG_HEADER_SIZE, "message header");
_Static_assert(sizeof(struct obmf_mmio_hdr) == OBMF_MMIO_HEADER_SIZE, "MMIO header");
_Static_assert(sizeof(struct obmf_mmio_short_read_req) == OBMF_MMIO_SHORT_READ_REQ_SIZE,
	       "Short Read request");
_Static_assert(sizeof(struct obmf_mmio_short_write_req) == OBMF_MMIO_SHORT_WRITE_REQ_SIZE,
	       "Short Write request");

_Static_assert(sizeof(struct obmf_ch0_regs_wire) == OBMF_CH0_REGS_SIZE, "Channel 0 regs");
_Static_assert(sizeof(struct obmf_chcfg_hdr_wire) == OBMF_CHCFG_HDR_SIZE, "common header");
_Static_assert(sizeof(struct obmf_gpio_config_hdr_wire) == OBMF_GPIO_CFG_HDR_SIZE,
	       "GPIO config header");
_Static_assert(sizeof(struct obmf_gpio_entry_wire) == OBMF_GPIO_ENTRY_SIZE, "GPIO entry");
_Static_assert(sizeof(struct obmf_serial_config_wire) == OBMF_SERIAL_CFG_SIZE, "Serial config");
_Static_assert(sizeof(struct obmf_i2c_config_wire) == OBMF_I2C_CFG_SIZE, "I2C config");

struct obmf_usb_identity {
	char interface_id[OBMF_INTERFACE_ID_MAX];
	uint16_t vid;
	uint16_t pid;
	uint8_t interface_num;
};

/*
 * Channel 0 identity and global lock state. The name is read-write; everything else is
 * read-only (the lock state changes only through the commit step).
 */
struct obmf_device_info {
	uint8_t version_major_bcd;
	uint8_t version_minor_bcd;
	uint16_t vendor_id;
	uint16_t device_id;
	char name[OBMF_DEVICE_NAME_LEN + 1];
	uint8_t num_channels; /* excludes channel 0 */
	uint16_t config_status; /* raw CONFIG_STATUS */
	bool lock_request; /* CONFIG_CONTROL[MANUF_CONFIG_LOCK_REQUEST], used by the commit step */
	uint32_t vendor_cfg_offset;
};

struct obmf_channel {
	bool present;
	uint8_t ch_id;
	uint8_t ch_type;
	bool enabled; /* CHANNEL_CONTROL[CHANNEL_ENABLE] */
	char name[OBMF_CH_NAME_LEN + 1];
	uint8_t *config; /* CONFIGURATION_DATA bytes, serialized wire layout */
	size_t config_len;
	bool lock_request; /* CHANNEL_CONTROL[MANUF_CONFIG_LOCK_REQUEST], used by the commit step */
	uint8_t specific_control; /* CHANNEL_SPECIFIC_CONTROL */
	bool specific_control_known; /* false: leave the byte untouched on write */

	/* Read-only, filled on read; ignored on write (except cfg_space_offset, see below). */
	uint8_t device_role;
	uint16_t ch_status; /* CHANNEL_STATUS, includes CONFIGURATION_LOCKED */
	uint8_t specific_status;
	uint16_t max_req_payload;
	uint16_t max_resp_payload;
	uint32_t cfg_space_offset; /* CHANNEL_OFFSET entry; also set by write_all for apply/commit
				    */
	uint32_t config_size; /* CONFIG_SIZE */
};

/* One USB idVendor:idProduct pair. */
struct obmf_usb_id {
	uint16_t vid;
	uint16_t pid;
};

/*
 * Vendor-defined bytes of the Channel 0 vendor region (VENDOR_CONFIGURATION_OFFSET), an opaque
 * blob that is a read-write Channel 0 field like DEVICE_NAME: buffered until the Channel 0
 * apply, and read back as the applied value. From the YAML (device.vendor_config) it is written
 * as one block at the start of the region, and only to a hub with this USB VID:PID. --read
 * fills it from the device (see obmf_usb_read_vendor_config()).
 */
struct obmf_vendor_config {
	bool present; /* the YAML had a vendor_config block, or --read read a vendor region */
	struct obmf_usb_id usb_id;
	uint8_t data[OBMF_VENDOR_MAX_BYTES];
	size_t len; /* valid bytes in data, 1..OBMF_VENDOR_MAX_BYTES when present */
};

struct obmf_config {
	unsigned int schema_version;
	struct obmf_device_info device;
	bool commit_lock; /* persist after apply; irreversible, see obmf_usb_commit_lock() */
	struct obmf_vendor_config vendor; /* read-write */
	unsigned int skipped_channels; /* on the device, not supported by this tool */
	struct obmf_channel channels[OBMF_MAX_CHANNELS];
};

struct obmf_usb_ctx {
	libusb_context *libctx;
	libusb_device_handle *handle;
	int interface_num;
	bool interface_claimed;
	bool kernel_driver_detached;
	uint8_t ep_out;
	uint8_t ep_in;
	size_t bulk_rx_size;
	size_t bulk_tx_size; /* Bulk OUT wMaxPacketSize */
	size_t max_wr_transfer; /* wMaxWrTransferSize */
	size_t max_rd_transfer; /* wMaxRdTransferSize */
	uint16_t vid;
	uint16_t pid;
	char interface_id[OBMF_INTERFACE_ID_MAX];
};

enum obmf_bound_driver {
	OBMF_DRV_NONE = 0,
	OBMF_DRV_MAIN,
	OBMF_DRV_BLOCKING,
};

/* YAML parse state (obmf_yaml_config.c) */
enum yparse_section {
	YPARSE_ROOT,
	YPARSE_DEVICE,
	YPARSE_CHANNELS,
	YPARSE_CHANNEL,
	YPARSE_CONFIG,
	YPARSE_CONTROL,
	YPARSE_GPIO_PINS,
	YPARSE_GPIO_PIN,
	YPARSE_VENDOR,
};

#define YPARSE_GPIO_PIN_FIELD_NAME (1u << 0)
#define YPARSE_GPIO_PIN_FIELD_DIRECTION (1u << 1)
#define YPARSE_GPIO_PIN_FIELD_DEFAULT_OUTPUT (1u << 2)
#define YPARSE_GPIO_PIN_FIELD_OUTPUT_DRIVE (1u << 3)
#define YPARSE_GPIO_PIN_FIELD_OUTPUT_PERSIST (1u << 4)
#define YPARSE_GPIO_PIN_FIELD_BIAS (1u << 5)
#define YPARSE_GPIO_PIN_FIELD_BIAS_PULL_STRENGTH (1u << 6)
#define YPARSE_GPIO_PIN_FIELD_OUTPUT_DRIVE_STRENGTH (1u << 7)
#define YPARSE_GPIO_PIN_FIELD_SLEW_RATE (1u << 8)
#define YPARSE_GPIO_PIN_FIELD_INPUT_DEBOUNCE (1u << 9)
#define YPARSE_GPIO_PIN_FIELD_INDEX (1u << 10)
#define YPARSE_GPIO_PIN_FIELDS_ALL 0x07ffu

struct yparse_ctx {
	struct obmf_config *cfg;
	enum yparse_section section;
	char pending_key[64];
	unsigned int cur_ch;
	unsigned int cur_pin;
	bool expect_key;
	struct obmf_gpio_entry_wire gpio_pin;
	struct obmf_gpio_entry_wire *gpio_pins;
	unsigned int gpio_ngpio;
	unsigned int gpio_pins_cap;
	bool gpio_have_ngpio;
	struct obmf_i2c_config_wire i2c;
	bool i2c_have_speed;
	bool i2c_have_glitch_filter;
	bool i2c_have_scl_low_timeout;
	bool i2c_have_sda_low_timeout;
	bool i2c_have_arbitration_retries;
	struct obmf_serial_config_wire serial;
	bool serial_have_baud_rate;
	bool serial_have_data_bits;
	bool serial_have_stop_bits;
	bool serial_have_parity;
	bool serial_have_flow;
	bool have_schema_version;
	bool have_protocol;
	bool have_device;
	bool dev_have_name;
	bool dev_have_version;
	bool dev_have_vendor_id;
	bool dev_have_device_id;
	bool dev_have_num_channels;
	bool dev_have_lock_supported;
	bool dev_have_locked;
	bool dev_have_commit_lock;
	bool dev_have_lock_request;
	bool dev_have_vendor_config;
	bool vendor_have_usb_id;
	bool vendor_have_data;
	bool ch_have_type;
	bool ch_have_enabled;
	bool ch_have_name;
	bool ch_have_device_role;
	bool ch_have_configuration_locked;
	bool ch_have_lock_request;
	bool ch_have_config;
	bool ch_have_control;
	bool control_have_auto_recovery;
	bool gpio_have_pins_map;
	uint8_t gpio_pins_seen[(OBMF_GPIO_MAX_COUNT + 7) / 8];
	uint16_t gpio_pin_fields;
};

int obmf_discover(const char *usb_path, struct obmf_usb_identity *out);
enum obmf_bound_driver obmf_get_bound_driver(const char *interface_id);
int obmf_prepare_for_userspace(const char *interface_id, bool *had_main_driver);
int obmf_main_driver_unbind(const char *interface_id);
int obmf_main_driver_bind(const char *interface_id);

struct obmf_usb_ctx *obmf_usb_open(const struct obmf_usb_identity *id);
void obmf_usb_close(struct obmf_usb_ctx *ctx);

/* Max MMIO data bytes per Channel 0 Short Read / Short Write transaction on this transport. */
size_t obmf_usb_read_chunk_max(const struct obmf_usb_ctx *ctx);
size_t obmf_usb_write_chunk_max(const struct obmf_usb_ctx *ctx);
bool obmf_usb_error_retriable(int err);

/* Monotonic milliseconds, for wall-clock deadlines. */
uint64_t monotonic_cntr_ms_gettime(void);

/* Channel 0 register access: chunked MMIO Short Read / Short Write. */
int obmf_usb_read_config(struct obmf_usb_ctx *ctx, uint32_t addr, uint8_t *buf, size_t len,
			 uint8_t *obmf_status_out);
int obmf_usb_write_config(struct obmf_usb_ctx *ctx, uint32_t addr, const uint8_t *buf, size_t len,
			  uint8_t *obmf_status_out);

int obmf_usb_read_device_info(struct obmf_usb_ctx *ctx, struct obmf_device_info *info,
			      struct obmf_config_error *err);

/*
 * Enable (as in ch) plus APPLY_CONFIGURATION, wait for the apply bit to clear, then for
 * CONFIGURATION_VALID.
 * ch->cfg_space_offset must be set, as obmf_usb_write_all_channels() does.
 */
int obmf_usb_apply_channel(struct obmf_usb_ctx *ctx, const struct obmf_channel *ch,
			   struct obmf_config_error *err);

/*
 * Persist to storage: lock request on Channel 0 (device.lock_request) and on every channel with
 * lock_request, then the global commit. IRREVERSIBLE: sets MANUF_CONFIG_LOCKED. Equivalent of
 * LSTP's locked write mode, and the caller must have obtained explicit confirmation first.
 */
int obmf_usb_commit_lock(struct obmf_usb_ctx *ctx, const struct obmf_config *cfg,
			 struct obmf_config_error *err);

int obmf_usb_read_all_channels(struct obmf_usb_ctx *ctx, struct obmf_config *cfg,
			       struct obmf_config_error *err);
/*
 * Refuses a commit on a locked device; otherwise applies runtime-only. Every YAML channel must
 * exist on the device with the same type and CONFIG_SIZE; checked before anything is written.
 * Applies each channel but does not persist (see obmf_usb_commit_lock).
 */
int obmf_usb_write_all_channels(struct obmf_usb_ctx *ctx, struct obmf_config *cfg,
				struct obmf_config_error *err);

/*
 * Read back cfg->vendor and compare it with the YAML bytes. Does nothing when the YAML had no
 * vendor_config. Mismatches are printed to output and counted in *mismatches; a failed read
 * returns a negative errno with err set. Call after obmf_usb_write_all_channels() succeeded
 * (reads return the applied value).
 */
int obmf_usb_verify_vendor_config(struct obmf_usb_ctx *ctx, const struct obmf_config *cfg,
				  FILE *output, unsigned int *mismatches,
				  struct obmf_config_error *err);

/*
 * Read the entire vendor region: from its start, for up to OBMF_VENDOR_MAX_BYTES or until the
 * device refuses a read. Its length is not known, so the tail may belong to another channel.
 * cfg->device.vendor_cfg_offset must be filled (obmf_usb_read_all_channels() does it). Fills
 * cfg->vendor (usb_id = vid:pid) when anything was read, and leaves it empty when the device
 * has no vendor region. A failed USB transfer returns a negative errno with err set.
 */
int obmf_usb_read_vendor_config(struct obmf_usb_ctx *ctx, struct obmf_config *cfg, uint16_t vid,
				uint16_t pid, struct obmf_config_error *err);

int obmf_config_write_yaml(const struct obmf_config *cfg, const char *path);
int obmf_config_read_yaml(struct obmf_config *cfg, const char *path);
void obmf_config_init(struct obmf_config *cfg);
void obmf_config_free(struct obmf_config *cfg);

void obmf_config_error_init(struct obmf_config_error *err);
const char *obmf_status_str(uint8_t status);
const char *obmf_config_op_str(enum obmf_config_op op);
void obmf_config_error_print(const struct obmf_config_error *err, FILE *output);
void obmf_describe_config_offset(uint8_t ch_type, size_t off, char *buf, size_t len);

const char *obmf_channel_type_str(uint8_t wire_type);

/* Defined in obmf_usb.c */
void obmf_config_set_debug(bool enable);
void obmf_config_debug(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void obmf_config_dbg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

uint16_t obmf_le16(const uint8_t *p);
uint32_t obmf_le32(const uint8_t *p);
void obmf_put_le16(uint8_t *p, uint16_t v);
void obmf_put_le32(uint8_t *p, uint32_t v);
void obmf_copy_name(char *dst, size_t dst_len, const char *src, size_t src_len);

int obmf_usb_read_reg16(struct obmf_usb_ctx *ctx, uint32_t addr, uint16_t *value,
			uint8_t *obmf_status_out);
int obmf_usb_write_reg16(struct obmf_usb_ctx *ctx, uint32_t addr, uint16_t value,
			 uint8_t *obmf_status_out);
int obmf_usb_read_config_status(struct obmf_usb_ctx *ctx, uint16_t *config_status,
				uint8_t *obmf_status_out);
/* Apply Channel 0 (CONFIG_CONTROL[APPLY_CONFIGURATION]) and wait for CONFIGURATION_VALID. */
int obmf_usb_apply_ch0(struct obmf_usb_ctx *ctx, struct obmf_config_error *err);

void obmf_restore_file_to_invoker(int fd, const char *path);

int obmf_status_to_errno(uint8_t status);
int obmf_libusb_err(int err);

const char *obmf_role_str(uint8_t v);
const char *obmf_health_str(uint8_t v);
const char *obmf_gpio_direction_str(uint8_t v);
const char *obmf_gpio_level_str(uint8_t v);
const char *obmf_gpio_drive_str(uint8_t v);
const char *obmf_gpio_bias_str(uint8_t v);
const char *obmf_serial_parity_str(uint8_t v);
const char *obmf_serial_flow_str(uint8_t v);
const char *obmf_i2c_speed_str(uint8_t v);

int obmf_parse_bool(const char *v, bool *out);
int obmf_parse_channel_type(const char *s, uint8_t *out);
bool obmf_channel_type_is_reserved(uint8_t wire_type);
bool obmf_channel_type_supported(uint8_t wire_type);
int obmf_parse_role(const char *s, uint8_t *out);
int obmf_parse_gpio_direction(const char *s, uint8_t *out);
int obmf_parse_gpio_level(const char *s, uint8_t *out);
int obmf_parse_gpio_drive(const char *s, uint8_t *out);
int obmf_parse_gpio_bias(const char *s, uint8_t *out);
uint8_t obmf_parse_i2c_speed(const char *s);
int obmf_parse_serial_parity_nibble(const char *s, uint8_t *out);
int obmf_parse_serial_flow_nibble(const char *s, uint8_t *out);
int obmf_parse_usb_id(const char *s, struct obmf_usb_id *out);
int obmf_parse_hex_bytes(const char *s, uint8_t *out, size_t max_len, size_t *out_len);

int obmf_validate_serial_config(const struct obmf_serial_config_wire *cfg);
int obmf_validate_i2c_config(const struct obmf_i2c_config_wire *cfg);
int obmf_validate_gpio_entry(const struct obmf_gpio_entry_wire *cfg);
bool obmf_gpio_pin_name_valid(const char *name, size_t len);
/* Checks the block: 1..OBMF_VENDOR_MAX_BYTES bytes. */
int obmf_validate_vendor_config(const struct obmf_vendor_config *vendor);
/* True when vid:pid equals vendor->usb_id. */
bool obmf_vendor_config_matches(const struct obmf_vendor_config *vendor, uint16_t vid,
				uint16_t pid);

unsigned int obmf_config_compare_written(const struct obmf_config *expected,
					 const struct obmf_config *actual, FILE *output);

#endif /* OBMF_CONFIG_H */
