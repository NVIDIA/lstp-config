/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "lstp_config.h"

#include <errno.h>
#include <libusb-1.0/libusb.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Map LSTP status byte to POSIX errno. */

int lstp_status_to_errno(uint8_t status)
{
	switch (status) {
	case 0x00:
		return 0;
	case 0x01:
		return -EIO;
	case 0x02:
		return -ETIMEDOUT;
	case 0x03:
		return -EBUSY;
	case 0x04:
		return -ENXIO;
	case 0x05:
		return -EAGAIN;
	case 0x06:
		return -EOPNOTSUPP;
	case 0x07:
		return -EFBIG;
	default:
		return -EIO;
	}
}

/* Static diagnostic name for LSTP status byte. */

const char *lstp_status_str(uint8_t status)
{
	switch (status) {
	case 0x00:
		return "LSTP_SUCCESS";
	case 0x01:
		return "LSTP_ERROR";
	case 0x02:
		return "LSTP_TIMEOUT";
	case 0x03:
		return "LSTP_BUSY";
	case 0x04:
		return "LSTP_NACK";
	case 0x05:
		return "LSTP_ARB_LOST";
	case 0x06:
		return "LSTP_NOT_SUPP";
	case 0x07:
		return "LSTP_TOO_LARGE";
	default:
		if (status == LSTP_STATUS_NONE)
			return "LSTP_STATUS_NONE";
		return "LSTP_UNKNOWN";
	}
}

/* Static name for lstp_config_op enum. */

const char *lstp_config_op_str(enum lstp_config_op op)
{
	switch (op) {
	case LSTP_CFG_OP_READ_CONFIG:
		return "READ_CONFIG";
	case LSTP_CFG_OP_WRITE_CONFIG:
		return "WRITE_CONFIG";
	case LSTP_CFG_OP_READ_CONFIG_MODE:
		return "READ_CONFIG_MODE";
	case LSTP_CFG_OP_WRITE_CONFIG_MODE:
		return "WRITE_CONFIG_MODE";
	case LSTP_CFG_OP_VALIDATE_CH0:
		return "VALIDATE_CH0";
	default:
		return "UNKNOWN";
	}
}

/* Map libusb error to negative errno. */

int lstp_libusb_err(int err)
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

const char *lstp_channel_type_str(uint8_t t)
{
	static _Thread_local char raw[4][5];
	static _Thread_local unsigned int raw_idx;
	char *buf;

	switch (t) {
	case 0x00:
		return "management";
	case 0x01:
		return "spi";
	case 0x02:
		return "gpio";
	case 0x03:
		return "i2c";
	case 0x04:
		return "uart";
	case 0x05:
		return "ipmi";
	case 0x06:
		return "mmio";
	default:
		buf = raw[raw_idx++ % (sizeof(raw) / sizeof(raw[0]))];
		snprintf(buf, sizeof(raw[0]), "0x%02x", t);
		return buf;
	}
}

/* Map GPIO direction wire value to YAML token. */

const char *lstp_gpio_direction_str(uint8_t v)
{
	return v == 0x01 ? "input" : "output";
}

/* Map GPIO level wire value to low/high. */

const char *lstp_gpio_level_str(uint8_t v)
{
	switch (v) {
	case 0:
		return "low";
	case 1:
		return "high";
	case 2:
		return "z";
	default:
		return "unknown";
	}
}

/* Map GPIO drive wire value to YAML token. */

const char *lstp_gpio_drive_str(uint8_t v)
{
	switch (v) {
	case 0x01:
		return "open_drain";
	case 0x02:
		return "open_source";
	default:
		return "push_pull";
	}
}

/* Map GPIO bias wire value to YAML token. */

const char *lstp_gpio_bias_str(uint8_t v)
{
	switch (v) {
	case 0x01:
		return "pull_up";
	case 0x02:
		return "pull_down";
	default:
		return "none";
	}
}

/* Map GPIO LED support wire value to YAML token. */

const char *lstp_gpio_led_support_str(uint8_t v)
{
	switch (v) {
	case 0x00:
		return "not_led";
	case 0x01:
		return "hold";
	case 0x02:
		return "interpolate";
	default:
		return "unknown";
	}
}

/* Map UART parity nibble to YAML token. */

const char *lstp_uart_parity_str(uint8_t v)
{
	switch (v & 0x0f) {
	case 1:
		return "odd";
	case 2:
		return "even";
	case 3:
		return "mark";
	case 4:
		return "space";
	default:
		return "none";
	}
}

/* Map UART flow nibble to YAML token. */

const char *lstp_uart_flow_str(uint8_t v)
{
	switch ((v >> 4) & 0x0f) {
	case 1:
		return "xon_xoff";
	case 2:
		return "rts_cts";
	case 3:
		return "dtr_dsr";
	default:
		return "none";
	}
}

/* Parse YAML bool; returns -EINVAL if unrecognized. */

int lstp_parse_bool(const char *v, bool *out)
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

int lstp_parse_channel_type(const char *s, uint8_t *out)
{
	unsigned long v;

	if (!s || !out)
		return -EINVAL;
	if (!strcmp(s, "management")) {
		*out = LSTP_CH_TYPE_MGMT;
		return 0;
	}
	if (!strcmp(s, "spi")) {
		*out = LSTP_CH_TYPE_SPI;
		return 0;
	}
	if (!strcmp(s, "gpio")) {
		*out = LSTP_CH_TYPE_GPIO;
		return 0;
	}
	if (!strcmp(s, "i2c")) {
		*out = LSTP_CH_TYPE_I2C;
		return 0;
	}
	if (!strcmp(s, "uart")) {
		*out = LSTP_CH_TYPE_UART;
		return 0;
	}
	if (!strcmp(s, "ipmi")) {
		*out = LSTP_CH_TYPE_IPMI;
		return 0;
	}
	if (!strcmp(s, "mmio")) {
		*out = LSTP_CH_TYPE_MMIO;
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

/* True for reserved channel types 0x07–0x7E (not OEM). */

bool lstp_channel_type_is_reserved(uint8_t wire_type)
{
	return wire_type >= LSTP_CH_TYPE_RESERVED_MIN && wire_type <= LSTP_CH_TYPE_RESERVED_MAX;
}

/* Parse GPIO direction YAML token. */

int lstp_parse_gpio_direction(const char *s, uint8_t *out)
{
	if (!strcmp(s, "input")) {
		*out = 0x01;
		return 0;
	}
	if (!strcmp(s, "output")) {
		*out = 0x00;
		return 0;
	}
	return -EINVAL;
}

/* Parse GPIO level YAML token. */

int lstp_parse_gpio_level(const char *s, uint8_t *out)
{
	if (!strcmp(s, "low")) {
		*out = 0;
		return 0;
	}
	if (!strcmp(s, "high")) {
		*out = 1;
		return 0;
	}
	if (!strcmp(s, "z")) {
		*out = 2;
		return 0;
	}
	return -EINVAL;
}

/* Parse GPIO drive YAML token. */

int lstp_parse_gpio_drive(const char *s, uint8_t *out)
{
	if (!strcmp(s, "push_pull")) {
		*out = 0x00;
		return 0;
	}
	if (!strcmp(s, "open_drain")) {
		*out = 0x01;
		return 0;
	}
	if (!strcmp(s, "open_source")) {
		*out = 0x02;
		return 0;
	}
	return -EINVAL;
}

/* Parse GPIO bias YAML token. */

int lstp_parse_gpio_bias(const char *s, uint8_t *out)
{
	if (!strcmp(s, "none")) {
		*out = 0x00;
		return 0;
	}
	if (!strcmp(s, "pull_up")) {
		*out = 0x01;
		return 0;
	}
	if (!strcmp(s, "pull_down")) {
		*out = 0x02;
		return 0;
	}
	return -EINVAL;
}

/* Parse GPIO LED support YAML token. */

int lstp_parse_gpio_led_support(const char *s, uint8_t *out)
{
	if (!strcmp(s, "not_led")) {
		*out = 0x00;
		return 0;
	}
	if (!strcmp(s, "hold")) {
		*out = 0x01;
		return 0;
	}
	if (!strcmp(s, "interpolate")) {
		*out = 0x02;
		return 0;
	}
	return -EINVAL;
}

/* Parse I2C speed token; returns 0xff if invalid. */

uint8_t lstp_parse_i2c_speed(const char *s)
{
	if (!strcmp(s, "100k"))
		return 0;
	if (!strcmp(s, "400k"))
		return 1;
	if (!strcmp(s, "1m"))
		return 2;
	if (!strcmp(s, "3p4m"))
		return 3;
	return 0xff;
}

/* Parse UART parity into low nibble. */

int lstp_parse_uart_parity_nibble(const char *s, uint8_t *out)
{
	if (!strcmp(s, "none")) {
		*out = 0x00;
		return 0;
	}
	if (!strcmp(s, "odd")) {
		*out = 0x01;
		return 0;
	}
	if (!strcmp(s, "even")) {
		*out = 0x02;
		return 0;
	}
	if (!strcmp(s, "mark")) {
		*out = 0x03;
		return 0;
	}
	if (!strcmp(s, "space")) {
		*out = 0x04;
		return 0;
	}
	return -EINVAL;
}

/* Parse UART flow control into high nibble. */

int lstp_parse_uart_flow_nibble(const char *s, uint8_t *out)
{
	if (!strcmp(s, "none")) {
		*out = 0x00;
		return 0;
	}
	if (!strcmp(s, "xon_xoff")) {
		*out = 0x10;
		return 0;
	}
	if (!strcmp(s, "rts_cts")) {
		*out = 0x20;
		return 0;
	}
	if (!strcmp(s, "dtr_dsr")) {
		*out = 0x30;
		return 0;
	}
	return -EINVAL;
}

/* Map config mode wire value to YAML token. */

const char *lstp_config_mode_str(uint8_t mode)
{
	switch (mode) {
	case LSTP_CONFIG_MODE_NONVOLATILE:
		return "nonvolatile";
	case LSTP_CONFIG_MODE_LOCKED:
		return "locked";
	case LSTP_CONFIG_MODE_VOLATILE:
		return "volatile";
	default:
		return "unknown";
	}
}

bool lstp_config_mode_valid(uint8_t mode)
{
	return mode <= LSTP_CONFIG_MODE_VOLATILE;
}

/*
 * LEGACY YAML LOCK_STATE SUPPORT.
 * Accepts old lock_state: unlocked as nonvolatile.
 * Removal checklist:
 * - Delete the "unlocked" token branch below.
 * - Remove "legacy unlocked" wording from YAML samples and parser errors.
 */

int lstp_parse_config_mode(const char *s, uint8_t *out)
{
	if (!strcmp(s, "nonvolatile") || !strcmp(s, "unlocked")) {
		*out = LSTP_CONFIG_MODE_NONVOLATILE;
		return 0;
	}
	if (!strcmp(s, "locked")) {
		*out = LSTP_CONFIG_MODE_LOCKED;
		return 0;
	}
	if (!strcmp(s, "volatile")) {
		*out = LSTP_CONFIG_MODE_VOLATILE;
		return 0;
	}
	return -EINVAL;
}

/* Map I2C speed wire index to YAML token. */

const char *lstp_i2c_speed_str(uint8_t v)
{
	static const char *spd[] = { "100k", "400k", "1m", "3p4m" };

	if (v >= sizeof(spd) / sizeof(spd[0]))
		return "unknown";
	return spd[v];
}

/* True when GPIO pin name is non-empty after copy onto wire. */

bool lstp_gpio_pin_name_valid(const char *name, size_t len)
{
	size_t i;

	if (!name || !len)
		return false;
	for (i = 0; i < len; i++) {
		if (name[i] != '\0')
			return true;
	}
	return false;
}

/* Validate SPI wire/YAML values before WRITE_CONFIG. */

int lstp_validate_spi_config(uint8_t num_devices, uint32_t clock_hz)
{
	if (num_devices < LSTP_SPI_MIN_NUM_DEVICES || num_devices > LSTP_SPI_MAX_NUM_DEVICES)
		return -EINVAL;
	if (clock_hz == 0)
		return -EINVAL;
	return 0;
}

/* Validate UART wire blob before WRITE_CONFIG. */

int lstp_validate_uart_config(const struct lstp_uart_config_wire *cfg)
{
	uint32_t speed;

	if (!cfg)
		return -EINVAL;

	speed = lstp_le32((const uint8_t *)&cfg->speed);
	if (speed == 0)
		return -EINVAL;
	if (cfg->data_bits < LSTP_UART_DATA_BITS_MIN || cfg->data_bits > LSTP_UART_DATA_BITS_MAX)
		return -EINVAL;
	if (cfg->stop_bits < LSTP_UART_STOP_BITS_MIN || cfg->stop_bits > LSTP_UART_STOP_BITS_MAX)
		return -EINVAL;
	if ((cfg->parity_flow & 0x0f) > 4)
		return -EINVAL;
	if (((cfg->parity_flow >> 4) & 0x0f) > 3)
		return -EINVAL;
	return 0;
}

/* Validate one GPIO pin options block before WRITE_CONFIG. */

int lstp_validate_gpio_pin_config(const struct lstp_gpio_pin_config_wire *cfg)
{
	if (!cfg)
		return -EINVAL;
	if (cfg->direction > 0x01)
		return -EINVAL;
	if (cfg->default_output > 0x02)
		return -EINVAL;
	if (cfg->output_drive_config > 0x02)
		return -EINVAL;
	if (cfg->output_persist_state > 0x01)
		return -EINVAL;
	if (cfg->bias_pull_config > 0x02)
		return -EINVAL;
	if (cfg->led_support > 0x02)
		return -EINVAL;
	if (cfg->reserved_e != 0 || cfg->reserved_f != 0)
		return -EINVAL;
	return 0;
}

static bool offset_in_field(size_t off, size_t field_off, size_t field_size)
{
	return off >= field_off && off < field_off + field_size;
}

static void describe_field_at_offset(char *buf, size_t len, const char *field_name, size_t off,
				     size_t field_off, size_t field_size)
{
	if (!buf || !len || !field_name)
		return;

	if (field_size == 1)
		snprintf(buf, len, "%s", field_name);
	else
		snprintf(buf, len, "%s byte %zu", field_name, off - field_off);
}

static void describe_gpio_pin_field(char *buf, size_t len, unsigned int pin, const char *field_name,
				    size_t pin_off, size_t field_off, size_t field_size)
{
	if (field_size == 1)
		snprintf(buf, len, "pin %u %s", pin, field_name);
	else
		snprintf(buf, len, "pin %u %s byte %zu", pin, field_name, pin_off - field_off);
}

static void describe_gpio_pin_config_offset(size_t pin_off, unsigned int pin, char *buf, size_t len)
{
	if (!buf || !len)
		return;

	if (pin_off == offsetof(struct lstp_gpio_pin_config_wire, direction)) {
		describe_gpio_pin_field(buf, len, pin, "direction", pin_off,
					offsetof(struct lstp_gpio_pin_config_wire, direction), 1);
		return;
	}
	if (pin_off == offsetof(struct lstp_gpio_pin_config_wire, default_output)) {
		describe_gpio_pin_field(buf, len, pin, "default_output", pin_off,
					offsetof(struct lstp_gpio_pin_config_wire, default_output),
					1);
		return;
	}
	if (pin_off == offsetof(struct lstp_gpio_pin_config_wire, output_drive_config)) {
		describe_gpio_pin_field(buf, len, pin, "output_drive", pin_off,
					offsetof(struct lstp_gpio_pin_config_wire,
						 output_drive_config),
					1);
		return;
	}
	if (pin_off == offsetof(struct lstp_gpio_pin_config_wire, output_persist_state)) {
		describe_gpio_pin_field(buf, len, pin, "output_persist_state", pin_off,
					offsetof(struct lstp_gpio_pin_config_wire,
						 output_persist_state),
					1);
		return;
	}
	if (pin_off == offsetof(struct lstp_gpio_pin_config_wire, bias_pull_config)) {
		describe_gpio_pin_field(buf, len, pin, "bias", pin_off,
					offsetof(struct lstp_gpio_pin_config_wire,
						 bias_pull_config),
					1);
		return;
	}
	if (offset_in_field(pin_off, offsetof(struct lstp_gpio_pin_config_wire, bias_pull_strength),
			    sizeof(((struct lstp_gpio_pin_config_wire *)0)->bias_pull_strength))) {
		describe_gpio_pin_field(buf, len, pin, "bias_pull_strength", pin_off,
					offsetof(struct lstp_gpio_pin_config_wire,
						 bias_pull_strength),
					sizeof(((struct lstp_gpio_pin_config_wire *)0)
						       ->bias_pull_strength));
		return;
	}
	if (offset_in_field(pin_off,
			    offsetof(struct lstp_gpio_pin_config_wire, output_drive_strength),
			    sizeof(((struct lstp_gpio_pin_config_wire *)0)->output_drive_strength))) {
		describe_gpio_pin_field(buf, len, pin, "output_drive_strength", pin_off,
					offsetof(struct lstp_gpio_pin_config_wire,
						 output_drive_strength),
					sizeof(((struct lstp_gpio_pin_config_wire *)0)
						       ->output_drive_strength));
		return;
	}
	if (offset_in_field(pin_off, offsetof(struct lstp_gpio_pin_config_wire, slew_rate),
			    sizeof(((struct lstp_gpio_pin_config_wire *)0)->slew_rate))) {
		describe_gpio_pin_field(buf, len, pin, "slew_rate", pin_off,
					offsetof(struct lstp_gpio_pin_config_wire, slew_rate),
					sizeof(((struct lstp_gpio_pin_config_wire *)0)->slew_rate));
		return;
	}
	if (offset_in_field(pin_off,
			    offsetof(struct lstp_gpio_pin_config_wire, input_debounce_time),
			    sizeof(((struct lstp_gpio_pin_config_wire *)0)->input_debounce_time))) {
		describe_gpio_pin_field(buf, len, pin, "input_debounce", pin_off,
					offsetof(struct lstp_gpio_pin_config_wire,
						 input_debounce_time),
					sizeof(((struct lstp_gpio_pin_config_wire *)0)
						       ->input_debounce_time));
		return;
	}
	if (pin_off == offsetof(struct lstp_gpio_pin_config_wire, led_support)) {
		describe_gpio_pin_field(buf, len, pin, "led_support", pin_off,
					offsetof(struct lstp_gpio_pin_config_wire, led_support), 1);
		return;
	}
	snprintf(buf, len, "pin %u byte %zu", pin, pin_off);
}

static void describe_gpio_offset(size_t off, char *buf, size_t len)
{
	size_t pin_base;
	unsigned int pin;
	size_t pin_off;

	if (!buf || !len)
		return;

	if (off == 0) {
		snprintf(buf, len, "ngpio");
		return;
	}

	pin_base = off - 1;
	pin = (unsigned int)(pin_base / sizeof(struct lstp_gpio_pin_wire));
	pin_off = pin_base % sizeof(struct lstp_gpio_pin_wire);

	if (pin_off < offsetof(struct lstp_gpio_pin_wire, config)) {
		snprintf(buf, len, "pin %u name", pin);
		return;
	}

	pin_off -= offsetof(struct lstp_gpio_pin_wire, config);
	describe_gpio_pin_config_offset(pin_off, pin, buf, len);
}

static void describe_mgmt_config_offset(size_t off, char *buf, size_t len)
{
	if (!buf || !len)
		return;

	if (off == offsetof(struct lstp_mgmt_config, lstp_version)) {
		snprintf(buf, len, "lstp_version");
		return;
	}
	if (off == offsetof(struct lstp_mgmt_config, num_channels)) {
		snprintf(buf, len, "num_channels");
		return;
	}
	snprintf(buf, len, "config byte %zu", off);
}

static void describe_spi_config_offset(size_t off, char *buf, size_t len)
{
	if (!buf || !len)
		return;

	if (off == offsetof(struct lstp_spi_config_wire, num_devices)) {
		snprintf(buf, len, "num_devices");
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_spi_config_wire, clock_speed),
			    sizeof(((struct lstp_spi_config_wire *)0)->clock_speed))) {
		describe_field_at_offset(buf, len, "clock_speed_hz", off,
					 offsetof(struct lstp_spi_config_wire, clock_speed),
					 sizeof(((struct lstp_spi_config_wire *)0)->clock_speed));
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_spi_config_wire, output_drive_strength),
			    sizeof(((struct lstp_spi_config_wire *)0)->output_drive_strength))) {
		describe_field_at_offset(buf, len, "output_drive_strength_ma", off,
					 offsetof(struct lstp_spi_config_wire,
						  output_drive_strength),
					 sizeof(((struct lstp_spi_config_wire *)0)
							->output_drive_strength));
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_spi_config_wire, slew_rate),
			    sizeof(((struct lstp_spi_config_wire *)0)->slew_rate))) {
		describe_field_at_offset(buf, len, "slew_rate", off,
					 offsetof(struct lstp_spi_config_wire, slew_rate),
					 sizeof(((struct lstp_spi_config_wire *)0)->slew_rate));
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_spi_config_wire, input_debounce_time),
			    sizeof(((struct lstp_spi_config_wire *)0)->input_debounce_time))) {
		describe_field_at_offset(buf, len, "input_debounce_us", off,
					 offsetof(struct lstp_spi_config_wire, input_debounce_time),
					 sizeof(((struct lstp_spi_config_wire *)0)
							->input_debounce_time));
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_spi_config_wire, glitch_filter_width),
			    sizeof(((struct lstp_spi_config_wire *)0)->glitch_filter_width))) {
		describe_field_at_offset(buf, len, "glitch_filter_width_ns", off,
					 offsetof(struct lstp_spi_config_wire, glitch_filter_width),
					 sizeof(((struct lstp_spi_config_wire *)0)
							->glitch_filter_width));
		return;
	}
	snprintf(buf, len, "config byte %zu", off);
}

static void describe_i2c_config_offset(size_t off, char *buf, size_t len)
{
	if (!buf || !len)
		return;

	if (off == offsetof(struct lstp_i2c_config_wire, speed)) {
		snprintf(buf, len, "speed");
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_i2c_config_wire, output_drive_strength),
			    sizeof(((struct lstp_i2c_config_wire *)0)->output_drive_strength))) {
		describe_field_at_offset(buf, len, "output_drive_strength_ma", off,
					 offsetof(struct lstp_i2c_config_wire,
						  output_drive_strength),
					 sizeof(((struct lstp_i2c_config_wire *)0)
							->output_drive_strength));
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_i2c_config_wire, slew_rate),
			    sizeof(((struct lstp_i2c_config_wire *)0)->slew_rate))) {
		describe_field_at_offset(buf, len, "slew_rate", off,
					 offsetof(struct lstp_i2c_config_wire, slew_rate),
					 sizeof(((struct lstp_i2c_config_wire *)0)->slew_rate));
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_i2c_config_wire, input_debounce_time),
			    sizeof(((struct lstp_i2c_config_wire *)0)->input_debounce_time))) {
		describe_field_at_offset(buf, len, "input_debounce_us", off,
					 offsetof(struct lstp_i2c_config_wire, input_debounce_time),
					 sizeof(((struct lstp_i2c_config_wire *)0)
							->input_debounce_time));
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_i2c_config_wire, glitch_filter_width),
			    sizeof(((struct lstp_i2c_config_wire *)0)->glitch_filter_width))) {
		describe_field_at_offset(buf, len, "glitch_filter_width_ns", off,
					 offsetof(struct lstp_i2c_config_wire, glitch_filter_width),
					 sizeof(((struct lstp_i2c_config_wire *)0)
							->glitch_filter_width));
		return;
	}
	if (off == offsetof(struct lstp_i2c_config_wire, bus_low_timeout)) {
		snprintf(buf, len, "bus_low_timeout_ms");
		return;
	}
	if (off == offsetof(struct lstp_i2c_config_wire, bus_arbitration_retries)) {
		snprintf(buf, len, "bus_arbitration_retries");
		return;
	}
	snprintf(buf, len, "config byte %zu", off);
}

static void describe_uart_config_offset(size_t off, char *buf, size_t len)
{
	if (!buf || !len)
		return;

	if (offset_in_field(off, offsetof(struct lstp_uart_config_wire, speed),
			    sizeof(((struct lstp_uart_config_wire *)0)->speed))) {
		describe_field_at_offset(buf, len, "baud_rate", off,
					 offsetof(struct lstp_uart_config_wire, speed),
					 sizeof(((struct lstp_uart_config_wire *)0)->speed));
		return;
	}
	if (off == offsetof(struct lstp_uart_config_wire, data_bits)) {
		snprintf(buf, len, "data_bits");
		return;
	}
	if (off == offsetof(struct lstp_uart_config_wire, stop_bits)) {
		snprintf(buf, len, "stop_bits");
		return;
	}
	if (off == offsetof(struct lstp_uart_config_wire, parity_flow)) {
		snprintf(buf, len, "parity/flow_control");
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_uart_config_wire, output_drive_strength),
			    sizeof(((struct lstp_uart_config_wire *)0)->output_drive_strength))) {
		describe_field_at_offset(buf, len, "output_drive_strength_ma", off,
					 offsetof(struct lstp_uart_config_wire,
						  output_drive_strength),
					 sizeof(((struct lstp_uart_config_wire *)0)
							->output_drive_strength));
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_uart_config_wire, slew_rate),
			    sizeof(((struct lstp_uart_config_wire *)0)->slew_rate))) {
		describe_field_at_offset(buf, len, "slew_rate", off,
					 offsetof(struct lstp_uart_config_wire, slew_rate),
					 sizeof(((struct lstp_uart_config_wire *)0)->slew_rate));
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_uart_config_wire, input_debounce_time),
			    sizeof(((struct lstp_uart_config_wire *)0)->input_debounce_time))) {
		describe_field_at_offset(buf, len, "input_debounce_us", off,
					 offsetof(struct lstp_uart_config_wire,
						  input_debounce_time),
					 sizeof(((struct lstp_uart_config_wire *)0)
							->input_debounce_time));
		return;
	}
	if (offset_in_field(off, offsetof(struct lstp_uart_config_wire, glitch_filter_width),
			    sizeof(((struct lstp_uart_config_wire *)0)->glitch_filter_width))) {
		describe_field_at_offset(buf, len, "glitch_filter_width_ns", off,
					 offsetof(struct lstp_uart_config_wire,
						  glitch_filter_width),
					 sizeof(((struct lstp_uart_config_wire *)0)
							->glitch_filter_width));
		return;
	}
	snprintf(buf, len, "config byte %zu", off);
}

void lstp_describe_config_offset(uint8_t ch_type, size_t off, char *buf, size_t len)
{
	if (!buf || !len)
		return;

	switch (ch_type) {
	case LSTP_CH_TYPE_MGMT:
		describe_mgmt_config_offset(off, buf, len);
		break;
	case LSTP_CH_TYPE_SPI:
		describe_spi_config_offset(off, buf, len);
		break;
	case LSTP_CH_TYPE_I2C:
		describe_i2c_config_offset(off, buf, len);
		break;
	case LSTP_CH_TYPE_UART:
		describe_uart_config_offset(off, buf, len);
		break;
	case LSTP_CH_TYPE_GPIO:
		describe_gpio_offset(off, buf, len);
		break;
	default:
		snprintf(buf, len, "config byte %zu", off);
		break;
	}
}
