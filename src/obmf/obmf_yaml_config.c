/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#define _DEFAULT_SOURCE

#include "obmf_config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <yaml.h>

static void gpio_pins_seen_clear(struct yparse_ctx *ctx)
{
	memset(ctx->gpio_pins_seen, 0, sizeof(ctx->gpio_pins_seen));
}

static void gpio_pins_seen_mark(struct yparse_ctx *ctx, unsigned int pin)
{
	ctx->gpio_pins_seen[pin / 8] |= (uint8_t)(1u << (pin % 8));
}

static bool gpio_pins_seen_test(const struct yparse_ctx *ctx, unsigned int pin)
{
	return (ctx->gpio_pins_seen[pin / 8] & (uint8_t)(1u << (pin % 8))) != 0;
}

/* Zero cfg and set schema_version to 1. */

void obmf_config_init(struct obmf_config *cfg)
{
	if (!cfg)
		return;
	memset(cfg, 0, sizeof(*cfg));
	cfg->schema_version = OBMF_YAML_SCHEMA_VERSION;
}

/* free() each channel config blob. */

void obmf_config_free(struct obmf_config *cfg)
{
	unsigned int i;

	if (!cfg)
		return;
	for (i = 0; i < OBMF_MAX_CHANNELS; i++) {
		free(cfg->channels[i].config);
		cfg->channels[i].config = NULL;
		cfg->channels[i].config_len = 0;
	}
}

/* Emit YAML plain scalar; returns -1 on emitter failure. */

static int y_scalar(yaml_emitter_t *emitter, const char *value)
{
	yaml_event_t event;

	if (!yaml_scalar_event_initialize(&event, NULL, NULL, (yaml_char_t *)value,
					  (int)strlen(value), 1, 1, YAML_PLAIN_SCALAR_STYLE))
		return -1;
	if (!yaml_emitter_emit(emitter, &event))
		return -1;
	return 0;
}

/* Emit YAML literal block scalar (|); returns -1 on emitter failure. */

static int y_literal(yaml_emitter_t *emitter, const char *value)
{
	yaml_event_t event;

	if (!yaml_scalar_event_initialize(&event, NULL, NULL, (yaml_char_t *)value,
					  (int)strlen(value), 0, 1, YAML_LITERAL_SCALAR_STYLE))
		return -1;
	if (!yaml_emitter_emit(emitter, &event))
		return -1;
	return 0;
}

/* Emit YAML block mapping start. */

static int y_map_start(yaml_emitter_t *emitter)
{
	yaml_event_t event;

	if (!yaml_mapping_start_event_initialize(&event, NULL, NULL, 1, YAML_BLOCK_MAPPING_STYLE))
		return -1;
	if (!yaml_emitter_emit(emitter, &event))
		return -1;
	return 0;
}

/* Emit YAML block mapping end. */

static int y_map_end(yaml_emitter_t *emitter)
{
	yaml_event_t event;

	if (!yaml_mapping_end_event_initialize(&event))
		return -1;
	if (!yaml_emitter_emit(emitter, &event))
		return -1;
	return 0;
}

static int emit_u8_field(yaml_emitter_t *emitter, const char *name, uint8_t value)
{
	char value_buf[32];

	snprintf(value_buf, sizeof(value_buf), "%u", value);
	if (y_scalar(emitter, name) || y_scalar(emitter, value_buf))
		return -1;
	return 0;
}

static int emit_u16_field(yaml_emitter_t *emitter, const char *name, uint16_t value)
{
	char value_buf[32];

	snprintf(value_buf, sizeof(value_buf), "%u", value);
	if (y_scalar(emitter, name) || y_scalar(emitter, value_buf))
		return -1;
	return 0;
}

static int emit_typed_config_size_error(const struct obmf_channel *channel, size_t expected_len)
{
	fprintf(stderr,
		"error: YAML emit channel %u (%s): truncated config blob (%zu bytes, expected %zu)\n",
		channel->ch_id, obmf_channel_type_str(channel->ch_type), channel->config_len,
		expected_len);
	return -1;
}

static int emit_i2c_config(yaml_emitter_t *emitter, const struct obmf_channel *channel)
{
	const struct obmf_i2c_config_wire *i2c_wire;

	if (channel->config_len < sizeof(*i2c_wire))
		return emit_typed_config_size_error(channel, sizeof(*i2c_wire));

	i2c_wire = (const struct obmf_i2c_config_wire *)channel->config;
	if (y_scalar(emitter, "speed") || y_scalar(emitter, obmf_i2c_speed_str(i2c_wire->speed)))
		return -1;
	if (emit_u16_field(emitter, "glitch_filter_width_ns",
			   obmf_le16(i2c_wire->glitch_filter_width_ns)))
		return -1;
	if (emit_u8_field(emitter, "scl_low_timeout_ms", i2c_wire->scl_low_timeout_ms))
		return -1;
	if (emit_u8_field(emitter, "sda_low_timeout_ms", i2c_wire->sda_low_timeout_ms))
		return -1;
	if (emit_u8_field(emitter, "arbitration_retries", i2c_wire->arbitration_retries))
		return -1;

	return 0;
}

static int emit_serial_config(yaml_emitter_t *emitter, const struct obmf_channel *channel)
{
	char value_buf[32];
	const struct obmf_serial_config_wire *serial_wire;

	if (channel->config_len < sizeof(*serial_wire))
		return emit_typed_config_size_error(channel, sizeof(*serial_wire));

	serial_wire = (const struct obmf_serial_config_wire *)channel->config;
	snprintf(value_buf, sizeof(value_buf), "%u", obmf_le32(serial_wire->speed_hz));
	if (y_scalar(emitter, "baud_rate") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u", serial_wire->data_bits);
	if (y_scalar(emitter, "data_bits") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u", serial_wire->stop_bits);
	if (y_scalar(emitter, "stop_bits") || y_scalar(emitter, value_buf))
		return -1;
	if (y_scalar(emitter, "parity") ||
	    y_scalar(emitter, obmf_serial_parity_str(serial_wire->line_control)))
		return -1;
	if (y_scalar(emitter, "flow_control") ||
	    y_scalar(emitter, obmf_serial_flow_str(serial_wire->line_control)))
		return -1;
	return 0;
}

/* Emit one GPIO pin map from wire struct. */

static int emit_gpio_pin(yaml_emitter_t *emitter, const struct obmf_gpio_entry_wire *pin)
{
	char value_buf[32];
	char pin_name[OBMF_GPIO_NAME_LEN + 1];
	const struct obmf_gpio_entry_wire *pin_config = pin;

	if (y_map_start(emitter) != 0)
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u", obmf_le16(pin->index));
	if (y_scalar(emitter, "gpio_index") || y_scalar(emitter, value_buf))
		return -1;
	obmf_copy_name(pin_name, sizeof(pin_name), pin->name, sizeof(pin->name));
	if (y_scalar(emitter, "name") || y_scalar(emitter, pin_name))
		return -1;
	if (y_scalar(emitter, "direction") ||
	    y_scalar(emitter, obmf_gpio_direction_str(pin_config->direction)))
		return -1;
	if (y_scalar(emitter, "default_output") ||
	    y_scalar(emitter, obmf_gpio_level_str(pin_config->default_output)))
		return -1;
	if (y_scalar(emitter, "output_drive") ||
	    y_scalar(emitter, obmf_gpio_drive_str(pin_config->output_drive)))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%s",
		 pin_config->output_persist_state ? "true" : "false");
	if (y_scalar(emitter, "output_persist_state") || y_scalar(emitter, value_buf))
		return -1;
	if (y_scalar(emitter, "bias") ||
	    y_scalar(emitter, obmf_gpio_bias_str(pin_config->bias_pull_config)))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u",
		 obmf_le16(pin_config->bias_pull_strength) * 16u);
	if (y_scalar(emitter, "bias_pull_strength_ohm") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u", obmf_le16(pin_config->output_drive_strength));
	if (y_scalar(emitter, "output_drive_strength_ma") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u", obmf_le16(pin_config->slew_rate));
	if (y_scalar(emitter, "slew_rate") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u", obmf_le16(pin_config->input_debounce_time));
	if (y_scalar(emitter, "input_debounce_us") || y_scalar(emitter, value_buf))
		return -1;

	return y_map_end(emitter);
}

/* Emit gpio_count and pins map. */

static int emit_gpio_config(yaml_emitter_t *emitter, const struct obmf_channel *channel)
{
	const struct obmf_gpio_entry_wire *pins;
	unsigned int total_ngpio;
	unsigned int pin;
	char value_buf[16];

	if (channel->config_len < sizeof(struct obmf_gpio_config_hdr_wire))
		return 0;

	total_ngpio = obmf_le16(channel->config);
	if (channel->config_len < OBMF_GPIO_CFG_SIZE(total_ngpio))
		return emit_typed_config_size_error(channel, OBMF_GPIO_CFG_SIZE(total_ngpio));

	snprintf(value_buf, sizeof(value_buf), "%u", total_ngpio);
	if (y_scalar(emitter, "gpio_count") || y_scalar(emitter, value_buf))
		return -1;

	if (y_scalar(emitter, "pins") || y_map_start(emitter) != 0)
		return -1;

	pins = (const struct obmf_gpio_entry_wire *)(channel->config +
						     sizeof(struct obmf_gpio_config_hdr_wire));
	for (pin = 0; pin < total_ngpio; pin++) {
		snprintf(value_buf, sizeof(value_buf), "%u", pin);
		if (y_scalar(emitter, value_buf) || emit_gpio_pin(emitter, &pins[pin]))
			return -1;
	}

	return y_map_end(emitter);
}

/* Emit type-specific config map for one channel. */

static int emit_channel_config(yaml_emitter_t *emitter, const struct obmf_channel *channel)
{
	if (y_map_start(emitter) != 0)
		return -1;

	switch (channel->ch_type) {
	case OBMF_CH_TYPE_GPIO:
		if (emit_gpio_config(emitter, channel))
			return -1;
		break;
	case OBMF_CH_TYPE_I2C_CONTROLLER:
		if (emit_i2c_config(emitter, channel))
			return -1;
		break;
	case OBMF_CH_TYPE_SERIAL:
		if (emit_serial_config(emitter, channel))
			return -1;
		break;
	default:
		break;
	}

	return y_map_end(emitter);
}

/* Emit I2C channel-specific control map. */

static int emit_channel_control(yaml_emitter_t *emitter, const struct obmf_channel *channel)
{
	if (y_map_start(emitter) != 0)
		return -1;
	if (y_scalar(emitter, "auto_bus_recovery_enable") ||
	    y_scalar(emitter, (channel->specific_control & OBMF_I2C_CTL_AUTO_BUS_RECOVERY_ENABLE) ?
				      "true" :
				      "false"))
		return -1;
	return y_map_end(emitter);
}

/* Emit one channels.N entry. */

static int emit_channel(yaml_emitter_t *emitter, const struct obmf_channel *channel)
{
	char channel_id_buf[16];

	snprintf(channel_id_buf, sizeof(channel_id_buf), "%u", channel->ch_id);
	if (y_scalar(emitter, channel_id_buf) || y_map_start(emitter))
		return -1;
	if (y_scalar(emitter, "type") || y_scalar(emitter, obmf_channel_type_str(channel->ch_type)))
		return -1;
	if (y_scalar(emitter, "enabled") || y_scalar(emitter, channel->enabled ? "true" : "false"))
		return -1;
	if (y_scalar(emitter, "name") || y_scalar(emitter, channel->name))
		return -1;
	if (y_scalar(emitter, "device_role") ||
	    y_scalar(emitter, obmf_role_str(channel->device_role)))
		return -1;
	if (y_scalar(emitter, "configuration_locked") ||
	    y_scalar(emitter, (channel->ch_status & OBMF_CHSTAT_CONFIG_LOCKED) ? "true" : "false"))
		return -1;
	if (y_scalar(emitter, "lock_request") ||
	    y_scalar(emitter, channel->lock_request ? "true" : "false"))
		return -1;
	if (y_scalar(emitter, "config") || emit_channel_config(emitter, channel))
		return -1;
	if (channel->ch_type == OBMF_CH_TYPE_I2C_CONTROLLER && channel->specific_control_known) {
		if (y_scalar(emitter, "control") || emit_channel_control(emitter, channel))
			return -1;
	}

	return y_map_end(emitter);
}

/*
 * Emit the bytes read from the vendor region as vendor_config, the same block --write takes.
 * The read is blind, so the end may be bytes of another channel. Lines hold 16 bytes and carry
 * no trailing space, or libyaml would not use the literal block style.
 */

static int emit_vendor_config(yaml_emitter_t *emitter, const struct obmf_vendor_config *vendor)
{
	char text[OBMF_VENDOR_MAX_BYTES * 3 + 2];
	char id_buf[32];
	size_t pos = 0;
	size_t i;

	for (i = 0; i < vendor->len; i++) {
		const char *sep = (i % 16) ? " " : (i ? "\n" : "");

		pos += (size_t)snprintf(text + pos, sizeof(text) - pos, "%s%02X", sep,
					vendor->data[i]);
	}
	snprintf(text + pos, sizeof(text) - pos, "\n");
	snprintf(id_buf, sizeof(id_buf), "0x%04x:0x%04x", vendor->usb_id.vid, vendor->usb_id.pid);

	if (y_scalar(emitter, "vendor_config") || y_map_start(emitter))
		return -1;
	if (y_scalar(emitter, "usb_id") || y_scalar(emitter, id_buf))
		return -1;
	if (y_scalar(emitter, "data_hex") || y_literal(emitter, text))
		return -1;
	return y_map_end(emitter);
}

/* Emit the Channel 0 device map. */

static int emit_device(yaml_emitter_t *emitter, const struct obmf_config *cfg)
{
	const struct obmf_device_info *device = &cfg->device;
	char value_buf[32];

	if (y_scalar(emitter, "device") || y_map_start(emitter))
		return -1;
	if (y_scalar(emitter, "name") || y_scalar(emitter, device->name))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u.%u",
		 (unsigned int)(device->version_major_bcd >> 4) * 10 +
			 (device->version_major_bcd & 0x0f),
		 (unsigned int)(device->version_minor_bcd >> 4) * 10 +
			 (device->version_minor_bcd & 0x0f));
	if (y_scalar(emitter, "obmf_version") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u", device->vendor_id);
	if (y_scalar(emitter, "vendor_id") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u", device->device_id);
	if (y_scalar(emitter, "device_id") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u", device->num_channels);
	if (y_scalar(emitter, "num_channels") || y_scalar(emitter, value_buf))
		return -1;
	if (y_scalar(emitter, "manuf_config_lock_supported") ||
	    y_scalar(emitter,
		     (device->config_status & OBMF_CFGSTAT_LOCK_SUPPORTED) ? "true" : "false"))
		return -1;
	if (y_scalar(emitter, "manuf_config_locked") ||
	    y_scalar(emitter, (device->config_status & OBMF_CFGSTAT_LOCKED) ? "true" : "false"))
		return -1;
	if (y_scalar(emitter, "lock_request") ||
	    y_scalar(emitter, device->lock_request ? "true" : "false"))
		return -1;
	if (y_scalar(emitter, "commit_lock") ||
	    y_scalar(emitter, cfg->commit_lock ? "true" : "false"))
		return -1;
	if (cfg->vendor.present && emit_vendor_config(emitter, &cfg->vendor))
		return -1;

	return y_map_end(emitter);
}

/* Write cfg to YAML file; creates/overwrites path. */

int obmf_config_write_yaml(const struct obmf_config *cfg, const char *path)
{
	FILE *yaml_file;
	yaml_emitter_t emitter;
	yaml_event_t event;
	char schema_version_buf[16];
	unsigned int channel_index;
	int ret = -1;

	if (!cfg || !path)
		return -EINVAL;

	obmf_config_debug("write_yaml: opening %s\n", path);
	yaml_file = fopen(path, "w");
	if (!yaml_file)
		return -errno;
	if (!yaml_emitter_initialize(&emitter)) {
		fclose(yaml_file);
		return -ENOMEM;
	}
	yaml_emitter_set_output_file(&emitter, yaml_file);

	if (!yaml_stream_start_event_initialize(&event, YAML_UTF8_ENCODING))
		goto done;
	if (!yaml_emitter_emit(&emitter, &event)) {
		yaml_event_delete(&event);
		goto done;
	}
	if (!yaml_document_start_event_initialize(&event, NULL, NULL, NULL, 0))
		goto done;
	if (!yaml_emitter_emit(&emitter, &event)) {
		yaml_event_delete(&event);
		goto done;
	}

	if (y_map_start(&emitter))
		goto done;
	snprintf(schema_version_buf, sizeof(schema_version_buf), "%u", cfg->schema_version);
	if (y_scalar(&emitter, "schema_version") || y_scalar(&emitter, schema_version_buf))
		goto done;
	if (y_scalar(&emitter, "protocol") || y_scalar(&emitter, "obmf-icp"))
		goto done;
	if (emit_device(&emitter, cfg))
		goto done;
	if (y_scalar(&emitter, "channels") || y_map_start(&emitter))
		goto done;

	for (channel_index = 1; channel_index < OBMF_MAX_CHANNELS; channel_index++) {
		if (!cfg->channels[channel_index].present)
			continue;
		if (emit_channel(&emitter, &cfg->channels[channel_index]))
			goto done;
	}

	if (y_map_end(&emitter) || y_map_end(&emitter))
		goto done;
	if (!yaml_document_end_event_initialize(&event, 0))
		goto done;
	if (!yaml_emitter_emit(&emitter, &event)) {
		yaml_event_delete(&event);
		goto done;
	}
	if (!yaml_stream_end_event_initialize(&event))
		goto done;
	if (!yaml_emitter_emit(&emitter, &event)) {
		yaml_event_delete(&event);
		goto done;
	}
	ret = 0;

done:
	yaml_emitter_delete(&emitter);
	if (ret == 0)
		obmf_restore_file_to_invoker(fileno(yaml_file), path);
	/* Buffered data is only flushed here, so a full disk or I/O error shows up in fclose(). */
	if (fclose(yaml_file) && ret == 0)
		ret = errno ? -errno : -EIO;
	return ret;
}

/* Print schema error to stderr; returns -EINVAL. */

static int yparse_schema_error(const char *where, const char *detail)
{
	fprintf(stderr, "error: YAML");
	if (where)
		fprintf(stderr, " %s", where);
	if (detail)
		fprintf(stderr, ": %s", detail);
	fprintf(stderr, "\n");
	return -EINVAL;
}

/* Print missing required field for root or channel. */

static int yparse_missing_field(int channel_id, const char *field)
{
	if (channel_id < 0)
		return yparse_schema_error("root", field);
	fprintf(stderr, "error: YAML channel %u: missing required field '%s'\n",
		(unsigned)channel_id, field);
	return -EINVAL;
}

static int yparse_parse_decimal(const char *value, unsigned long max_value, unsigned long *out)
{
	char *end;
	unsigned long parsed_value;

	if (!value || !value[0] || value[0] == '-' || value[0] == '+')
		return -EINVAL;

	errno = 0;
	parsed_value = strtoul(value, &end, 10);
	if (errno || *end != '\0' || parsed_value > max_value)
		return -EINVAL;
	*out = parsed_value;
	return 0;
}

static int yparse_parse_i2c_bus_limit(const char *where, const char *field, const char *value,
				      uint8_t *out)
{
	unsigned long parsed_value;

	if (yparse_parse_decimal(value, OBMF_I2C_BUS_LIMIT_MAX, &parsed_value)) {
		char msg[128];

		snprintf(msg, sizeof(msg), "%s must be 0–255", field);
		return yparse_schema_error(where, msg);
	}
	*out = (uint8_t)parsed_value;
	return 0;
}

/* Clear per-channel YAML parse flags. */

static void yparse_reset_channel_fields(struct yparse_ctx *ctx)
{
	ctx->ch_have_type = false;
	ctx->ch_have_enabled = false;
	ctx->ch_have_name = false;
	ctx->ch_have_device_role = false;
	ctx->ch_have_configuration_locked = false;
	ctx->ch_have_lock_request = false;
	ctx->ch_have_config = false;
	ctx->ch_have_control = false;
}

/* Require all GPIO pin keys before map end. */

static int yparse_validate_gpio_pin_fields(struct yparse_ctx *ctx)
{
	static const struct {
		uint16_t bit;
		const char *name;
	} required_fields[] = {
		{ YPARSE_GPIO_PIN_FIELD_NAME, "name" },
		{ YPARSE_GPIO_PIN_FIELD_DIRECTION, "direction" },
		{ YPARSE_GPIO_PIN_FIELD_DEFAULT_OUTPUT, "default_output" },
		{ YPARSE_GPIO_PIN_FIELD_OUTPUT_DRIVE, "output_drive" },
		{ YPARSE_GPIO_PIN_FIELD_OUTPUT_PERSIST, "output_persist_state" },
		{ YPARSE_GPIO_PIN_FIELD_BIAS, "bias" },
		{ YPARSE_GPIO_PIN_FIELD_BIAS_PULL_STRENGTH, "bias_pull_strength_ohm" },
		{ YPARSE_GPIO_PIN_FIELD_OUTPUT_DRIVE_STRENGTH, "output_drive_strength_ma" },
		{ YPARSE_GPIO_PIN_FIELD_SLEW_RATE, "slew_rate" },
		{ YPARSE_GPIO_PIN_FIELD_INPUT_DEBOUNCE, "input_debounce_us" },
		{ YPARSE_GPIO_PIN_FIELD_INDEX, "gpio_index" },
	};
	unsigned int field_index;

	for (field_index = 0; field_index < sizeof(required_fields) / sizeof(required_fields[0]);
	     field_index++) {
		if ((ctx->gpio_pin_fields & required_fields[field_index].bit) == 0) {
			fprintf(stderr,
				"error: YAML channel %u pin %u: missing required field '%s'\n",
				ctx->cur_ch, ctx->cur_pin, required_fields[field_index].name);
			return -EINVAL;
		}
	}
	return 0;
}

/* Validate required channel keys. */

static int yparse_validate_channel_map(struct yparse_ctx *ctx)
{
	struct obmf_channel *channel = &ctx->cfg->channels[ctx->cur_ch];

	if (!ctx->ch_have_type)
		return yparse_missing_field(ctx->cur_ch, "type");
	if (!ctx->ch_have_enabled)
		return yparse_missing_field(ctx->cur_ch, "enabled");
	if (!ctx->ch_have_name)
		return yparse_missing_field(ctx->cur_ch, "name");
	if (!ctx->ch_have_config)
		return yparse_missing_field(ctx->cur_ch, "config");
	if (obmf_channel_type_is_reserved(channel->ch_type))
		return yparse_schema_error("channel", "type is reserved (0x0D–0xF7)");
	return 0;
}

/* Require schema_version 1 and protocol; the channels map is optional (Channel 0 only). */

static int yparse_validate_root_map(struct yparse_ctx *ctx)
{
	if (!ctx->have_schema_version)
		return yparse_missing_field(-1, "schema_version");
	if (!ctx->have_protocol)
		return yparse_missing_field(-1, "protocol");
	if (ctx->cfg->schema_version != OBMF_YAML_SCHEMA_VERSION)
		return yparse_schema_error("root", "schema_version must be 1");
	return 0;
}

/* Print libyaml parse error with line/column. */

static void yparse_yaml_error(yaml_parser_t *parser, const char *msg)
{
	fprintf(stderr, "error: YAML");
	if (msg)
		fprintf(stderr, " %s", msg);
	if (parser && parser->problem)
		fprintf(stderr, ": %s", parser->problem);
	if (parser && (parser->problem_mark.line || parser->problem_mark.column))
		fprintf(stderr, " at line %zu column %zu", parser->problem_mark.line + 1,
			parser->problem_mark.column + 1);
	fprintf(stderr, "\n");
}

/* Reset config parse state and free GPIO pin buffer. */

static void yparse_reset_config_fields(struct yparse_ctx *ctx)
{
	free(ctx->gpio_pins);
	ctx->gpio_pins = NULL;
	ctx->gpio_ngpio = 0;
	ctx->gpio_pins_cap = 0;
	ctx->gpio_have_ngpio = false;
	ctx->i2c_have_speed = false;
	ctx->i2c_have_glitch_filter = false;
	ctx->i2c_have_scl_low_timeout = false;
	ctx->i2c_have_sda_low_timeout = false;
	ctx->i2c_have_arbitration_retries = false;
	ctx->serial_have_baud_rate = false;
	ctx->serial_have_data_bits = false;
	ctx->serial_have_stop_bits = false;
	ctx->serial_have_parity = false;
	ctx->serial_have_flow = false;
	ctx->gpio_have_pins_map = false;
	ctx->control_have_auto_recovery = false;
	gpio_pins_seen_clear(ctx);
	ctx->gpio_pin_fields = 0;
	memset(&ctx->i2c, 0, sizeof(ctx->i2c));
	memset(&ctx->serial, 0, sizeof(ctx->serial));
}

/* Build GPIO wire blob; require contiguous pin indices. */

static int yparse_finish_gpio(struct yparse_ctx *ctx, struct obmf_channel *channel)
{
	uint8_t *config_blob;
	size_t config_len;
	unsigned int pin_index;

	if (!ctx->gpio_have_ngpio)
		return yparse_schema_error("gpio config", "missing required field 'gpio_count'");
	if (!ctx->gpio_have_pins_map)
		return yparse_schema_error("gpio config", "missing required field 'pins'");
	if (!ctx->gpio_pins || ctx->gpio_ngpio == 0)
		return -EINVAL;
	{
		unsigned int required_pin_index;

		for (required_pin_index = 0; required_pin_index < ctx->gpio_ngpio;
		     required_pin_index++) {
			if (!gpio_pins_seen_test(ctx, required_pin_index)) {
				fprintf(stderr,
					"error: YAML channel %u: missing GPIO pin %u under pins\n",
					ctx->cur_ch, required_pin_index);
				return -EINVAL;
			}
		}
	}

	for (pin_index = 0; pin_index < ctx->gpio_ngpio; pin_index++) {
		unsigned int other_pin;

		if (!obmf_gpio_pin_name_valid(ctx->gpio_pins[pin_index].name,
					      sizeof(ctx->gpio_pins[pin_index].name)))
			return yparse_schema_error("gpio pin", "name must be non-empty");
		if (obmf_validate_gpio_entry(&ctx->gpio_pins[pin_index]))
			return yparse_schema_error("gpio pin", "invalid GPIO pin field value");
		for (other_pin = 0; other_pin < pin_index; other_pin++) {
			if (!memcmp(ctx->gpio_pins[other_pin].index,
				    ctx->gpio_pins[pin_index].index,
				    sizeof(ctx->gpio_pins[pin_index].index)))
				return yparse_schema_error("gpio pin", "duplicate gpio_index");
		}
	}

	config_len = OBMF_GPIO_CFG_SIZE(ctx->gpio_ngpio);
	config_blob = malloc(config_len);
	if (!config_blob)
		return -ENOMEM;
	obmf_put_le16(config_blob, (uint16_t)ctx->gpio_ngpio);
	for (pin_index = 0; pin_index < ctx->gpio_ngpio; pin_index++)
		memcpy(config_blob + sizeof(struct obmf_gpio_config_hdr_wire) +
			       pin_index * sizeof(struct obmf_gpio_entry_wire),
		       &ctx->gpio_pins[pin_index], sizeof(struct obmf_gpio_entry_wire));

	free(channel->config);
	channel->config = config_blob;
	channel->config_len = config_len;
	return 0;
}

/* Serialize parsed config fields into wire blob for channel type. */

static int yparse_finish_config(struct yparse_ctx *ctx)
{
	struct obmf_channel *channel = &ctx->cfg->channels[ctx->cur_ch];
	uint8_t *config_blob;
	int ret;

	free(channel->config);
	channel->config = NULL;
	channel->config_len = 0;

	switch (channel->ch_type) {
	case OBMF_CH_TYPE_I2C_CONTROLLER:
		if (!ctx->i2c_have_speed)
			return yparse_schema_error("i2c config", "missing required field 'speed'");
		if (!ctx->i2c_have_glitch_filter)
			return yparse_schema_error("i2c config",
						   "missing required field 'glitch_filter_width_ns'");
		if (!ctx->i2c_have_scl_low_timeout)
			return yparse_schema_error("i2c config",
						   "missing required field 'scl_low_timeout_ms'");
		if (!ctx->i2c_have_sda_low_timeout)
			return yparse_schema_error("i2c config",
						   "missing required field 'sda_low_timeout_ms'");
		if (!ctx->i2c_have_arbitration_retries)
			return yparse_schema_error("i2c config",
						   "missing required field 'arbitration_retries'");

		config_blob = malloc(sizeof(ctx->i2c));
		if (!config_blob)
			return -ENOMEM;
		memcpy(config_blob, &ctx->i2c, sizeof(ctx->i2c));
		channel->config = config_blob;
		channel->config_len = sizeof(ctx->i2c);
		break;
	case OBMF_CH_TYPE_SERIAL:
		if (!ctx->serial_have_baud_rate)
			return yparse_schema_error("serial config",
						   "missing required field 'baud_rate'");
		if (!ctx->serial_have_data_bits)
			return yparse_schema_error("serial config",
						   "missing required field 'data_bits'");
		if (!ctx->serial_have_stop_bits)
			return yparse_schema_error("serial config",
						   "missing required field 'stop_bits'");
		if (!ctx->serial_have_parity)
			return yparse_schema_error("serial config",
						   "missing required field 'parity'");
		if (!ctx->serial_have_flow)
			return yparse_schema_error("serial config",
						   "missing required field 'flow_control'");
		config_blob = malloc(sizeof(ctx->serial));
		if (!config_blob)
			return -ENOMEM;
		memcpy(config_blob, &ctx->serial, sizeof(ctx->serial));
		if (obmf_validate_serial_config(
			    (const struct obmf_serial_config_wire *)config_blob)) {
			free(config_blob);
			return yparse_schema_error("serial config",
						   "baud_rate must be non-zero; data_bits 5–8; stop_bits 1–2");
		}
		channel->config = config_blob;
		channel->config_len = sizeof(ctx->serial);
		break;
	case OBMF_CH_TYPE_GPIO:
		ret = yparse_finish_gpio(ctx, channel);
		if (ret)
			return ret;
		break;
	default:
		break;
	}
	return 0;
}

/* Apply one GPIO pin scalar; reject duplicates/unknown keys. */

static int yparse_apply_gpio_pin_field(struct yparse_ctx *ctx, const char *key, const char *value)
{
	struct obmf_gpio_entry_wire *pin_config = &ctx->gpio_pin;
	unsigned long parsed_value;
	int ret;

	if (!strcmp(key, "gpio_index")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_INDEX)
			return yparse_schema_error("gpio pin", "duplicate field 'gpio_index'");
		if (yparse_parse_decimal(value, OBMF_GPIO_INDEX_MASK, &parsed_value))
			return yparse_schema_error("gpio pin", "gpio_index must be 0–4095");

		obmf_put_le16(pin_config->index, (uint16_t)parsed_value);
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_INDEX;
		return 0;
	}
	if (!strcmp(key, "name")) {
		size_t name_len;

		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_NAME)
			return yparse_schema_error("gpio pin", "duplicate field 'name'");

		name_len = strlen(value);
		if (name_len == 0 || name_len > sizeof(ctx->gpio_pin.name))
			return yparse_schema_error("gpio pin", "name must be 1–32 bytes");
		memset(ctx->gpio_pin.name, 0, sizeof(ctx->gpio_pin.name));
		memcpy(ctx->gpio_pin.name, value, name_len);
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_NAME;
		return 0;
	}
	if (!strcmp(key, "direction")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_DIRECTION)
			return yparse_schema_error("gpio pin", "duplicate field 'direction'");
		ret = obmf_parse_gpio_direction(value, &pin_config->direction);
		if (ret)
			return ret;
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_DIRECTION;
		return 0;
	}
	if (!strcmp(key, "default_output")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_DEFAULT_OUTPUT)
			return yparse_schema_error("gpio pin", "duplicate field 'default_output'");
		ret = obmf_parse_gpio_level(value, &pin_config->default_output);
		if (ret)
			return ret;
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_DEFAULT_OUTPUT;
		return 0;
	}
	if (!strcmp(key, "output_drive")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_OUTPUT_DRIVE)
			return yparse_schema_error("gpio pin", "duplicate field 'output_drive'");
		ret = obmf_parse_gpio_drive(value, &pin_config->output_drive);
		if (ret)
			return ret;
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_OUTPUT_DRIVE;
		return 0;
	}
	if (!strcmp(key, "output_persist_state")) {
		bool parsed_bool;

		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_OUTPUT_PERSIST)
			return yparse_schema_error("gpio pin",
						   "duplicate field 'output_persist_state'");
		if (obmf_parse_bool(value, &parsed_bool))
			return -EINVAL;
		pin_config->output_persist_state = parsed_bool ? 1 : 0;
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_OUTPUT_PERSIST;
		return 0;
	}
	if (!strcmp(key, "bias")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_BIAS)
			return yparse_schema_error("gpio pin", "duplicate field 'bias'");
		ret = obmf_parse_gpio_bias(value, &pin_config->bias_pull_config);
		if (ret)
			return ret;
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_BIAS;
		return 0;
	}
	if (!strcmp(key, "bias_pull_strength_ohm")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_BIAS_PULL_STRENGTH)
			return yparse_schema_error("gpio pin",
						   "duplicate field 'bias_pull_strength_ohm'");
		if (yparse_parse_decimal(value, OBMF_GPIO_BIAS_PULL_OHM_MAX, &parsed_value))
			return yparse_schema_error("gpio pin",
						   "bias_pull_strength_ohm exceeds wire limit");
		if (parsed_value % OBMF_GPIO_BIAS_PULL_OHM_STEP)
			return yparse_schema_error("gpio pin",
						   "bias_pull_strength_ohm must be a multiple of 16");

		obmf_put_le16(pin_config->bias_pull_strength, (uint16_t)(parsed_value / 16u));
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_BIAS_PULL_STRENGTH;
		return 0;
	}
	if (!strcmp(key, "output_drive_strength_ma")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_OUTPUT_DRIVE_STRENGTH)
			return yparse_schema_error("gpio pin",
						   "duplicate field 'output_drive_strength_ma'");
		if (yparse_parse_decimal(value, OBMF_GPIO_WIRE_U16_MAX, &parsed_value))
			return yparse_schema_error("gpio pin",
						   "output_drive_strength_ma exceeds wire limit");

		obmf_put_le16(pin_config->output_drive_strength, (uint16_t)parsed_value);
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_OUTPUT_DRIVE_STRENGTH;
		return 0;
	}
	if (!strcmp(key, "slew_rate")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_SLEW_RATE)
			return yparse_schema_error("gpio pin", "duplicate field 'slew_rate'");
		if (yparse_parse_decimal(value, OBMF_GPIO_WIRE_U16_MAX, &parsed_value))
			return yparse_schema_error("gpio pin", "slew_rate exceeds wire limit");

		obmf_put_le16(pin_config->slew_rate, (uint16_t)parsed_value);
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_SLEW_RATE;
		return 0;
	}
	if (!strcmp(key, "input_debounce_us")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_INPUT_DEBOUNCE)
			return yparse_schema_error("gpio pin",
						   "duplicate field 'input_debounce_us'");
		if (yparse_parse_decimal(value, OBMF_GPIO_WIRE_U16_MAX, &parsed_value))
			return yparse_schema_error("gpio pin",
						   "input_debounce_us exceeds wire limit");

		obmf_put_le16(pin_config->input_debounce_time, (uint16_t)parsed_value);
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_INPUT_DEBOUNCE;
		return 0;
	}
	fprintf(stderr, "error: YAML channel %u pin %u: unknown field '%s'\n", ctx->cur_ch,
		ctx->cur_pin, key);
	return -EINVAL;
}

/* Apply one config scalar by channel type. */

static int yparse_apply_config_scalar(struct yparse_ctx *ctx, const char *key, const char *value)
{
	struct obmf_channel *channel = &ctx->cfg->channels[ctx->cur_ch];
	unsigned long parsed_value;
	uint8_t parsed_wire_value;

	switch (channel->ch_type) {
	case OBMF_CH_TYPE_I2C_CONTROLLER:
		if (!strcmp(key, "speed")) {
			if (ctx->i2c_have_speed)

				return yparse_schema_error("i2c config", "duplicate field 'speed'");
			parsed_wire_value = obmf_parse_i2c_speed(value);
			if (parsed_wire_value == 0xff)

				return yparse_schema_error("i2c config",
							   "speed must be 100k, 400k, 1m, or 3p4m");
			ctx->i2c.speed = parsed_wire_value;
			ctx->i2c_have_speed = true;
			return 0;
		}
		if (!strcmp(key, "glitch_filter_width_ns")) {
			if (ctx->i2c_have_glitch_filter)

				return yparse_schema_error("i2c config",
							   "duplicate field 'glitch_filter_width_ns'");
			if (yparse_parse_decimal(value, OBMF_I2C_GLITCH_FILTER_MAX, &parsed_value))
				return yparse_schema_error("i2c config",
							   "glitch_filter_width_ns must be 0–65535");
			obmf_put_le16(ctx->i2c.glitch_filter_width_ns, (uint16_t)parsed_value);
			ctx->i2c_have_glitch_filter = true;
			return 0;
		}
		if (!strcmp(key, "scl_low_timeout_ms")) {
			if (ctx->i2c_have_scl_low_timeout)

				return yparse_schema_error("i2c config",
							   "duplicate field 'scl_low_timeout_ms'");
			if (yparse_parse_i2c_bus_limit("i2c config", "scl_low_timeout_ms", value,
						       &ctx->i2c.scl_low_timeout_ms))
				return -EINVAL;
			ctx->i2c_have_scl_low_timeout = true;
			return 0;
		}
		if (!strcmp(key, "sda_low_timeout_ms")) {
			if (ctx->i2c_have_sda_low_timeout)

				return yparse_schema_error("i2c config",
							   "duplicate field 'sda_low_timeout_ms'");
			if (yparse_parse_i2c_bus_limit("i2c config", "sda_low_timeout_ms", value,
						       &ctx->i2c.sda_low_timeout_ms))
				return -EINVAL;
			ctx->i2c_have_sda_low_timeout = true;
			return 0;
		}
		if (!strcmp(key, "arbitration_retries")) {
			if (ctx->i2c_have_arbitration_retries)

				return yparse_schema_error("i2c config",
							   "duplicate field 'arbitration_retries'");
			if (yparse_parse_i2c_bus_limit("i2c config", "arbitration_retries", value,
						       &ctx->i2c.arbitration_retries))
				return -EINVAL;
			ctx->i2c_have_arbitration_retries = true;
			return 0;
		}
		break;
	case OBMF_CH_TYPE_SERIAL:
		if (!strcmp(key, "baud_rate")) {
			if (ctx->serial_have_baud_rate)

				return yparse_schema_error("serial config",
							   "duplicate field 'baud_rate'");
			if (yparse_parse_decimal(value, UINT32_MAX, &parsed_value) ||
			    parsed_value == 0)
				return yparse_schema_error("serial config",
							   "baud_rate must be non-zero");
			obmf_put_le32(ctx->serial.speed_hz, (uint32_t)parsed_value);
			ctx->serial_have_baud_rate = true;
			return 0;
		}
		if (!strcmp(key, "data_bits")) {
			if (ctx->serial_have_data_bits)

				return yparse_schema_error("serial config",
							   "duplicate field 'data_bits'");
			if (yparse_parse_decimal(value, OBMF_SERIAL_DATA_BITS_MAX, &parsed_value) ||
			    parsed_value < OBMF_SERIAL_DATA_BITS_MIN)
				return yparse_schema_error("serial config",
							   "data_bits must be 5–8");
			ctx->serial.data_bits = (uint8_t)parsed_value;
			ctx->serial_have_data_bits = true;
			return 0;
		}
		if (!strcmp(key, "stop_bits")) {
			if (ctx->serial_have_stop_bits)

				return yparse_schema_error("serial config",
							   "duplicate field 'stop_bits'");
			if (yparse_parse_decimal(value, OBMF_SERIAL_STOP_BITS_MAX, &parsed_value) ||
			    parsed_value < OBMF_SERIAL_STOP_BITS_MIN)
				return yparse_schema_error("serial config",
							   "stop_bits must be 1 or 2");
			ctx->serial.stop_bits = (uint8_t)parsed_value;
			ctx->serial_have_stop_bits = true;
			return 0;
		}
		if (!strcmp(key, "parity")) {
			uint8_t parsed_nibble;

			if (ctx->serial_have_parity)

				return yparse_schema_error("serial config",
							   "duplicate field 'parity'");
			if (obmf_parse_serial_parity_nibble(value, &parsed_nibble))

				return yparse_schema_error("serial config",
							   "parity must be none, odd, even, mark, or space");
			ctx->serial.line_control = (ctx->serial.line_control & 0xf0) |
						   parsed_nibble;
			ctx->serial_have_parity = true;
			return 0;
		}
		if (!strcmp(key, "flow_control")) {
			uint8_t parsed_nibble;

			if (ctx->serial_have_flow)

				return yparse_schema_error("serial config",
							   "duplicate field 'flow_control'");
			if (obmf_parse_serial_flow_nibble(value, &parsed_nibble))

				return yparse_schema_error("serial config",
							   "flow_control must be none, xon_xoff, rts_cts, or dtr_dsr");
			ctx->serial.line_control = (ctx->serial.line_control & 0x0f) |
						   parsed_nibble;
			ctx->serial_have_flow = true;
			return 0;
		}
		break;
	case OBMF_CH_TYPE_GPIO:
		if (!strcmp(key, "gpio_count")) {
			if (ctx->gpio_have_ngpio)

				return yparse_schema_error("gpio config",
							   "duplicate field 'gpio_count'");
			if (yparse_parse_decimal(value, OBMF_GPIO_MAX_COUNT, &parsed_value))
				return yparse_schema_error("gpio config",
							   "gpio_count must be at most 4096");
			if (parsed_value == 0)
				return yparse_schema_error("gpio config",
							   "gpio_count must be at least 1");
			free(ctx->gpio_pins);
			ctx->gpio_pins = calloc(parsed_value, sizeof(*ctx->gpio_pins));
			if (!ctx->gpio_pins)
				return -ENOMEM;
			ctx->gpio_ngpio = (unsigned)parsed_value;
			ctx->gpio_pins_cap = (unsigned)parsed_value;
			ctx->gpio_have_ngpio = true;
			return 0;
		}
		break;
	default:
		break;
	}
	fprintf(stderr, "error: YAML channel %u config: unknown field '%s'\n", ctx->cur_ch, key);
	return -EINVAL;
}

/* Apply one I2C control scalar. */

static int yparse_apply_control_scalar(struct yparse_ctx *ctx, const char *key, const char *value)
{
	struct obmf_channel *channel = &ctx->cfg->channels[ctx->cur_ch];
	bool parsed_bool;

	if (!strcmp(key, "auto_bus_recovery_enable")) {
		if (ctx->control_have_auto_recovery)
			return yparse_schema_error("control",
						   "duplicate field 'auto_bus_recovery_enable'");
		if (obmf_parse_bool(value, &parsed_bool))
			return -EINVAL;
		channel->specific_control = parsed_bool ? OBMF_I2C_CTL_AUTO_BUS_RECOVERY_ENABLE : 0;
		channel->specific_control_known = true;
		ctx->control_have_auto_recovery = true;
		return 0;
	}
	fprintf(stderr, "error: YAML channel %u control: unknown field '%s'\n", ctx->cur_ch, key);
	return -EINVAL;
}

/* Apply one device scalar (all optional; name is read-write, the rest are kept for display). */

static int yparse_apply_device_scalar(struct yparse_ctx *ctx, const char *key, const char *value)
{
	struct obmf_device_info *device = &ctx->cfg->device;
	unsigned long parsed_value;
	unsigned long parsed_minor;
	bool parsed_bool;
	char *end;

	if (!strcmp(key, "name")) {
		size_t name_len;

		if (ctx->dev_have_name)
			return yparse_schema_error("device", "duplicate field 'name'");
		name_len = strlen(value);
		if (name_len > OBMF_DEVICE_NAME_LEN - 1)
			return yparse_schema_error("device", "name must be at most 31 bytes");
		memset(device->name, 0, sizeof(device->name));
		memcpy(device->name, value, name_len);
		ctx->dev_have_name = true;
		return 0;
	}
	if (!strcmp(key, "obmf_version")) {
		if (ctx->dev_have_version)
			return yparse_schema_error("device", "duplicate field 'obmf_version'");
		parsed_value = strtoul(value, &end, 10);
		if (end == value || *end != '.' || end[1] < '0' || end[1] > '9' ||
		    parsed_value > 99)
			return yparse_schema_error("device", "obmf_version must look like 1.0");
		parsed_minor = strtoul(end + 1, &end, 10);
		if (*end != '\0' || parsed_minor > 99)
			return yparse_schema_error("device", "obmf_version must look like 1.0");
		device->version_major_bcd =
			(uint8_t)(((parsed_value / 10) << 4) | (parsed_value % 10));
		device->version_minor_bcd =
			(uint8_t)(((parsed_minor / 10) << 4) | (parsed_minor % 10));
		ctx->dev_have_version = true;
		return 0;
	}
	if (!strcmp(key, "vendor_id")) {
		if (ctx->dev_have_vendor_id)
			return yparse_schema_error("device", "duplicate field 'vendor_id'");
		if (yparse_parse_decimal(value, 0xffff, &parsed_value))
			return yparse_schema_error("device", "vendor_id must be 0–65535");
		device->vendor_id = (uint16_t)parsed_value;
		ctx->dev_have_vendor_id = true;
		return 0;
	}
	if (!strcmp(key, "device_id")) {
		if (ctx->dev_have_device_id)
			return yparse_schema_error("device", "duplicate field 'device_id'");
		if (yparse_parse_decimal(value, 0xffff, &parsed_value))
			return yparse_schema_error("device", "device_id must be 0–65535");
		device->device_id = (uint16_t)parsed_value;
		ctx->dev_have_device_id = true;
		return 0;
	}
	if (!strcmp(key, "num_channels")) {
		if (ctx->dev_have_num_channels)
			return yparse_schema_error("device", "duplicate field 'num_channels'");
		if (yparse_parse_decimal(value, OBMF_MAX_CHANNELS - 1, &parsed_value))
			return -EINVAL;
		device->num_channels = (uint8_t)parsed_value;
		ctx->dev_have_num_channels = true;
		return 0;
	}
	if (!strcmp(key, "manuf_config_lock_supported")) {
		if (ctx->dev_have_lock_supported)
			return yparse_schema_error("device",
						   "duplicate field 'manuf_config_lock_supported'");
		if (obmf_parse_bool(value, &parsed_bool))
			return -EINVAL;
		if (parsed_bool)
			device->config_status |= OBMF_CFGSTAT_LOCK_SUPPORTED;
		else
			device->config_status &= (uint16_t)~OBMF_CFGSTAT_LOCK_SUPPORTED;
		ctx->dev_have_lock_supported = true;
		return 0;
	}
	if (!strcmp(key, "manuf_config_locked")) {
		if (ctx->dev_have_locked)
			return yparse_schema_error("device",
						   "duplicate field 'manuf_config_locked'");
		if (obmf_parse_bool(value, &parsed_bool))
			return -EINVAL;
		if (parsed_bool)
			device->config_status |= OBMF_CFGSTAT_LOCKED;
		else
			device->config_status &= (uint16_t)~OBMF_CFGSTAT_LOCKED;
		ctx->dev_have_locked = true;
		return 0;
	}
	if (!strcmp(key, "commit_lock")) {
		if (ctx->dev_have_commit_lock)
			return yparse_schema_error("device", "duplicate field 'commit_lock'");
		if (obmf_parse_bool(value, &parsed_bool))
			return -EINVAL;
		ctx->cfg->commit_lock = parsed_bool;
		ctx->dev_have_commit_lock = true;
		return 0;
	}
	if (!strcmp(key, "lock_request")) {
		if (ctx->dev_have_lock_request)
			return yparse_schema_error("device", "duplicate field 'lock_request'");
		if (obmf_parse_bool(value, &parsed_bool))
			return -EINVAL;
		device->lock_request = parsed_bool;
		ctx->dev_have_lock_request = true;
		return 0;
	}
	fprintf(stderr, "error: YAML device: unknown field '%s'\n", key);
	return -EINVAL;
}

/*
 * usb_id of a vendor_config: the USB VID:PID of the hub the block is for. It is only compared
 * with the connected hub (see main()), and is never sent to the device.
 */

static int yparse_apply_vendor_usb_id(struct yparse_ctx *ctx, const char *value)
{
	if (ctx->vendor_have_usb_id)
		return yparse_schema_error("vendor_config", "duplicate field 'usb_id'");
	if (obmf_parse_usb_id(value, &ctx->cfg->vendor.usb_id))
		return yparse_schema_error("vendor_config", "usb_id must look like 0x1234:0x5678");
	ctx->vendor_have_usb_id = true;
	return 0;
}

/* data_hex of a vendor_config: the bytes written to the Channel 0 vendor region. */

static int yparse_apply_vendor_data(struct yparse_ctx *ctx, const char *value)
{
	struct obmf_vendor_config *vendor = &ctx->cfg->vendor;
	int ret;

	if (ctx->vendor_have_data)
		return yparse_schema_error("vendor_config", "duplicate field 'data_hex'");
	ret = obmf_parse_hex_bytes(value, vendor->data, sizeof(vendor->data), &vendor->len);
	if (ret == -ERANGE)
		return yparse_schema_error("vendor_config", "data_hex is longer than 1024 bytes");
	if (ret)
		return yparse_schema_error("vendor_config",
					   "data_hex must be hex bytes (even number of digits, spaces or line breaks allowed between bytes)");
	ctx->vendor_have_data = true;
	return 0;
}

/* Apply one vendor_config scalar: usb_id (the match key) or data_hex (the payload). */

static int yparse_apply_vendor_scalar(struct yparse_ctx *ctx, const char *key, const char *value)
{
	if (!strcmp(key, "usb_id"))
		return yparse_apply_vendor_usb_id(ctx, value);
	if (!strcmp(key, "data_hex"))
		return yparse_apply_vendor_data(ctx, value);
	fprintf(stderr, "error: YAML vendor_config: unknown field '%s'\n", key);
	return -EINVAL;
}

/* Apply channel scalar (type, enabled, name, device_role, lock_request). */

static int yparse_apply_channel_scalar(struct yparse_ctx *ctx, const char *key, const char *value)
{
	struct obmf_channel *channel = &ctx->cfg->channels[ctx->cur_ch];
	uint8_t parsed_channel_type;
	uint8_t parsed_role;
	bool parsed_bool;

	if (!strcmp(key, "type")) {
		if (ctx->ch_have_type)
			return yparse_schema_error("channel", "duplicate field 'type'");
		if (obmf_parse_channel_type(value, &parsed_channel_type))
			return -EINVAL;
		if (obmf_channel_type_is_reserved(parsed_channel_type))
			return yparse_schema_error("channel", "type is reserved (0x0D–0xF7)");
		if (!obmf_channel_type_supported(parsed_channel_type))
			return yparse_schema_error("channel",
						   "type must be gpio, serial, or i2c_controller");
		channel->ch_type = parsed_channel_type;
		ctx->ch_have_type = true;
		return 0;
	}
	if (!strcmp(key, "enabled")) {
		if (ctx->ch_have_enabled)
			return yparse_schema_error("channel", "duplicate field 'enabled'");
		if (obmf_parse_bool(value, &parsed_bool))
			return -EINVAL;
		channel->enabled = parsed_bool;
		ctx->ch_have_enabled = true;
		return 0;
	}
	if (!strcmp(key, "name")) {
		size_t name_len;

		if (ctx->ch_have_name)
			return yparse_schema_error("channel", "duplicate field 'name'");
		name_len = strlen(value);
		if (name_len == 0 || name_len > OBMF_CH_NAME_LEN)
			return yparse_schema_error("channel", "name must be 1–16 bytes");
		memset(channel->name, 0, sizeof(channel->name));
		memcpy(channel->name, value, name_len);
		ctx->ch_have_name = true;
		return 0;
	}
	if (!strcmp(key, "device_role")) {
		if (ctx->ch_have_device_role)
			return yparse_schema_error("channel", "duplicate field 'device_role'");
		if (obmf_parse_role(value, &parsed_role))
			return yparse_schema_error("channel",
						   "device_role must be producer, consumer, or symmetric");
		channel->device_role = parsed_role;
		ctx->ch_have_device_role = true;
		return 0;
	}
	if (!strcmp(key, "configuration_locked")) {
		if (ctx->ch_have_configuration_locked)
			return yparse_schema_error("channel",
						   "duplicate field 'configuration_locked'");
		if (obmf_parse_bool(value, &parsed_bool))
			return -EINVAL;
		if (parsed_bool)
			channel->ch_status |= OBMF_CHSTAT_CONFIG_LOCKED;
		else
			channel->ch_status &= (uint16_t)~OBMF_CHSTAT_CONFIG_LOCKED;
		ctx->ch_have_configuration_locked = true;
		return 0;
	}
	if (!strcmp(key, "lock_request")) {
		if (ctx->ch_have_lock_request)
			return yparse_schema_error("channel", "duplicate field 'lock_request'");
		if (obmf_parse_bool(value, &parsed_bool))
			return -EINVAL;
		channel->lock_request = parsed_bool;
		ctx->ch_have_lock_request = true;
		return 0;
	}
	fprintf(stderr, "error: YAML channel %u: unknown field '%s'\n", ctx->cur_ch, key);
	return -EINVAL;
}

/* Apply root scalar (schema_version, protocol). */

static int yparse_apply_root_scalar(struct yparse_ctx *ctx, const char *value)
{
	unsigned long parsed_value;

	if (!strcmp(ctx->pending_key, "schema_version")) {
		if (ctx->have_schema_version)
			return yparse_schema_error("root", "duplicate field 'schema_version'");
		if (yparse_parse_decimal(value, UINT32_MAX, &parsed_value))
			return -EINVAL;
		if (parsed_value != OBMF_YAML_SCHEMA_VERSION)
			return -EINVAL;
		ctx->cfg->schema_version = (unsigned)parsed_value;
		ctx->have_schema_version = true;
		return 0;
	}
	if (!strcmp(ctx->pending_key, "protocol")) {
		if (ctx->have_protocol)
			return yparse_schema_error("root", "duplicate field 'protocol'");
		if (strcmp(value, "obmf-icp"))
			return yparse_schema_error("root", "protocol must be 'obmf-icp'");
		ctx->have_protocol = true;
		return 0;
	}

	return yparse_schema_error("root", "unknown field");
}

/* YAML map-start state machine (device/channels/config/pins descent). */

static int yparse_on_map_start(struct yparse_ctx *ctx)
{
	if (ctx->section == YPARSE_ROOT && !strcmp(ctx->pending_key, "device")) {
		if (ctx->have_device)
			return yparse_schema_error("root", "duplicate field 'device'");
		ctx->have_device = true;
		ctx->section = YPARSE_DEVICE;
		return 0;
	}
	if (ctx->section == YPARSE_ROOT && !strcmp(ctx->pending_key, "channels")) {
		ctx->section = YPARSE_CHANNELS;
		return 0;
	}
	if (ctx->section == YPARSE_CHANNELS) {
		unsigned long parsed_channel_id;

		if (yparse_parse_decimal(ctx->pending_key, OBMF_MAX_CHANNELS - 1,
					 &parsed_channel_id))
			return -EINVAL;
		if (parsed_channel_id == 0) {
			fprintf(stderr,
				"error: YAML channels: channel 0 is reserved; use the 'device' block\n");
			return -EINVAL;
		}
		if (ctx->cfg->channels[parsed_channel_id].present) {
			fprintf(stderr, "error: YAML channels: duplicate channel id %lu\n",
				parsed_channel_id);
			return -EINVAL;
		}
		ctx->cur_ch = (unsigned)parsed_channel_id;
		memset(&ctx->cfg->channels[ctx->cur_ch], 0,
		       sizeof(ctx->cfg->channels[ctx->cur_ch]));
		ctx->cfg->channels[ctx->cur_ch].present = true;
		ctx->cfg->channels[ctx->cur_ch].ch_id = (uint8_t)parsed_channel_id;

		yparse_reset_config_fields(ctx);

		yparse_reset_channel_fields(ctx);
		ctx->section = YPARSE_CHANNEL;
		return 0;
	}
	if (ctx->section == YPARSE_CHANNEL && !strcmp(ctx->pending_key, "config")) {
		if (!ctx->ch_have_type)
			return yparse_schema_error("channel", "type must appear before config");
		ctx->section = YPARSE_CONFIG;
		return 0;
	}
	if (ctx->section == YPARSE_CHANNEL && !strcmp(ctx->pending_key, "control")) {
		if (!ctx->ch_have_type)
			return yparse_schema_error("channel", "type must appear before control");
		if (ctx->cfg->channels[ctx->cur_ch].ch_type != OBMF_CH_TYPE_I2C_CONTROLLER)
			return yparse_schema_error("channel",
						   "control is only allowed on i2c_controller channels");
		if (ctx->ch_have_control)
			return yparse_schema_error("channel", "duplicate field 'control'");
		ctx->ch_have_control = true;
		ctx->section = YPARSE_CONTROL;
		return 0;
	}
	if (ctx->section == YPARSE_CONFIG && !strcmp(ctx->pending_key, "pins")) {
		if (!ctx->gpio_have_ngpio)
			return yparse_schema_error("gpio config",
						   "gpio_count must appear before pins");
		if (ctx->gpio_have_pins_map)
			return yparse_schema_error("gpio config", "duplicate field 'pins'");
		ctx->gpio_have_pins_map = true;
		gpio_pins_seen_clear(ctx);
		ctx->section = YPARSE_GPIO_PINS;
		return 0;
	}
	if (ctx->section == YPARSE_GPIO_PINS) {
		unsigned long parsed_pin_index;

		if (yparse_parse_decimal(ctx->pending_key, ctx->gpio_ngpio - 1, &parsed_pin_index))
			return -EINVAL;
		if (gpio_pins_seen_test(ctx, (unsigned int)parsed_pin_index)) {
			fprintf(stderr, "error: YAML channel %u: duplicate GPIO pin %lu\n",
				ctx->cur_ch, parsed_pin_index);
			return -EINVAL;
		}
		ctx->cur_pin = (unsigned)parsed_pin_index;
		memset(&ctx->gpio_pin, 0, sizeof(ctx->gpio_pin));
		ctx->gpio_pin_fields = 0;
		ctx->section = YPARSE_GPIO_PIN;
		return 0;
	}
	if (ctx->section == YPARSE_DEVICE && !strcmp(ctx->pending_key, "vendor_config")) {
		if (ctx->dev_have_vendor_config)
			return yparse_schema_error("device", "duplicate field 'vendor_config'");
		ctx->dev_have_vendor_config = true;
		ctx->cfg->vendor.present = true;
		ctx->section = YPARSE_VENDOR;
		return 0;
	}
	return -EINVAL;
}

/* YAML map-end validation and wire blob finalization. */

static int yparse_on_map_end(struct yparse_ctx *ctx)
{
	int ret;

	if (ctx->section == YPARSE_GPIO_PIN) {
		ret = yparse_validate_gpio_pin_fields(ctx);
		if (ret)
			return ret;
		if (ctx->gpio_pins)
			memcpy(&ctx->gpio_pins[ctx->cur_pin], &ctx->gpio_pin,
			       sizeof(ctx->gpio_pin));
		gpio_pins_seen_mark(ctx, ctx->cur_pin);
		ctx->section = YPARSE_GPIO_PINS;
		return 0;
	}
	if (ctx->section == YPARSE_GPIO_PINS) {
		ctx->section = YPARSE_CONFIG;
		return 0;
	}
	if (ctx->section == YPARSE_CONFIG) {
		ret = yparse_finish_config(ctx);
		if (ret)
			return ret;
		ctx->ch_have_config = true;
		ctx->section = YPARSE_CHANNEL;
		return 0;
	}
	if (ctx->section == YPARSE_CONTROL) {
		ctx->section = YPARSE_CHANNEL;
		return 0;
	}
	if (ctx->section == YPARSE_CHANNEL) {
		ret = yparse_validate_channel_map(ctx);
		if (ret)
			return ret;
		ctx->section = YPARSE_CHANNELS;
		return 0;
	}
	if (ctx->section == YPARSE_CHANNELS) {
		ctx->section = YPARSE_ROOT;
		return 0;
	}
	if (ctx->section == YPARSE_VENDOR) {
		if (!ctx->vendor_have_usb_id)
			return yparse_schema_error("vendor_config",
						   "missing required field 'usb_id'");
		if (!ctx->vendor_have_data)
			return yparse_schema_error("vendor_config",
						   "missing required field 'data_hex'");
		if (obmf_validate_vendor_config(&ctx->cfg->vendor))
			return yparse_schema_error("vendor_config", "invalid");
		ctx->section = YPARSE_DEVICE;
		return 0;
	}
	if (ctx->section == YPARSE_DEVICE) {
		ctx->section = YPARSE_ROOT;
		return 0;
	}
	if (ctx->section == YPARSE_ROOT)
		return yparse_validate_root_map(ctx);
	return -EINVAL;
}

/* Dispatch scalar as key or value per parse section. */

static int yparse_on_scalar(struct yparse_ctx *ctx, const char *value)
{
	int ret;

	if (ctx->expect_key) {
		size_t key_len = strlen(value);

		/* A longer key would be cut short and could parse as a different number. */
		if (key_len >= sizeof(ctx->pending_key)) {
			fprintf(stderr, "error: YAML key is longer than %zu characters\n",
				sizeof(ctx->pending_key) - 1);
			return -EINVAL;
		}
		memcpy(ctx->pending_key, value, key_len + 1);
		ctx->expect_key = false;
		return 0;
	}

	switch (ctx->section) {
	case YPARSE_ROOT:
		ret = yparse_apply_root_scalar(ctx, value);
		break;
	case YPARSE_DEVICE:
		ret = yparse_apply_device_scalar(ctx, ctx->pending_key, value);
		break;
	case YPARSE_VENDOR:
		ret = yparse_apply_vendor_scalar(ctx, ctx->pending_key, value);
		break;
	case YPARSE_CHANNEL:
		ret = yparse_apply_channel_scalar(ctx, ctx->pending_key, value);
		break;
	case YPARSE_CONFIG:
		ret = yparse_apply_config_scalar(ctx, ctx->pending_key, value);
		break;
	case YPARSE_CONTROL:
		ret = yparse_apply_control_scalar(ctx, ctx->pending_key, value);
		break;
	case YPARSE_GPIO_PIN:
		ret = yparse_apply_gpio_pin_field(ctx, ctx->pending_key, value);
		break;
	default:
		ret = -EINVAL;
		break;
	}
	ctx->expect_key = true;
	return ret;
}

/*
 * Strictly parse YAML into cfg; only supported channel types may be listed.
 * Frees cfg on failure. Returns negative errno or -EINVAL.
 */

int obmf_config_read_yaml(struct obmf_config *cfg, const char *path)
{
	FILE *yaml_file;
	yaml_parser_t parser;
	yaml_event_t event;
	struct yparse_ctx ctx;
	bool done = false;
	int ret = -EINVAL;

	if (!cfg || !path)
		return -EINVAL;

	obmf_config_init(cfg);
	memset(&ctx, 0, sizeof(ctx));
	ctx.cfg = cfg;
	ctx.section = YPARSE_ROOT;
	ctx.expect_key = true;

	yaml_file = fopen(path, "r");
	if (!yaml_file)
		return -errno;

	if (!yaml_parser_initialize(&parser)) {
		fclose(yaml_file);
		return -ENOMEM;
	}
	yaml_parser_set_input_file(&parser, yaml_file);

	while (!done) {
		if (!yaml_parser_parse(&parser, &event)) {
			yparse_yaml_error(&parser, "parse failed");
			ret = -EINVAL;
			goto done;
		}

		switch (event.type) {
		case YAML_STREAM_START_EVENT:
		case YAML_DOCUMENT_START_EVENT:
		case YAML_DOCUMENT_END_EVENT:
		case YAML_STREAM_END_EVENT:
			break;
		case YAML_MAPPING_START_EVENT:
			if (!ctx.expect_key) {
				ret = yparse_on_map_start(&ctx);
				if (ret)
					goto event_fail;
				ctx.expect_key = true;
			}
			break;
		case YAML_MAPPING_END_EVENT:
			ret = yparse_on_map_end(&ctx);
			if (ret)
				goto event_fail;
			ctx.expect_key = true;
			break;
		case YAML_SCALAR_EVENT: {
			const char *value = (const char *)event.data.scalar.value;

			/* A double-quoted "\0" puts a NUL inside the scalar. Every parser below
			 * sees a C string and would silently use only the part before it.
			 */
			if (strlen(value) != event.data.scalar.length) {
				fprintf(stderr,
					"error: YAML: a value or key contains an embedded NUL character (\\0), which is not allowed\n");
				ret = -EINVAL;
				goto event_fail;
			}
			ret = yparse_on_scalar(&ctx, value);
			if (ret)
				goto event_fail;
			break;
		}
		case YAML_SEQUENCE_START_EVENT:
		case YAML_SEQUENCE_END_EVENT:
			ret = -EINVAL;
			goto event_fail;
		case YAML_ALIAS_EVENT:
			/* An alias would be skipped silently, bypassing the duplicate-field checks.
			 */
			fprintf(stderr,
				"error: YAML aliases (*name) are not supported (line %zu)\n",
				event.start_mark.line + 1);
			yaml_event_delete(&event);
			ret = -EINVAL;
			goto done;
		default:
			break;
		}

		if (event.type == YAML_STREAM_END_EVENT)
			done = true;
		yaml_event_delete(&event);
		continue;

event_fail:
		yaml_event_delete(&event);
		if (!ret)
			ret = -EINVAL;

		yparse_yaml_error(&parser, NULL);
		goto done;
	}

	/* An empty or comment-only file has no document, so the root map never closed. */
	ret = yparse_validate_root_map(&ctx);
	if (ret)
		goto done;

	ret = 0;

done:
	free(ctx.gpio_pins);
	yaml_parser_delete(&parser);
	fclose(yaml_file);
	if (ret)

		obmf_config_free(cfg);
	return ret;
}
