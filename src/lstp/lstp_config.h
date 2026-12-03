/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef LSTP_CONFIG_H
#define LSTP_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <libusb-1.0/libusb.h>

#define LSTP_CH_NAME_LEN 16
#define LSTP_INTERFACE_ID_MAX 64
#define LSTP_MAX_CHANNELS 256
#define LSTP_YAML_SCHEMA_VERSION 1

#define LSTP_USB_TIMEOUT_MS 1000
/* Max wait for one response; also the hard cap on drain_bulk_in() if IN never goes quiet. */
/* 10x the LSTP spec timeout to accomodate if the host or bus is slow and introduces extra latency.
 */
#define LSTP_USB_RESPONSE_TIMEOUT_MS 1000
/* drain_bulk_in treats this much IN silence as "empty". */
#define LSTP_USB_DRAIN_QUIET_MS 50
#define LSTP_USB_EP_MIN_SIZE 64
#define LSTP_USB_EP_MAX_SIZE 512

#define LSTP_USB_CLASS 0xff
#define LSTP_USB_SUBCLASS 0x3f
#define LSTP_USB_PROTOCOL 0x01

#define LSTP_CH0_ID 0
#define LSTP_CH0_CMD_READ_CONFIG 0x08
#define LSTP_CH0_CMD_WRITE_CONFIG 0x09
#define LSTP_CH0_CMD_WRITE_CONFIG_MODE 0x0a
#define LSTP_CH0_CMD_READ_CONFIG_MODE 0x0b
#define LSTP_CH_FLAG_ENABLE (1u << 0)

/* Management config mode */
#define LSTP_CONFIG_MODE_NONVOLATILE 0x00
#define LSTP_CONFIG_MODE_LOCKED 0x01
#define LSTP_CONFIG_MODE_VOLATILE 0x02

/* Channel type bytes */
#define LSTP_CH_TYPE_MGMT 0x00
#define LSTP_CH_TYPE_SPI 0x01
#define LSTP_CH_TYPE_GPIO 0x02
#define LSTP_CH_TYPE_I2C 0x03
#define LSTP_CH_TYPE_UART 0x04
#define LSTP_CH_TYPE_IPMI 0x05
#define LSTP_CH_TYPE_MMIO 0x06
#define LSTP_CH_TYPE_RESERVED_MIN 0x07
#define LSTP_CH_TYPE_RESERVED_MAX 0x7e
#define LSTP_CH_TYPE_OEM_MIN 0x7f

/* GPIO config wire layout */
#define LSTP_GPIO_PIN_NAME_LEN 32
#define LSTP_GPIO_MAX_NGPIO_BLOCK 255

/* SPI config */
#define LSTP_SPI_MIN_NUM_DEVICES 1
#define LSTP_SPI_MAX_NUM_DEVICES 2

/* I2C config */
/* YAML and wire use the same contiguous 0–255 range (uint8). */
#define LSTP_I2C_BUS_LIMIT_MAX 255u

/* UART config */
#define LSTP_UART_DATA_BITS_MIN 5
#define LSTP_UART_DATA_BITS_MAX 8
#define LSTP_UART_STOP_BITS_MIN 1
#define LSTP_UART_STOP_BITS_MAX 2

/* GPIO numeric fields */
#define LSTP_GPIO_BIAS_PULL_OHM_STEP 16u
#define LSTP_GPIO_BIAS_PULL_OHM_MAX (65535u * LSTP_GPIO_BIAS_PULL_OHM_STEP)
#define LSTP_GPIO_WIRE_U16_MAX 65535u

/* USB interface */
#define LSTP_USB_NUM_ENDPOINTS 2

/* READ/WRITE_CONFIG limits and retries */
#define LSTP_READ_CONFIG_MAX 0xffffu
/* Legacy READ_CONFIG fallback length. Remove with lstp_usb_read_config() fallback. */
#define LSTP_DEPRECATED_READ_CONFIG_MAX 0
#define LSTP_CFG_MAX_READ_LOOPS 256
#define LSTP_USB_EXCHANGE_RETRIES 3

/* Sysfs paths */
#define LSTP_USB_SYSFS_DEVICES "/sys/bus/usb/devices"
#define LSTP_DRIVER_SYSFS_LSTP "/sys/bus/usb/drivers/lstp"
#define LSTP_SYSFS_PATH_MAX 512

/* Set in lstp_config_error when failure was not an LSTP status byte in the response. */
#define LSTP_STATUS_NONE 0xff

enum lstp_config_op {
	LSTP_CFG_OP_NONE = 0,
	LSTP_CFG_OP_READ_CONFIG,
	LSTP_CFG_OP_WRITE_CONFIG,
	LSTP_CFG_OP_READ_CONFIG_MODE,
	LSTP_CFG_OP_WRITE_CONFIG_MODE,
	LSTP_CFG_OP_VALIDATE_CH0,
};

struct lstp_config_error {
	int err;
	uint8_t ch_id;
	uint8_t ch_type;
	uint8_t ch_flags;
	uint8_t lstp_status;
	uint16_t offset;
	uint16_t chunk_len;
	char ch_name[LSTP_CH_NAME_LEN + 1];
	enum lstp_config_op op;
};

struct lstp_config_error_meta {
	uint8_t ch_type;
	uint16_t chunk_len;
	uint8_t ch_flags;
	const char *ch_name;
};

struct lstp_header {
	uint8_t ch_id;
	uint8_t cmd_status;
	uint16_t length;
} __attribute__((packed));

struct lstp_read_config_req {
	uint8_t target_ch_id;
	uint16_t offset;
	uint16_t read_len;
} __attribute__((packed));

struct lstp_read_config_resp {
	uint8_t ch_type;
	uint8_t ch_flags;
	char ch_name[LSTP_CH_NAME_LEN];
} __attribute__((packed));

struct lstp_write_config_req {
	uint8_t target_ch_id;
	uint16_t offset;
	uint8_t ch_type;
	uint8_t ch_flags;
	char ch_name[LSTP_CH_NAME_LEN];
} __attribute__((packed));

struct lstp_mgmt_config {
	uint8_t lstp_version;
	uint8_t num_channels;
} __attribute__((packed));

struct lstp_gpio_pin_config_wire {
	uint8_t direction; /* offset 0x0 */
	uint8_t default_output; /* 0x1 */
	uint8_t output_drive_config; /* 0x2 */
	uint8_t output_persist_state; /* 0x3 */
	uint8_t bias_pull_config; /* 0x4 */
	uint16_t bias_pull_strength; /* 0x5, 16 ohm steps */
	uint16_t output_drive_strength; /* 0x7, mA */
	uint16_t slew_rate; /* 0x9, 0.1 ns steps */
	uint16_t input_debounce_time; /* 0xB, us */
	uint8_t led_support; /* 0xD */
	uint8_t reserved_e; /* 0xE */
	uint8_t reserved_f; /* 0xF */
} __attribute__((packed));

struct lstp_gpio_pin_wire {
	char pin_name[LSTP_GPIO_PIN_NAME_LEN];
	struct lstp_gpio_pin_config_wire config;
} __attribute__((packed));

struct lstp_spi_config_wire {
	uint8_t num_devices;
	uint32_t clock_speed;
	uint16_t output_drive_strength;
	uint16_t slew_rate;
	uint16_t input_debounce_time;
	uint16_t glitch_filter_width;
} __attribute__((packed));

struct lstp_i2c_config_wire {
	uint8_t speed;
	uint16_t output_drive_strength;
	uint16_t slew_rate;
	uint16_t input_debounce_time;
	uint16_t glitch_filter_width;
	uint8_t bus_low_timeout;
	uint8_t bus_arbitration_retries;
} __attribute__((packed));

struct lstp_uart_config_wire {
	uint32_t speed;
	uint8_t data_bits;
	uint8_t stop_bits;
	uint8_t parity_flow;
	uint16_t output_drive_strength;
	uint16_t slew_rate;
	uint16_t input_debounce_time;
	uint16_t glitch_filter_width;
} __attribute__((packed));

struct lstp_usb_identity {
	char interface_id[LSTP_INTERFACE_ID_MAX];
	uint16_t vid;
	uint16_t pid;
	uint8_t interface_num;
};

struct lstp_channel {
	bool present;
	uint8_t ch_id;
	uint8_t ch_type;
	bool enabled;
	char name[LSTP_CH_NAME_LEN + 1];
	uint8_t *config;
	size_t config_len;
	bool lock_known;
	uint8_t config_mode;
};

struct lstp_config {
	unsigned int schema_version;
	struct lstp_channel channels[LSTP_MAX_CHANNELS];
};

struct lstp_usb_ctx {
	libusb_context *libctx;
	libusb_device_handle *handle;
	int interface_num;
	bool interface_claimed;
	bool kernel_driver_detached;
	uint8_t ep_out;
	uint8_t ep_in;
	size_t bulk_rx_size;
	uint16_t vid;
	uint16_t pid;
	char interface_id[LSTP_INTERFACE_ID_MAX];
};

enum lstp_bound_driver {
	LSTP_DRV_NONE = 0,
	LSTP_DRV_MAIN,
	LSTP_DRV_BLOCKING,
};

/* YAML parse state (yaml_config.c) */
enum yparse_section {
	YPARSE_ROOT,
	YPARSE_CHANNELS,
	YPARSE_CHANNEL,
	YPARSE_CONFIG,
	YPARSE_GPIO_PINS,
	YPARSE_GPIO_PIN,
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
#define YPARSE_GPIO_PIN_FIELD_LED_SUPPORT (1u << 10)
#define YPARSE_GPIO_PIN_FIELDS_ALL 0x07ffu

struct yparse_ctx {
	struct lstp_config *cfg;
	enum yparse_section section;
	char pending_key[64];
	unsigned int cur_ch;
	unsigned int cur_pin;
	bool expect_key;
	struct lstp_gpio_pin_wire gpio_pin;
	struct lstp_gpio_pin_wire *gpio_pins;
	unsigned int gpio_ngpio;
	unsigned int gpio_pins_cap;
	bool gpio_have_ngpio;
	uint8_t mgmt_version;
	uint8_t mgmt_num_channels;
	bool mgmt_have_version;
	bool mgmt_have_num_channels;
	struct lstp_spi_config_wire spi;
	bool spi_have_num_devices;
	bool spi_have_clock_speed_hz;
	bool spi_have_output_drive;
	bool spi_have_slew_rate;
	bool spi_have_input_debounce;
	bool spi_have_glitch_filter;
	struct lstp_i2c_config_wire i2c;
	bool i2c_have_speed;
	bool i2c_have_output_drive;
	bool i2c_have_slew_rate;
	bool i2c_have_input_debounce;
	bool i2c_have_glitch_filter;
	bool i2c_have_bus_low_timeout;
	bool i2c_have_bus_arbitration_retries;
	struct lstp_uart_config_wire uart;
	bool uart_have_baud_rate;
	bool uart_have_data_bits;
	bool uart_have_stop_bits;
	bool uart_have_parity;
	bool uart_have_flow;
	bool uart_have_output_drive;
	bool uart_have_slew_rate;
	bool uart_have_input_debounce;
	bool uart_have_glitch_filter;
	bool have_schema_version;
	bool have_channels;
	bool ch_have_type;
	bool ch_have_enabled;
	bool ch_have_name;
	bool ch_have_lock_state;
	bool ch_have_config;
	bool gpio_have_pins_map;
	uint8_t gpio_pins_seen[(LSTP_GPIO_MAX_NGPIO_BLOCK + 7) / 8];
	uint16_t gpio_pin_fields;
};

int lstp_discover(const char *usb_path, struct lstp_usb_identity *out);
enum lstp_bound_driver lstp_get_bound_driver(const char *interface_id);
int lstp_prepare_for_userspace(const char *interface_id, bool *had_main_driver);
int lstp_main_driver_unbind(const char *interface_id);
int lstp_main_driver_bind(const char *interface_id);

struct lstp_usb_ctx *lstp_usb_open(const struct lstp_usb_identity *id);
void lstp_usb_close(struct lstp_usb_ctx *ctx);

size_t lstp_usb_read_chunk_max(const struct lstp_usb_ctx *ctx);
size_t lstp_usb_write_chunk_max(const struct lstp_usb_ctx *ctx);
bool lstp_usb_error_retriable(int err);

int lstp_usb_read_config(struct lstp_usb_ctx *ctx, uint8_t ch_id, uint16_t offset,
			 uint16_t read_len, uint8_t **payload, size_t *payload_len,
			 uint8_t *lstp_status_out);
int lstp_usb_write_config(struct lstp_usb_ctx *ctx, uint8_t ch_id, uint16_t offset, uint8_t ch_type,
			  uint8_t ch_flags, const char *name, const uint8_t *config_chunk,
			  uint16_t chunk_len, uint8_t *lstp_status_out);
int lstp_usb_read_config_mode(struct lstp_usb_ctx *ctx, uint8_t *mode, uint8_t *lstp_status_out,
			      bool *supported_out);
int lstp_usb_write_config_mode(struct lstp_usb_ctx *ctx, uint8_t mode,
			       struct lstp_config_error *err);

int lstp_usb_read_all_channels(struct lstp_usb_ctx *ctx, struct lstp_config *cfg,
			       struct lstp_config_error *err);
int lstp_usb_write_all_channels(struct lstp_usb_ctx *ctx, struct lstp_config *cfg,
				struct lstp_config_error *err);

size_t lstp_config_read_current_size(uint8_t ch_type, const uint8_t *cfg, size_t cfg_len);
bool lstp_config_read_size_allowed(uint8_t ch_type, const uint8_t *cfg, size_t cfg_len);
int lstp_config_normalize_read_channel(struct lstp_channel *channel);

int lstp_config_write_yaml(const struct lstp_config *cfg, const char *path);
int lstp_config_read_yaml(struct lstp_config *cfg, const char *path);
void lstp_config_init(struct lstp_config *cfg);
void lstp_config_free(struct lstp_config *cfg);

void lstp_config_error_init(struct lstp_config_error *err);
const char *lstp_status_str(uint8_t status);
const char *lstp_config_op_str(enum lstp_config_op op);
void lstp_config_error_print(const struct lstp_config_error *err, FILE *output);
void lstp_describe_config_offset(uint8_t ch_type, size_t off, char *buf, size_t len);

const char *lstp_channel_type_str(uint8_t wire_type);

void lstp_config_set_debug(bool enable);
void lstp_config_debug(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void lstp_config_dbg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

uint16_t lstp_le16(const uint8_t *p);
uint32_t lstp_le32(const uint8_t *p);
void lstp_put_le16(uint8_t *p, uint16_t v);
void lstp_put_le32(uint8_t *p, uint32_t v);
void lstp_copy_name(char *dst, size_t dst_len, const char *src, size_t src_len);

void lstp_restore_file_to_invoker(int fd, const char *path);

int lstp_status_to_errno(uint8_t status);
int lstp_libusb_err(int err);

const char *lstp_gpio_direction_str(uint8_t v);
const char *lstp_gpio_level_str(uint8_t v);
const char *lstp_gpio_drive_str(uint8_t v);
const char *lstp_gpio_bias_str(uint8_t v);
const char *lstp_gpio_led_support_str(uint8_t v);
const char *lstp_uart_parity_str(uint8_t v);
const char *lstp_uart_flow_str(uint8_t v);
const char *lstp_i2c_speed_str(uint8_t v);

int lstp_parse_bool(const char *v, bool *out);
int lstp_parse_channel_type(const char *s, uint8_t *out);
bool lstp_channel_type_is_reserved(uint8_t wire_type);
int lstp_parse_gpio_direction(const char *s, uint8_t *out);
int lstp_parse_gpio_level(const char *s, uint8_t *out);
int lstp_parse_gpio_drive(const char *s, uint8_t *out);
int lstp_parse_gpio_bias(const char *s, uint8_t *out);
int lstp_parse_gpio_led_support(const char *s, uint8_t *out);
uint8_t lstp_parse_i2c_speed(const char *s);
int lstp_parse_uart_parity_nibble(const char *s, uint8_t *out);
int lstp_parse_uart_flow_nibble(const char *s, uint8_t *out);
int lstp_parse_config_mode(const char *s, uint8_t *out);
const char *lstp_config_mode_str(uint8_t mode);
bool lstp_config_mode_valid(uint8_t mode);

int lstp_validate_spi_config(uint8_t num_devices, uint32_t clock_hz);
int lstp_validate_uart_config(const struct lstp_uart_config_wire *cfg);
int lstp_validate_gpio_pin_config(const struct lstp_gpio_pin_config_wire *cfg);
bool lstp_gpio_pin_name_valid(const char *name, size_t len);

unsigned int lstp_config_compare_written(const struct lstp_config *expected,
					 const struct lstp_config *actual, FILE *output,
					 bool suppress_log);
bool lstp_config_check_lock_state(const struct lstp_config *expected,
				  const struct lstp_config *actual);

#endif /* LSTP_CONFIG_H */
