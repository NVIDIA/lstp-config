/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "obmf_config.h"

#include <errno.h>
#include <libusb-1.0/libusb.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Map OBMF status byte to POSIX errno. All config traffic is MMIO Short Read/Write on
 * Channel 0
 */

int obmf_status_to_errno(uint8_t status)
{
	switch (status) {
	case OBMF_STATUS_SUCCESS:
		return 0;
	case OBMF_STATUS_INVALID:
		return -EINVAL;
	case OBMF_STATUS_TIMEOUT:
		return -ETIMEDOUT;
	case OBMF_STATUS_BUSY:
		return -EBUSY;
	case OBMF_STATUS_PERMANENT_ERROR:
		return -EIO;
	case OBMF_STATUS_UNKNOWN_CHANNEL:
		return -ENXIO;
	case OBMF_STATUS_SIZE_UNSUPPORTED:
		return -EFBIG;
	case OBMF_STATUS_MMIO_ADDR_RANGE:
		return -EFAULT;
	case OBMF_STATUS_MMIO_ACCESS_DENIED:
		return -EACCES;
	default:
		return -EIO;
	}
}

/* Static diagnostic name for OBMF status byte. */

const char *obmf_status_str(uint8_t status)
{
	switch (status) {
	case OBMF_STATUS_SUCCESS:
		return "OBMF_SUCCESS";
	case OBMF_STATUS_INVALID:
		return "OBMF_INVALID";
	case OBMF_STATUS_TIMEOUT:
		return "OBMF_TIMEOUT";
	case OBMF_STATUS_BUSY:
		return "OBMF_BUSY";
	case OBMF_STATUS_PERMANENT_ERROR:
		return "OBMF_PERMANENT_ERROR";
	case OBMF_STATUS_UNKNOWN_CHANNEL:
		return "OBMF_UNKNOWN_CHANNEL";
	case OBMF_STATUS_SIZE_UNSUPPORTED:
		return "OBMF_SIZE_UNSUPPORTED";
	case OBMF_STATUS_MMIO_ADDR_RANGE:
		return "OBMF_MMIO_ADDR_RANGE";
	case OBMF_STATUS_MMIO_ACCESS_DENIED:
		return "OBMF_MMIO_ACCESS_DENIED";
	default:
		if (status == OBMF_STATUS_NONE)
			return "OBMF_STATUS_NONE";
		return "OBMF_UNKNOWN";
	}
}

/* Static name for obmf_config_op enum. */

const char *obmf_config_op_str(enum obmf_config_op op)
{
	switch (op) {
	case OBMF_CFG_OP_READ_DEVICE_INFO:
		return "READ_DEVICE_INFO";
	case OBMF_CFG_OP_READ_CHANNEL_HDR:
		return "READ_CHANNEL_HDR";
	case OBMF_CFG_OP_READ_CONFIG:
		return "READ_CONFIG";
	case OBMF_CFG_OP_WRITE_CONFIG:
		return "WRITE_CONFIG";
	case OBMF_CFG_OP_WRITE_CHANNEL_CONTROL:
		return "WRITE_CHANNEL_CONTROL";
	case OBMF_CFG_OP_APPLY_CHANNEL:
		return "APPLY_CHANNEL";
	case OBMF_CFG_OP_READ_CONFIG_STATUS:
		return "READ_CONFIG_STATUS";
	case OBMF_CFG_OP_SELECT_LOCK:
		return "SELECT_LOCK";
	case OBMF_CFG_OP_COMMIT_LOCK:
		return "COMMIT_LOCK";
	case OBMF_CFG_OP_VALIDATE_CH0:
		return "VALIDATE_CH0";
	case OBMF_CFG_OP_WRITE_VENDOR:
		return "WRITE_VENDOR";
	case OBMF_CFG_OP_READ_VENDOR:
		return "READ_VENDOR";
	default:
		return "UNKNOWN";
	}
}

/* Map libusb error to negative errno. */

int obmf_libusb_err(int err)
{
	switch (err) {
	case LIBUSB_ERROR_TIMEOUT:
		return -ETIMEDOUT;
	case LIBUSB_ERROR_BUSY:
		return -EBUSY;
	case LIBUSB_ERROR_NO_DEVICE:
		return -ENODEV;
	case LIBUSB_ERROR_ACCESS:
		return -EACCES;
	case LIBUSB_ERROR_NOT_FOUND:
		return -ENOENT;
	default:
		return -EIO;
	}
}

/* Map wire channel type to YAML type string. */

const char *obmf_channel_type_str(uint8_t t)
{
	static _Thread_local char raw[4][5];
	static _Thread_local unsigned int raw_idx;
	char *buf;

	switch (t) {
	case OBMF_CH_TYPE_CONFIG:
		return "configuration";
	case OBMF_CH_TYPE_MMIO:
		return "mmio";
	case OBMF_CH_TYPE_GPIO:
		return "gpio";
	case OBMF_CH_TYPE_SERIAL:
		return "serial";
	case OBMF_CH_TYPE_I2C_CONTROLLER:
		return "i2c_controller";
	case OBMF_CH_TYPE_I2C_TARGET:
		return "i2c_target";
	case OBMF_CH_TYPE_I3C_CONTROLLER:
		return "i3c_controller";
	case OBMF_CH_TYPE_IPMI:
		return "ipmi";
	case OBMF_CH_TYPE_SPI_CONTROLLER:
		return "spi_controller";
	case OBMF_CH_TYPE_IO:
		return "io";
	case OBMF_CH_TYPE_MEMORY_DEVICE:
		return "memory_device";
	case OBMF_CH_TYPE_TPM:
		return "tpm";
	case OBMF_CH_TYPE_RTC:
		return "rtc";
	default:
		buf = raw[raw_idx++ % (sizeof(raw) / sizeof(raw[0]))];
		snprintf(buf, sizeof(raw[0]), "0x%02x", t);
		return buf;
	}
}

/* Map GPIO direction wire value to YAML token. */

const char *obmf_gpio_direction_str(uint8_t v)
{
	switch (v) {
	case OBMF_GPIO_DIR_INPUT:
		return "input";
	case OBMF_GPIO_DIR_DISABLED:
		return "disabled";
	default:
		return "output";
	}
}

/* Map GPIO level wire value to low/high/hi_z. */

const char *obmf_gpio_level_str(uint8_t v)
{
	switch (v) {
	case OBMF_GPIO_OUT_LOW:
		return "low";
	case OBMF_GPIO_OUT_HIGH:
		return "high";
	case OBMF_GPIO_OUT_HIZ:
		return "hi_z";
	default:
		return "unknown";
	}
}

/* Map GPIO drive wire value to YAML token. */

const char *obmf_gpio_drive_str(uint8_t v)
{
	switch (v) {
	case OBMF_GPIO_DRIVE_OPEN_DRAIN:
		return "open_drain";
	case OBMF_GPIO_DRIVE_OPEN_SOURCE:
		return "open_source";
	default:
		return "push_pull";
	}
}

/* Map GPIO bias wire value to YAML token. */

const char *obmf_gpio_bias_str(uint8_t v)
{
	switch (v) {
	case OBMF_GPIO_BIAS_PULL_UP:
		return "pull_up";
	case OBMF_GPIO_BIAS_PULL_DOWN:
		return "pull_down";
	default:
		return "none";
	}
}

/* Map Serial parity nibble to YAML token. */

const char *obmf_serial_parity_str(uint8_t v)
{
	switch (v & OBMF_SERIAL_PARITY_MASK) {
	case OBMF_PARITY_ODD:
		return "odd";
	case OBMF_PARITY_EVEN:
		return "even";
	case OBMF_PARITY_MARK:
		return "mark";
	case OBMF_PARITY_SPACE:
		return "space";
	default:
		return "none";
	}
}

/* Map Serial flow nibble to YAML token. */

const char *obmf_serial_flow_str(uint8_t v)
{
	switch ((v & OBMF_SERIAL_FLOW_MASK) >> OBMF_SERIAL_FLOW_SHIFT) {
	case OBMF_FLOW_XON_XOFF:
		return "xon_xoff";
	case OBMF_FLOW_RTS_CTS:
		return "rts_cts";
	case OBMF_FLOW_DSR_DTR:
		return "dtr_dsr";
	default:
		return "none";
	}
}

/* Parse YAML bool; returns -EINVAL if unrecognized. */

int obmf_parse_bool(const char *v, bool *out)
{
	if (!strcmp(v, "true") || !strcmp(v, "yes") || !strcmp(v, "1")) {
		*out = true;
		return 0;
	}
	if (!strcmp(v, "false") || !strcmp(v, "no") || !strcmp(v, "0")) {
		*out = false;
		return 0;
	}
	return -EINVAL;
}

/* Parse YAML channel type or 0xNN hex into wire byte. */

int obmf_parse_channel_type(const char *s, uint8_t *out)
{
	unsigned long v;

	if (!s || !out)
		return -EINVAL;
	if (!strcmp(s, "gpio")) {
		*out = OBMF_CH_TYPE_GPIO;
		return 0;
	}
	if (!strcmp(s, "serial")) {
		*out = OBMF_CH_TYPE_SERIAL;
		return 0;
	}
	if (!strcmp(s, "i2c_controller")) {
		*out = OBMF_CH_TYPE_I2C_CONTROLLER;
		return 0;
	}
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		char *end;

		errno = 0;
		v = strtoul(s + 2, &end, 16);
		if (end == s + 2 || errno || *end != '\0' || v > 0xff)
			return -EINVAL;
		*out = (uint8_t)v;
		return 0;
	}
	return -EINVAL;
}

/* True for reserved channel types 0x0D-0xF7 (not OEM). */

bool obmf_channel_type_is_reserved(uint8_t wire_type)
{
	return wire_type >= OBMF_CH_TYPE_RESERVED_MIN && wire_type <= OBMF_CH_TYPE_RESERVED_MAX;
}

/* True for the channel types this tool reads and writes. */

bool obmf_channel_type_supported(uint8_t wire_type)
{
	return wire_type == OBMF_CH_TYPE_GPIO || wire_type == OBMF_CH_TYPE_SERIAL ||
	       wire_type == OBMF_CH_TYPE_I2C_CONTROLLER;
}

/* Parse GPIO direction YAML token. */

int obmf_parse_gpio_direction(const char *s, uint8_t *out)
{
	if (!strcmp(s, "input")) {
		*out = OBMF_GPIO_DIR_INPUT;
		return 0;
	}
	if (!strcmp(s, "output")) {
		*out = OBMF_GPIO_DIR_OUTPUT;
		return 0;
	}
	if (!strcmp(s, "disabled")) {
		*out = OBMF_GPIO_DIR_DISABLED;
		return 0;
	}
	return -EINVAL;
}

/* Parse GPIO level YAML token. */

int obmf_parse_gpio_level(const char *s, uint8_t *out)
{
	if (!strcmp(s, "low")) {
		*out = OBMF_GPIO_OUT_LOW;
		return 0;
	}
	if (!strcmp(s, "high")) {
		*out = OBMF_GPIO_OUT_HIGH;
		return 0;
	}
	if (!strcmp(s, "hi_z")) {
		*out = OBMF_GPIO_OUT_HIZ;
		return 0;
	}
	return -EINVAL;
}

/* Parse GPIO drive YAML token. */

int obmf_parse_gpio_drive(const char *s, uint8_t *out)
{
	if (!strcmp(s, "push_pull")) {
		*out = OBMF_GPIO_DRIVE_PUSH_PULL;
		return 0;
	}
	if (!strcmp(s, "open_drain")) {
		*out = OBMF_GPIO_DRIVE_OPEN_DRAIN;
		return 0;
	}
	if (!strcmp(s, "open_source")) {
		*out = OBMF_GPIO_DRIVE_OPEN_SOURCE;
		return 0;
	}
	return -EINVAL;
}

/* Parse GPIO bias YAML token. */

int obmf_parse_gpio_bias(const char *s, uint8_t *out)
{
	if (!strcmp(s, "none")) {
		*out = OBMF_GPIO_BIAS_NONE;
		return 0;
	}
	if (!strcmp(s, "pull_up")) {
		*out = OBMF_GPIO_BIAS_PULL_UP;
		return 0;
	}
	if (!strcmp(s, "pull_down")) {
		*out = OBMF_GPIO_BIAS_PULL_DOWN;
		return 0;
	}
	return -EINVAL;
}

/* Parse I2C speed token; returns 0xff if invalid. */

uint8_t obmf_parse_i2c_speed(const char *s)
{
	if (!strcmp(s, "100k"))
		return OBMF_I2C_SPEED_100K;
	if (!strcmp(s, "400k"))
		return OBMF_I2C_SPEED_400K;
	if (!strcmp(s, "1m"))
		return OBMF_I2C_SPEED_1M;
	if (!strcmp(s, "3p4m"))
		return OBMF_I2C_SPEED_3P4M;
	return 0xff;
}

/* Value of one hex digit, or -1. */

static int hex_digit(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* One half of a USB ID: 0x prefix plus 1-4 hex digits. Advances *s past it. */

static int usb_id_part(const char **s, uint16_t *out)
{
	unsigned int value = 0;
	unsigned int digits = 0;
	int digit;

	if ((*s)[0] != '0' || ((*s)[1] != 'x' && (*s)[1] != 'X'))
		return -EINVAL;
	*s += 2;
	while ((digit = hex_digit(**s)) >= 0) {
		if (++digits > 4)
			return -EINVAL;
		value = (value << 4) | (unsigned int)digit;
		(*s)++;
	}
	if (!digits)
		return -EINVAL;
	*out = (uint16_t)value;
	return 0;
}

/* Parse a USB ID "0xVID:0xPID". */

int obmf_parse_usb_id(const char *s, struct obmf_usb_id *out)
{
	struct obmf_usb_id id;

	if (!s || !out)
		return -EINVAL;
	if (usb_id_part(&s, &id.vid) || *s != ':')
		return -EINVAL;
	s++;
	if (usb_id_part(&s, &id.pid) || *s != '\0')
		return -EINVAL;
	*out = id;
	return 0;
}

/*
 * Parse hex bytes: pairs of hex digits, optionally separated by spaces or line breaks ("DE AD BE
 * EF" or "DEADBEEF"). Returns -EINVAL for a bad or empty string and -ERANGE when it holds more than
 * max_len bytes.
 */

int obmf_parse_hex_bytes(const char *s, uint8_t *out, size_t max_len, size_t *out_len)
{
	size_t len = 0;
	int high;
	int low;

	if (!s || !out || !out_len)
		return -EINVAL;
	while (*s) {
		if (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') {
			s++;
			continue;
		}
		high = hex_digit(s[0]);
		low = high < 0 ? -1 : hex_digit(s[1]);
		if (high < 0 || low < 0)
			return -EINVAL;
		if (len == max_len)
			return -ERANGE;
		out[len++] = (uint8_t)((high << 4) | low);
		s += 2;
	}
	if (!len)
		return -EINVAL;
	*out_len = len;
	return 0;
}

/* Parse Serial parity into low nibble. */

int obmf_parse_serial_parity_nibble(const char *s, uint8_t *out)
{
	if (!strcmp(s, "none")) {
		*out = OBMF_PARITY_NONE;
		return 0;
	}
	if (!strcmp(s, "odd")) {
		*out = OBMF_PARITY_ODD;
		return 0;
	}
	if (!strcmp(s, "even")) {
		*out = OBMF_PARITY_EVEN;
		return 0;
	}
	if (!strcmp(s, "mark")) {
		*out = OBMF_PARITY_MARK;
		return 0;
	}
	if (!strcmp(s, "space")) {
		*out = OBMF_PARITY_SPACE;
		return 0;
	}
	return -EINVAL;
}

/* Parse Serial flow control into high nibble. */

int obmf_parse_serial_flow_nibble(const char *s, uint8_t *out)
{
	if (!strcmp(s, "none")) {
		*out = OBMF_FLOW_NONE << OBMF_SERIAL_FLOW_SHIFT;
		return 0;
	}
	if (!strcmp(s, "xon_xoff")) {
		*out = OBMF_FLOW_XON_XOFF << OBMF_SERIAL_FLOW_SHIFT;
		return 0;
	}
	if (!strcmp(s, "rts_cts")) {
		*out = OBMF_FLOW_RTS_CTS << OBMF_SERIAL_FLOW_SHIFT;
		return 0;
	}
	if (!strcmp(s, "dtr_dsr")) {
		*out = OBMF_FLOW_DSR_DTR << OBMF_SERIAL_FLOW_SHIFT;
		return 0;
	}
	return -EINVAL;
}

/* Map I2C speed wire index to YAML token. */

const char *obmf_i2c_speed_str(uint8_t v)
{
	static const char *spd[] = { "100k", "400k", "1m", "3p4m" };

	if (v >= sizeof(spd) / sizeof(spd[0]))
		return "unknown";
	return spd[v];
}

/* Map DEVICE_ROLE wire value to YAML token. */

const char *obmf_role_str(uint8_t v)
{
	switch (v) {
	case OBMF_ROLE_PRODUCER:
		return "producer";
	case OBMF_ROLE_CONSUMER:
		return "consumer";
	case OBMF_ROLE_SYMMETRIC:
		return "symmetric";
	default:
		return "unknown";
	}
}

/* Parse DEVICE_ROLE YAML token. */

int obmf_parse_role(const char *s, uint8_t *out)
{
	if (!strcmp(s, "producer")) {
		*out = OBMF_ROLE_PRODUCER;
		return 0;
	}
	if (!strcmp(s, "consumer")) {
		*out = OBMF_ROLE_CONSUMER;
		return 0;
	}
	if (!strcmp(s, "symmetric")) {
		*out = OBMF_ROLE_SYMMETRIC;
		return 0;
	}
	return -EINVAL;
}

/* Map CHANNEL_STATUS[HEALTH_STATUS] to a diagnostic token. */

const char *obmf_health_str(uint8_t v)
{
	switch (v & OBMF_CHSTAT_HEALTH_MASK) {
	case OBMF_HEALTH_UNKNOWN:
		return "unknown";
	case OBMF_HEALTH_OK:
		return "ok";
	case OBMF_HEALTH_DISABLED:
		return "disabled";
	case OBMF_HEALTH_NOT_READY:
		return "not_ready";
	case OBMF_HEALTH_ERROR:
		return "error";
	default:
		return "reserved";
	}
}

/* True when GPIO pin name is non-empty after copy onto wire. */

bool obmf_gpio_pin_name_valid(const char *name, size_t len)
{
	if (!name || !len)
		return false;
	return name[0] != '\0';
}

/* Validate Serial wire blob before writing CONFIGURATION_DATA. */

int obmf_validate_serial_config(const struct obmf_serial_config_wire *cfg)
{
	uint32_t speed;

	if (!cfg)
		return -EINVAL;

	speed = obmf_le32(cfg->speed_hz);
	if (speed == 0)
		return -EINVAL;
	if (cfg->data_bits < OBMF_SERIAL_DATA_BITS_MIN ||
	    cfg->data_bits > OBMF_SERIAL_DATA_BITS_MAX)
		return -EINVAL;
	if (cfg->stop_bits < OBMF_SERIAL_STOP_BITS_MIN ||
	    cfg->stop_bits > OBMF_SERIAL_STOP_BITS_MAX)
		return -EINVAL;
	if ((cfg->line_control & OBMF_SERIAL_PARITY_MASK) > OBMF_PARITY_SPACE)
		return -EINVAL;
	if (((cfg->line_control & OBMF_SERIAL_FLOW_MASK) >> OBMF_SERIAL_FLOW_SHIFT) >
	    OBMF_FLOW_DSR_DTR)
		return -EINVAL;
	return 0;
}

/* Validate I2C wire blob before writing CONFIGURATION_DATA. options is read-only, not checked. */

int obmf_validate_i2c_config(const struct obmf_i2c_config_wire *cfg)
{
	if (!cfg)
		return -EINVAL;
	if (cfg->speed > OBMF_I2C_SPEED_3P4M)
		return -EINVAL;
	return 0;
}

/*
 * Validate one GPIO entry before writing CONFIGURATION_DATA. The name is checked separately
 * with obmf_gpio_pin_name_valid(); GPIO_INDEX uniqueness is checked across entries by the caller.
 */

int obmf_validate_gpio_entry(const struct obmf_gpio_entry_wire *cfg)
{
	if (!cfg)
		return -EINVAL;
	if (obmf_le16(cfg->index) & ~OBMF_GPIO_INDEX_MASK)
		return -EINVAL;
	if (cfg->direction > OBMF_GPIO_DIR_DISABLED)
		return -EINVAL;
	if (cfg->default_output > OBMF_GPIO_OUT_HIZ)
		return -EINVAL;
	if (cfg->output_drive > OBMF_GPIO_DRIVE_OPEN_SOURCE)
		return -EINVAL;
	if (cfg->output_persist_state > 0x01)
		return -EINVAL;
	if (cfg->bias_pull_config > OBMF_GPIO_BIAS_PULL_DOWN)
		return -EINVAL;
	if (cfg->reserved0 != 0 || cfg->reserved1[0] != 0 || cfg->reserved1[1] != 0)
		return -EINVAL;
	return 0;
}

/* Validate the vendor_config block: 1..OBMF_VENDOR_MAX_BYTES bytes. A block that is not present is
 * valid. */

int obmf_validate_vendor_config(const struct obmf_vendor_config *vendor)
{
	if (!vendor)
		return -EINVAL;
	if (!vendor->present)
		return 0;
	if (!vendor->len || vendor->len > OBMF_VENDOR_MAX_BYTES)
		return -EINVAL;
	return 0;
}

/* True when vid:pid equals the usb_id of the vendor_config block. */

bool obmf_vendor_config_matches(const struct obmf_vendor_config *vendor, uint16_t vid, uint16_t pid)
{
	return vendor && vendor->usb_id.vid == vid && vendor->usb_id.pid == pid;
}

/*
 * Offset to field name. The per-type layouts are described by small tables, where LSTP
 * repeats an if-chain per type. Offsets are relative to the channel configuration space
 * (so the common header is covered), or to Channel 0 when ch_type is OBMF_CH_TYPE_CONFIG.
 */

struct field_desc {
	const char *name;
	size_t off;
	size_t size;
};

#define FIELD(label, type, member) { label, offsetof(type, member), sizeof(((type *)0)->member) }
#define FIELDS(tbl) tbl, (sizeof(tbl) / sizeof((tbl)[0]))

static const struct field_desc ch0_fields[] = {
	FIELD("version_minor", struct obmf_ch0_regs_wire, version_minor_bcd),
	FIELD("version_major", struct obmf_ch0_regs_wire, version_major_bcd),
	FIELD("vendor_id", struct obmf_ch0_regs_wire, vendor_id),
	FIELD("device_id", struct obmf_ch0_regs_wire, device_id),
	FIELD("device_name", struct obmf_ch0_regs_wire, device_name),
	FIELD("num_channels", struct obmf_ch0_regs_wire, num_channels),
	FIELD("reserved", struct obmf_ch0_regs_wire, reserved),
	FIELD("config_status", struct obmf_ch0_regs_wire, config_status),
	FIELD("config_control", struct obmf_ch0_regs_wire, config_control),
	FIELD("vendor_cfg_offset", struct obmf_ch0_regs_wire, vendor_cfg_offset),
};

static const struct field_desc chcfg_hdr_fields[] = {
	FIELD("channel_type", struct obmf_chcfg_hdr_wire, type),
	FIELD("channel_number", struct obmf_chcfg_hdr_wire, number),
	FIELD("channel_name", struct obmf_chcfg_hdr_wire, name),
	FIELD("device_role", struct obmf_chcfg_hdr_wire, device_role),
	FIELD("reserved0", struct obmf_chcfg_hdr_wire, reserved0),
	FIELD("channel_status", struct obmf_chcfg_hdr_wire, status),
	FIELD("channel_control", struct obmf_chcfg_hdr_wire, control),
	FIELD("channel_specific_status", struct obmf_chcfg_hdr_wire, specific_status),
	FIELD("channel_specific_control", struct obmf_chcfg_hdr_wire, specific_control),
	FIELD("max_request_payload_size", struct obmf_chcfg_hdr_wire, max_req_payload),
	FIELD("max_response_payload_size", struct obmf_chcfg_hdr_wire, max_resp_payload),
	FIELD("reserved1", struct obmf_chcfg_hdr_wire, reserved1),
	FIELD("config_size", struct obmf_chcfg_hdr_wire, config_size),
};

static const struct field_desc gpio_hdr_fields[] = {
	FIELD("gpio_count", struct obmf_gpio_config_hdr_wire, count),
};

static const struct field_desc gpio_entry_fields[] = {
	FIELD("gpio_index", struct obmf_gpio_entry_wire, index),
	FIELD("name", struct obmf_gpio_entry_wire, name),
	FIELD("direction", struct obmf_gpio_entry_wire, direction),
	FIELD("default_output", struct obmf_gpio_entry_wire, default_output),
	FIELD("output_drive", struct obmf_gpio_entry_wire, output_drive),
	FIELD("output_persist_state", struct obmf_gpio_entry_wire, output_persist_state),
	FIELD("bias", struct obmf_gpio_entry_wire, bias_pull_config),
	FIELD("reserved0", struct obmf_gpio_entry_wire, reserved0),
	FIELD("bias_pull_strength", struct obmf_gpio_entry_wire, bias_pull_strength),
	FIELD("output_drive_strength_ma", struct obmf_gpio_entry_wire, output_drive_strength),
	FIELD("slew_rate", struct obmf_gpio_entry_wire, slew_rate),
	FIELD("input_debounce_us", struct obmf_gpio_entry_wire, input_debounce_time),
	FIELD("reserved1", struct obmf_gpio_entry_wire, reserved1),
};

static const struct field_desc serial_fields[] = {
	FIELD("baud_rate", struct obmf_serial_config_wire, speed_hz),
	FIELD("data_bits", struct obmf_serial_config_wire, data_bits),
	FIELD("stop_bits", struct obmf_serial_config_wire, stop_bits),
	FIELD("parity/flow_control", struct obmf_serial_config_wire, line_control),
};

static const struct field_desc i2c_fields[] = {
	FIELD("speed", struct obmf_i2c_config_wire, speed),
	FIELD("options", struct obmf_i2c_config_wire, options),
	FIELD("glitch_filter_width_ns", struct obmf_i2c_config_wire, glitch_filter_width_ns),
	FIELD("scl_low_timeout_ms", struct obmf_i2c_config_wire, scl_low_timeout_ms),
	FIELD("sda_low_timeout_ms", struct obmf_i2c_config_wire, sda_low_timeout_ms),
	FIELD("arbitration_retries", struct obmf_i2c_config_wire, arbitration_retries),

};

static bool offset_in_field(size_t off, size_t field_off, size_t field_size)
{
	return off >= field_off && off < field_off + field_size;
}

/* Describe off using tbl; prefix is prepended (e.g. "pin 3 "). Returns false if no field matches.
 */

static bool describe_in_table(char *buf, size_t len, const char *prefix,
			      const struct field_desc *tbl, size_t n, size_t off)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (!offset_in_field(off, tbl[i].off, tbl[i].size))
			continue;
		if (tbl[i].size == 1)
			snprintf(buf, len, "%s%s", prefix, tbl[i].name);
		else
			snprintf(buf, len, "%s%s byte %zu", prefix, tbl[i].name, off - tbl[i].off);
		return true;
	}
	return false;
}

static void describe_ch0_offset(size_t off, char *buf, size_t len)
{
	size_t rel;

	if (describe_in_table(buf, len, "", FIELDS(ch0_fields), off))
		return;
	if (off >= sizeof(struct obmf_ch0_regs_wire)) {
		rel = off - sizeof(struct obmf_ch0_regs_wire);
		snprintf(buf, len, "channel_offset[%zu] byte %zu", rel / 4 + 1, rel % 4);
		return;
	}
	snprintf(buf, len, "channel 0 byte %zu", off);
}

static void describe_gpio_offset(size_t off, char *buf, size_t len)
{
	size_t entry_base;
	size_t entry_off;
	unsigned int pin;
	char prefix[24];

	if (describe_in_table(buf, len, "", FIELDS(gpio_hdr_fields), off))
		return;

	entry_base = off - sizeof(struct obmf_gpio_config_hdr_wire);
	pin = (unsigned int)(entry_base / sizeof(struct obmf_gpio_entry_wire));
	entry_off = entry_base % sizeof(struct obmf_gpio_entry_wire);

	snprintf(prefix, sizeof(prefix), "pin %u ", pin);
	if (!describe_in_table(buf, len, prefix, FIELDS(gpio_entry_fields), entry_off))
		snprintf(buf, len, "pin %u byte %zu", pin, entry_off);
}

void obmf_describe_config_offset(uint8_t ch_type, size_t off, char *buf, size_t len)
{
	size_t cfg_off;

	if (!buf || !len)
		return;

	if (ch_type == OBMF_CH_TYPE_CONFIG) {
		describe_ch0_offset(off, buf, len);
		return;
	}

	if (off < sizeof(struct obmf_chcfg_hdr_wire)) {
		if (!describe_in_table(buf, len, "", FIELDS(chcfg_hdr_fields), off))
			snprintf(buf, len, "channel header byte %zu", off);
		return;
	}

	cfg_off = off - sizeof(struct obmf_chcfg_hdr_wire);
	switch (ch_type) {
	case OBMF_CH_TYPE_GPIO:
		describe_gpio_offset(cfg_off, buf, len);
		break;
	case OBMF_CH_TYPE_SERIAL:
		if (!describe_in_table(buf, len, "", FIELDS(serial_fields), cfg_off))
			snprintf(buf, len, "config byte %zu", cfg_off);
		break;
	case OBMF_CH_TYPE_I2C_CONTROLLER:
		if (!describe_in_table(buf, len, "", FIELDS(i2c_fields), cfg_off))
			snprintf(buf, len, "config byte %zu", cfg_off);
		break;
	default:
		snprintf(buf, len, "config byte %zu", cfg_off);
		break;
	}
}
