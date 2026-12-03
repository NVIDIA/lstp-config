/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#define _DEFAULT_SOURCE

#include "lstp_config.h"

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

void lstp_config_init(struct lstp_config *cfg)
{
	if (!cfg)
		return;
	memset(cfg, 0, sizeof(*cfg));
	cfg->schema_version = LSTP_YAML_SCHEMA_VERSION;
}

/* free() each channel config blob. */

void lstp_config_free(struct lstp_config *cfg)
{
	unsigned int i;

	if (!cfg)
		return;
	for (i = 0; i < LSTP_MAX_CHANNELS; i++) {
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

static int emit_u16_field(yaml_emitter_t *emitter, const char *name, uint16_t value)
{
	char value_buf[32];

	snprintf(value_buf, sizeof(value_buf), "%u", value);
	if (y_scalar(emitter, name) || y_scalar(emitter, value_buf))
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

static int emit_typed_config_size_error(const struct lstp_channel *channel, size_t expected_len)
{
	fprintf(stderr,
		"error: YAML emit channel %u (%s): truncated config blob (%zu bytes, expected %zu)\n",
		channel->ch_id, lstp_channel_type_str(channel->ch_type), channel->config_len,
		expected_len);
	return -1;
}

static int emit_spi_config(yaml_emitter_t *emitter, const struct lstp_channel *channel)
{
	const struct lstp_spi_config_wire *spi_wire;
	char value_buf[32];

	if (channel->config_len < sizeof(*spi_wire))
		return emit_typed_config_size_error(channel, sizeof(*spi_wire));

	spi_wire = (const struct lstp_spi_config_wire *)channel->config;
	snprintf(value_buf, sizeof(value_buf), "%u", spi_wire->num_devices);
	if (y_scalar(emitter, "num_devices") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u",
		 lstp_le32((const uint8_t *)&spi_wire->clock_speed));
	if (y_scalar(emitter, "clock_speed_hz") || y_scalar(emitter, value_buf))
		return -1;
	if (emit_u16_field(emitter, "output_drive_strength_ma",
			   lstp_le16((const uint8_t *)&spi_wire->output_drive_strength)))
		return -1;
	if (emit_u16_field(emitter, "slew_rate", lstp_le16((const uint8_t *)&spi_wire->slew_rate)))
		return -1;
	if (emit_u16_field(emitter, "input_debounce_us",
			   lstp_le16((const uint8_t *)&spi_wire->input_debounce_time)))
		return -1;
	if (emit_u16_field(emitter, "glitch_filter_width_ns",
			   lstp_le16((const uint8_t *)&spi_wire->glitch_filter_width)))
		return -1;
	return 0;
}

static int emit_i2c_config(yaml_emitter_t *emitter, const struct lstp_channel *channel)
{
	const struct lstp_i2c_config_wire *i2c_wire;

	if (channel->config_len < sizeof(*i2c_wire))
		return emit_typed_config_size_error(channel, sizeof(*i2c_wire));

	i2c_wire = (const struct lstp_i2c_config_wire *)channel->config;
	if (y_scalar(emitter, "speed") || y_scalar(emitter, lstp_i2c_speed_str(i2c_wire->speed)))
		return -1;
	if (emit_u16_field(emitter, "output_drive_strength_ma",
			   lstp_le16((const uint8_t *)&i2c_wire->output_drive_strength)))
		return -1;
	if (emit_u16_field(emitter, "slew_rate", lstp_le16((const uint8_t *)&i2c_wire->slew_rate)))
		return -1;
	if (emit_u16_field(emitter, "input_debounce_us",
			   lstp_le16((const uint8_t *)&i2c_wire->input_debounce_time)))
		return -1;
	if (emit_u16_field(emitter, "glitch_filter_width_ns",
			   lstp_le16((const uint8_t *)&i2c_wire->glitch_filter_width)))
		return -1;
	if (emit_u8_field(emitter, "bus_low_timeout_ms", i2c_wire->bus_low_timeout))
		return -1;
	if (emit_u8_field(emitter, "bus_arbitration_retries", i2c_wire->bus_arbitration_retries))
		return -1;
	return 0;
}

static int emit_uart_config(yaml_emitter_t *emitter, const struct lstp_channel *channel)
{
	char value_buf[32];
	const struct lstp_uart_config_wire *uart_wire;

	if (channel->config_len < sizeof(*uart_wire))
		return emit_typed_config_size_error(channel, sizeof(*uart_wire));

	uart_wire = (const struct lstp_uart_config_wire *)channel->config;
	snprintf(value_buf, sizeof(value_buf), "%u", lstp_le32((const uint8_t *)&uart_wire->speed));
	if (y_scalar(emitter, "baud_rate") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u", uart_wire->data_bits);
	if (y_scalar(emitter, "data_bits") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u", uart_wire->stop_bits);
	if (y_scalar(emitter, "stop_bits") || y_scalar(emitter, value_buf))
		return -1;
	if (y_scalar(emitter, "parity") ||
	    y_scalar(emitter, lstp_uart_parity_str(uart_wire->parity_flow)))
		return -1;
	if (y_scalar(emitter, "flow_control") ||
	    y_scalar(emitter, lstp_uart_flow_str(uart_wire->parity_flow)))
		return -1;
	if (emit_u16_field(emitter, "output_drive_strength_ma",
			   lstp_le16((const uint8_t *)&uart_wire->output_drive_strength)))
		return -1;
	if (emit_u16_field(emitter, "slew_rate", lstp_le16((const uint8_t *)&uart_wire->slew_rate)))
		return -1;
	if (emit_u16_field(emitter, "input_debounce_us",
			   lstp_le16((const uint8_t *)&uart_wire->input_debounce_time)))
		return -1;
	if (emit_u16_field(emitter, "glitch_filter_width_ns",
			   lstp_le16((const uint8_t *)&uart_wire->glitch_filter_width)))
		return -1;
	return 0;
}

/* Emit one GPIO pin map from wire struct. */

static int emit_gpio_pin(yaml_emitter_t *emitter, const struct lstp_gpio_pin_wire *pin)
{
	char value_buf[32];
	char pin_name[LSTP_GPIO_PIN_NAME_LEN + 1];
	const struct lstp_gpio_pin_config_wire *pin_config = &pin->config;

	if (y_map_start(emitter) != 0)
		return -1;
	lstp_copy_name(pin_name, sizeof(pin_name), pin->pin_name, sizeof(pin->pin_name));
	if (y_scalar(emitter, "name") || y_scalar(emitter, pin_name))
		return -1;
	if (y_scalar(emitter, "direction") ||
	    y_scalar(emitter, lstp_gpio_direction_str(pin_config->direction)))
		return -1;
	if (y_scalar(emitter, "default_output") ||
	    y_scalar(emitter, lstp_gpio_level_str(pin_config->default_output)))
		return -1;
	if (y_scalar(emitter, "output_drive") ||
	    y_scalar(emitter, lstp_gpio_drive_str(pin_config->output_drive_config)))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%s",
		 pin_config->output_persist_state ? "true" : "false");
	if (y_scalar(emitter, "output_persist_state") || y_scalar(emitter, value_buf))
		return -1;
	if (y_scalar(emitter, "bias") ||
	    y_scalar(emitter, lstp_gpio_bias_str(pin_config->bias_pull_config)))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u",
		 lstp_le16((const uint8_t *)&pin_config->bias_pull_strength) * 16u);
	if (y_scalar(emitter, "bias_pull_strength_ohm") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u",
		 lstp_le16((const uint8_t *)&pin_config->output_drive_strength));
	if (y_scalar(emitter, "output_drive_strength_ma") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u",
		 lstp_le16((const uint8_t *)&pin_config->slew_rate));
	if (y_scalar(emitter, "slew_rate") || y_scalar(emitter, value_buf))
		return -1;
	snprintf(value_buf, sizeof(value_buf), "%u",
		 lstp_le16((const uint8_t *)&pin_config->input_debounce_time));
	if (y_scalar(emitter, "input_debounce_us") || y_scalar(emitter, value_buf))
		return -1;
	if (y_scalar(emitter, "led_support") ||
	    y_scalar(emitter, lstp_gpio_led_support_str(pin_config->led_support)))
		return -1;

	return y_map_end(emitter);
}

/* Emit ngpio and flattened pins map (may span multiple wire blocks). */

static int emit_gpio_config(yaml_emitter_t *emitter, const struct lstp_channel *channel)
{
	unsigned int pin_idx = 0;
	unsigned int total_ngpio = 0;
	size_t config_offset = 0;
	char value_buf[16];

	if (channel->config_len < 1)
		return 0;

	/* GPIO config may be split across multiple wire blocks; sum pin counts first. */
	while (config_offset < channel->config_len) {
		uint8_t ngpio = channel->config[config_offset];
		size_t block_len = 1 + (size_t)ngpio * sizeof(struct lstp_gpio_pin_wire);

		if (config_offset + block_len > channel->config_len)
			break;

		total_ngpio += ngpio;
		config_offset += block_len;
	}

	snprintf(value_buf, sizeof(value_buf), "%u", total_ngpio);
	if (y_scalar(emitter, "ngpio") || y_scalar(emitter, value_buf))
		return -1;

	config_offset = 0;
	if (y_scalar(emitter, "pins") || y_map_start(emitter) != 0)
		return -1;

	while (config_offset < channel->config_len) {
		uint8_t ngpio = channel->config[config_offset];
		size_t block_len = 1 + (size_t)ngpio * sizeof(struct lstp_gpio_pin_wire);
		const struct lstp_gpio_pin_wire *pins;
		unsigned int pin;

		if (config_offset + block_len > channel->config_len)
			break;

		pins = (const struct lstp_gpio_pin_wire *)(channel->config + config_offset + 1);
		for (pin = 0; pin < ngpio; pin++) {
			snprintf(value_buf, sizeof(value_buf), "%u", pin_idx++);
			if (y_scalar(emitter, value_buf) || emit_gpio_pin(emitter, &pins[pin]))
				return -1;
		}
		config_offset += block_len;
	}

	return y_map_end(emitter);
}

/* Emit type-specific config map for one channel. */

static int emit_channel_config(yaml_emitter_t *emitter, const struct lstp_channel *channel)
{
	char value_buf[32];

	if (y_map_start(emitter) != 0)
		return -1;

	switch (channel->ch_type) {
	case 0x00:
		if (channel->config_len >= 2) {
			snprintf(value_buf, sizeof(value_buf), "%u", channel->config[0]);
			if (y_scalar(emitter, "lstp_version") || y_scalar(emitter, value_buf))
				return -1;
			snprintf(value_buf, sizeof(value_buf), "%u", channel->config[1]);
			if (y_scalar(emitter, "num_channels") || y_scalar(emitter, value_buf))
				return -1;
		}
		break;
	case 0x01:
		if (emit_spi_config(emitter, channel))
			return -1;
		break;
	case 0x02:
		if (emit_gpio_config(emitter, channel))
			return -1;
		break;
	case 0x03:
		if (emit_i2c_config(emitter, channel))
			return -1;
		break;
	case 0x04:
		if (emit_uart_config(emitter, channel))
			return -1;
		break;
	default:
		break;
	}

	return y_map_end(emitter);
}

/* Emit one channels.N entry. */

static int emit_channel(yaml_emitter_t *emitter, const struct lstp_channel *channel)
{
	char channel_id_buf[16];

	snprintf(channel_id_buf, sizeof(channel_id_buf), "%u", channel->ch_id);
	if (y_scalar(emitter, channel_id_buf) || y_map_start(emitter))
		return -1;
	if (y_scalar(emitter, "type") || y_scalar(emitter, lstp_channel_type_str(channel->ch_type)))
		return -1;
	if (y_scalar(emitter, "enabled") || y_scalar(emitter, channel->enabled ? "true" : "false"))
		return -1;
	if (y_scalar(emitter, "name") || y_scalar(emitter, channel->name))
		return -1;
	if (channel->ch_id == 0) {
		if (y_scalar(emitter, "lock_state") ||
		    y_scalar(emitter, channel->lock_known ?
					      lstp_config_mode_str(channel->config_mode) :
					      "unknown"))
			return -1;
	}
	if (y_scalar(emitter, "config") || emit_channel_config(emitter, channel))
		return -1;

	return y_map_end(emitter);
}

/* Write cfg to YAML file; creates/overwrites path. */

int lstp_config_write_yaml(const struct lstp_config *cfg, const char *path)
{
	FILE *yaml_file;
	yaml_emitter_t emitter;
	yaml_event_t event;
	char schema_version_buf[16];
	unsigned int channel_index;
	int ret = -1;

	if (!cfg || !path)
		return -EINVAL;

	lstp_config_debug("write_yaml: opening %s\n", path);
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
	if (y_scalar(&emitter, "channels") || y_map_start(&emitter))
		goto done;

	for (channel_index = 0; channel_index < LSTP_MAX_CHANNELS; channel_index++) {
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
		lstp_restore_file_to_invoker(fileno(yaml_file), path);
	fclose(yaml_file);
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

static int yparse_parse_u16_field(const char *where, const char *field, const char *value,
				  uint16_t *out)
{
	unsigned long parsed_value;

	if (yparse_parse_decimal(value, LSTP_GPIO_WIRE_U16_MAX, &parsed_value)) {
		char msg[128];

		snprintf(msg, sizeof(msg), "%s must fit in uint16", field);
		return yparse_schema_error(where, msg);
	}
	*out = (uint16_t)parsed_value;
	return 0;
}

static int yparse_parse_i2c_bus_limit(const char *where, const char *field, const char *value,
				      uint8_t *out)
{
	unsigned long parsed_value;

	if (yparse_parse_decimal(value, LSTP_I2C_BUS_LIMIT_MAX, &parsed_value)) {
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
	ctx->ch_have_lock_state = false;
	ctx->ch_have_config = false;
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
		{ YPARSE_GPIO_PIN_FIELD_LED_SUPPORT, "led_support" },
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

/* Validate required channel keys; ch0 must be management. */

static int yparse_validate_channel_map(struct yparse_ctx *ctx)
{
	struct lstp_channel *channel = &ctx->cfg->channels[ctx->cur_ch];

	if (!ctx->ch_have_type)
		return yparse_missing_field(ctx->cur_ch, "type");
	if (!ctx->ch_have_enabled)
		return yparse_missing_field(ctx->cur_ch, "enabled");
	if (!ctx->ch_have_name)
		return yparse_missing_field(ctx->cur_ch, "name");
	if (!ctx->ch_have_config)
		return yparse_missing_field(ctx->cur_ch, "config");
	if (ctx->cur_ch == 0) {
		if (!ctx->ch_have_lock_state)
			return yparse_missing_field(0, "lock_state");
		if (channel->ch_type != LSTP_CH_TYPE_MGMT)
			return yparse_schema_error("channel 0", "type must be management");
	} else if (lstp_channel_type_is_reserved(channel->ch_type)) {
		return yparse_schema_error("channel", "type is reserved (0x07–0x7E)");
	}
	return 0;
}

/* Require schema_version 1 and channels map. */

static int yparse_validate_root_map(struct yparse_ctx *ctx)
{
	if (!ctx->have_schema_version)
		return yparse_missing_field(-1, "schema_version");
	if (!ctx->have_channels)
		return yparse_missing_field(-1, "channels");
	if (ctx->cfg->schema_version != LSTP_YAML_SCHEMA_VERSION)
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
	ctx->mgmt_have_version = false;
	ctx->mgmt_have_num_channels = false;
	ctx->spi_have_num_devices = false;
	ctx->spi_have_clock_speed_hz = false;
	ctx->spi_have_output_drive = false;
	ctx->spi_have_slew_rate = false;
	ctx->spi_have_input_debounce = false;
	ctx->spi_have_glitch_filter = false;
	ctx->i2c_have_speed = false;
	ctx->i2c_have_output_drive = false;
	ctx->i2c_have_slew_rate = false;
	ctx->i2c_have_input_debounce = false;
	ctx->i2c_have_glitch_filter = false;
	ctx->i2c_have_bus_low_timeout = false;
	ctx->i2c_have_bus_arbitration_retries = false;
	ctx->uart_have_baud_rate = false;
	ctx->uart_have_data_bits = false;
	ctx->uart_have_stop_bits = false;
	ctx->uart_have_parity = false;
	ctx->uart_have_flow = false;
	ctx->uart_have_output_drive = false;
	ctx->uart_have_slew_rate = false;
	ctx->uart_have_input_debounce = false;
	ctx->uart_have_glitch_filter = false;
	ctx->gpio_have_pins_map = false;
	gpio_pins_seen_clear(ctx);
	ctx->gpio_pin_fields = 0;
	memset(&ctx->spi, 0, sizeof(ctx->spi));
	memset(&ctx->i2c, 0, sizeof(ctx->i2c));
	memset(&ctx->uart, 0, sizeof(ctx->uart));
}

/* Build GPIO wire blob; require contiguous pin indices. */

static int yparse_finish_gpio(struct yparse_ctx *ctx, struct lstp_channel *channel)
{
	uint8_t *config_blob;
	size_t config_len;
	unsigned int pin_index;

	if (!ctx->gpio_have_ngpio)
		return yparse_schema_error("gpio config", "missing required field 'ngpio'");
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
		if (!lstp_gpio_pin_name_valid(ctx->gpio_pins[pin_index].pin_name,
					      sizeof(ctx->gpio_pins[pin_index].pin_name)))
			return yparse_schema_error("gpio pin", "name must be non-empty");
		if (lstp_validate_gpio_pin_config(&ctx->gpio_pins[pin_index].config))
			return yparse_schema_error("gpio pin", "invalid GPIO pin field value");
		ctx->gpio_pins[pin_index].config.reserved_e = 0;
		ctx->gpio_pins[pin_index].config.reserved_f = 0;
	}

	config_len = 1 + (size_t)ctx->gpio_ngpio * sizeof(struct lstp_gpio_pin_wire);
	config_blob = malloc(config_len);
	if (!config_blob)
		return -ENOMEM;
	config_blob[0] = (uint8_t)ctx->gpio_ngpio;
	for (pin_index = 0; pin_index < ctx->gpio_ngpio; pin_index++)
		memcpy(config_blob + 1 + pin_index * sizeof(struct lstp_gpio_pin_wire),
		       &ctx->gpio_pins[pin_index], sizeof(struct lstp_gpio_pin_wire));

	free(channel->config);
	channel->config = config_blob;
	channel->config_len = config_len;
	return 0;
}

/* Serialize parsed config fields into wire blob for channel type. */

static int yparse_finish_config(struct yparse_ctx *ctx)
{
	struct lstp_channel *channel = &ctx->cfg->channels[ctx->cur_ch];
	uint8_t *config_blob;
	int ret;

	free(channel->config);
	channel->config = NULL;
	channel->config_len = 0;

	switch (channel->ch_type) {
	case LSTP_CH_TYPE_MGMT:
		if (!ctx->mgmt_have_version)
			return yparse_schema_error("management config",
						   "missing required field 'lstp_version'");
		if (!ctx->mgmt_have_num_channels)
			return yparse_schema_error("management config",
						   "missing required field 'num_channels'");
		config_blob = malloc(2);
		if (!config_blob)
			return -ENOMEM;
		config_blob[0] = ctx->mgmt_version;
		config_blob[1] = ctx->mgmt_num_channels;
		channel->config = config_blob;
		channel->config_len = 2;
		break;
	case LSTP_CH_TYPE_SPI:
		if (!ctx->spi_have_num_devices)
			return yparse_schema_error("spi config",
						   "missing required field 'num_devices'");
		if (!ctx->spi_have_clock_speed_hz)
			return yparse_schema_error("spi config",
						   "missing required field 'clock_speed_hz'");
		if (!ctx->spi_have_output_drive)
			return yparse_schema_error("spi config",
						   "missing required field 'output_drive_strength_ma'");
		if (!ctx->spi_have_slew_rate)
			return yparse_schema_error("spi config",
						   "missing required field 'slew_rate'");
		if (!ctx->spi_have_input_debounce)
			return yparse_schema_error("spi config",
						   "missing required field 'input_debounce_us'");
		if (!ctx->spi_have_glitch_filter)
			return yparse_schema_error("spi config",
						   "missing required field 'glitch_filter_width_ns'");
		config_blob = malloc(sizeof(ctx->spi));
		if (!config_blob)
			return -ENOMEM;
		memcpy(config_blob, &ctx->spi, sizeof(ctx->spi));
		if (lstp_validate_spi_config(ctx->spi.num_devices,
					     lstp_le32((const uint8_t *)&ctx->spi.clock_speed))) {
			free(config_blob);
			return yparse_schema_error("spi config",
						   "num_devices must be 1–2 and clock_speed_hz must be non-zero");
		}
		channel->config = config_blob;
		channel->config_len = sizeof(ctx->spi);
		break;
	case LSTP_CH_TYPE_I2C:
		if (!ctx->i2c_have_speed)
			return yparse_schema_error("i2c config", "missing required field 'speed'");
		if (!ctx->i2c_have_output_drive)
			return yparse_schema_error("i2c config",
						   "missing required field 'output_drive_strength_ma'");
		if (!ctx->i2c_have_slew_rate)
			return yparse_schema_error("i2c config",
						   "missing required field 'slew_rate'");
		if (!ctx->i2c_have_input_debounce)
			return yparse_schema_error("i2c config",
						   "missing required field 'input_debounce_us'");
		if (!ctx->i2c_have_glitch_filter)
			return yparse_schema_error("i2c config",
						   "missing required field 'glitch_filter_width_ns'");
		if (!ctx->i2c_have_bus_low_timeout)
			return yparse_schema_error("i2c config",
						   "missing required field 'bus_low_timeout_ms'");
		if (!ctx->i2c_have_bus_arbitration_retries)
			return yparse_schema_error("i2c config",
						   "missing required field 'bus_arbitration_retries'");
		config_blob = malloc(sizeof(ctx->i2c));
		if (!config_blob)
			return -ENOMEM;
		memcpy(config_blob, &ctx->i2c, sizeof(ctx->i2c));
		channel->config = config_blob;
		channel->config_len = sizeof(ctx->i2c);
		break;
	case LSTP_CH_TYPE_UART:
		if (!ctx->uart_have_baud_rate)
			return yparse_schema_error("uart config",
						   "missing required field 'baud_rate'");
		if (!ctx->uart_have_data_bits)
			return yparse_schema_error("uart config",
						   "missing required field 'data_bits'");
		if (!ctx->uart_have_stop_bits)
			return yparse_schema_error("uart config",
						   "missing required field 'stop_bits'");
		if (!ctx->uart_have_parity)
			return yparse_schema_error("uart config",
						   "missing required field 'parity'");
		if (!ctx->uart_have_flow)
			return yparse_schema_error("uart config",
						   "missing required field 'flow_control'");
		if (!ctx->uart_have_output_drive)
			return yparse_schema_error("uart config",
						   "missing required field 'output_drive_strength_ma'");
		if (!ctx->uart_have_slew_rate)
			return yparse_schema_error("uart config",
						   "missing required field 'slew_rate'");
		if (!ctx->uart_have_input_debounce)
			return yparse_schema_error("uart config",
						   "missing required field 'input_debounce_us'");
		if (!ctx->uart_have_glitch_filter)
			return yparse_schema_error("uart config",
						   "missing required field 'glitch_filter_width_ns'");
		config_blob = malloc(sizeof(ctx->uart));
		if (!config_blob)
			return -ENOMEM;
		memcpy(config_blob, &ctx->uart, sizeof(ctx->uart));
		if (lstp_validate_uart_config((const struct lstp_uart_config_wire *)config_blob)) {
			free(config_blob);
			return yparse_schema_error("uart config",
						   "baud_rate must be non-zero; data_bits 5–8; stop_bits 1–2");
		}
		channel->config = config_blob;
		channel->config_len = sizeof(ctx->uart);
		break;
	case LSTP_CH_TYPE_GPIO:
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
	struct lstp_gpio_pin_config_wire *pin_config = &ctx->gpio_pin.config;
	unsigned long parsed_value;
	int ret;

	if (!strcmp(key, "name")) {
		size_t name_len;

		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_NAME)
			return yparse_schema_error("gpio pin", "duplicate field 'name'");

		name_len = strlen(value);
		if (name_len == 0 || name_len > sizeof(ctx->gpio_pin.pin_name))
			return yparse_schema_error("gpio pin", "name must be 1–32 bytes");
		memset(ctx->gpio_pin.pin_name, 0, sizeof(ctx->gpio_pin.pin_name));
		memcpy(ctx->gpio_pin.pin_name, value, name_len);
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_NAME;
		return 0;
	}
	if (!strcmp(key, "direction")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_DIRECTION)
			return yparse_schema_error("gpio pin", "duplicate field 'direction'");
		ret = lstp_parse_gpio_direction(value, &pin_config->direction);
		if (ret)
			return ret;
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_DIRECTION;
		return 0;
	}
	if (!strcmp(key, "default_output")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_DEFAULT_OUTPUT)
			return yparse_schema_error("gpio pin", "duplicate field 'default_output'");
		ret = lstp_parse_gpio_level(value, &pin_config->default_output);
		if (ret)
			return ret;
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_DEFAULT_OUTPUT;
		return 0;
	}
	if (!strcmp(key, "output_drive")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_OUTPUT_DRIVE)
			return yparse_schema_error("gpio pin", "duplicate field 'output_drive'");
		ret = lstp_parse_gpio_drive(value, &pin_config->output_drive_config);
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
		if (lstp_parse_bool(value, &parsed_bool))
			return -EINVAL;
		pin_config->output_persist_state = parsed_bool ? 1 : 0;
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_OUTPUT_PERSIST;
		return 0;
	}
	if (!strcmp(key, "bias")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_BIAS)
			return yparse_schema_error("gpio pin", "duplicate field 'bias'");
		ret = lstp_parse_gpio_bias(value, &pin_config->bias_pull_config);
		if (ret)
			return ret;
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_BIAS;
		return 0;
	}
	if (!strcmp(key, "bias_pull_strength_ohm")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_BIAS_PULL_STRENGTH)
			return yparse_schema_error("gpio pin",
						   "duplicate field 'bias_pull_strength_ohm'");
		if (yparse_parse_decimal(value, LSTP_GPIO_BIAS_PULL_OHM_MAX, &parsed_value))
			return yparse_schema_error("gpio pin",
						   "bias_pull_strength_ohm exceeds wire limit");
		if (parsed_value % LSTP_GPIO_BIAS_PULL_OHM_STEP)
			return yparse_schema_error("gpio pin",
						   "bias_pull_strength_ohm must be a multiple of 16");

		lstp_put_le16((uint8_t *)&pin_config->bias_pull_strength,
			      (uint16_t)(parsed_value / 16u));
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_BIAS_PULL_STRENGTH;
		return 0;
	}
	if (!strcmp(key, "output_drive_strength_ma")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_OUTPUT_DRIVE_STRENGTH)
			return yparse_schema_error("gpio pin",
						   "duplicate field 'output_drive_strength_ma'");
		if (yparse_parse_decimal(value, LSTP_GPIO_WIRE_U16_MAX, &parsed_value))
			return yparse_schema_error("gpio pin",
						   "output_drive_strength_ma exceeds wire limit");

		lstp_put_le16((uint8_t *)&pin_config->output_drive_strength,
			      (uint16_t)parsed_value);
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_OUTPUT_DRIVE_STRENGTH;
		return 0;
	}
	if (!strcmp(key, "slew_rate")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_SLEW_RATE)
			return yparse_schema_error("gpio pin", "duplicate field 'slew_rate'");
		if (yparse_parse_decimal(value, LSTP_GPIO_WIRE_U16_MAX, &parsed_value))
			return yparse_schema_error("gpio pin", "slew_rate exceeds wire limit");

		lstp_put_le16((uint8_t *)&pin_config->slew_rate, (uint16_t)parsed_value);
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_SLEW_RATE;
		return 0;
	}
	if (!strcmp(key, "input_debounce_us")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_INPUT_DEBOUNCE)
			return yparse_schema_error("gpio pin",
						   "duplicate field 'input_debounce_us'");
		if (yparse_parse_decimal(value, LSTP_GPIO_WIRE_U16_MAX, &parsed_value))
			return yparse_schema_error("gpio pin",
						   "input_debounce_us exceeds wire limit");

		lstp_put_le16((uint8_t *)&pin_config->input_debounce_time, (uint16_t)parsed_value);
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_INPUT_DEBOUNCE;
		return 0;
	}
	if (!strcmp(key, "led_support")) {
		if (ctx->gpio_pin_fields & YPARSE_GPIO_PIN_FIELD_LED_SUPPORT)
			return yparse_schema_error("gpio pin", "duplicate field 'led_support'");
		ret = lstp_parse_gpio_led_support(value, &pin_config->led_support);
		if (ret)
			return ret;
		ctx->gpio_pin_fields |= YPARSE_GPIO_PIN_FIELD_LED_SUPPORT;
		return 0;
	}
	fprintf(stderr, "error: YAML channel %u pin %u: unknown field '%s'\n", ctx->cur_ch,
		ctx->cur_pin, key);
	return -EINVAL;
}

/* Apply one config scalar by channel type. */

static int yparse_apply_config_scalar(struct yparse_ctx *ctx, const char *key, const char *value)
{
	struct lstp_channel *channel = &ctx->cfg->channels[ctx->cur_ch];
	unsigned long parsed_value;
	uint16_t parsed_u16;
	uint8_t parsed_wire_value;

	switch (channel->ch_type) {
	case LSTP_CH_TYPE_MGMT:
		if (!strcmp(key, "lstp_version")) {
			if (ctx->mgmt_have_version)

				return yparse_schema_error("management config",
							   "duplicate field 'lstp_version'");
			if (yparse_parse_decimal(value, 0xff, &parsed_value))
				return -EINVAL;
			ctx->mgmt_version = (uint8_t)parsed_value;
			ctx->mgmt_have_version = true;
			return 0;
		}
		if (!strcmp(key, "num_channels")) {
			if (ctx->mgmt_have_num_channels)

				return yparse_schema_error("management config",
							   "duplicate field 'num_channels'");
			if (yparse_parse_decimal(value, LSTP_MAX_CHANNELS - 1, &parsed_value))
				return -EINVAL;
			ctx->mgmt_num_channels = (uint8_t)parsed_value;
			ctx->mgmt_have_num_channels = true;
			return 0;
		}
		break;
	case LSTP_CH_TYPE_SPI:
		if (!strcmp(key, "num_devices")) {
			if (ctx->spi_have_num_devices)

				return yparse_schema_error("spi config",
							   "duplicate field 'num_devices'");
			if (yparse_parse_decimal(value, 0xff, &parsed_value))
				return -EINVAL;
			if (parsed_value < LSTP_SPI_MIN_NUM_DEVICES)
				return yparse_schema_error("spi config",
							   "num_devices must be at least 1");
			if (parsed_value > LSTP_SPI_MAX_NUM_DEVICES)
				return yparse_schema_error("spi config",
							   "num_devices must be at most 2");
			ctx->spi.num_devices = (uint8_t)parsed_value;
			ctx->spi_have_num_devices = true;
			return 0;
		}
		if (!strcmp(key, "clock_speed_hz")) {
			if (ctx->spi_have_clock_speed_hz)

				return yparse_schema_error("spi config",
							   "duplicate field 'clock_speed_hz'");
			if (yparse_parse_decimal(value, UINT32_MAX, &parsed_value) ||
			    parsed_value == 0)
				return yparse_schema_error("spi config",
							   "clock_speed_hz must be non-zero");
			lstp_put_le32((uint8_t *)&ctx->spi.clock_speed, (uint32_t)parsed_value);
			ctx->spi_have_clock_speed_hz = true;
			return 0;
		}
		if (!strcmp(key, "output_drive_strength_ma")) {
			if (ctx->spi_have_output_drive)

				return yparse_schema_error("spi config",
							   "duplicate field 'output_drive_strength_ma'");
			if (yparse_parse_u16_field("spi config", "output_drive_strength_ma", value,
						   &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->spi.output_drive_strength, parsed_u16);
			ctx->spi_have_output_drive = true;
			return 0;
		}
		if (!strcmp(key, "slew_rate")) {
			if (ctx->spi_have_slew_rate)

				return yparse_schema_error("spi config",
							   "duplicate field 'slew_rate'");
			if (yparse_parse_u16_field("spi config", "slew_rate", value, &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->spi.slew_rate, parsed_u16);
			ctx->spi_have_slew_rate = true;
			return 0;
		}
		if (!strcmp(key, "input_debounce_us")) {
			if (ctx->spi_have_input_debounce)

				return yparse_schema_error("spi config",
							   "duplicate field 'input_debounce_us'");
			if (yparse_parse_u16_field("spi config", "input_debounce_us", value,
						   &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->spi.input_debounce_time, parsed_u16);
			ctx->spi_have_input_debounce = true;
			return 0;
		}
		if (!strcmp(key, "glitch_filter_width_ns")) {
			if (ctx->spi_have_glitch_filter)

				return yparse_schema_error("spi config",
							   "duplicate field 'glitch_filter_width_ns'");
			if (yparse_parse_u16_field("spi config", "glitch_filter_width_ns", value,
						   &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->spi.glitch_filter_width, parsed_u16);
			ctx->spi_have_glitch_filter = true;
			return 0;
		}
		break;
	case LSTP_CH_TYPE_I2C:
		if (!strcmp(key, "speed")) {
			if (ctx->i2c_have_speed)

				return yparse_schema_error("i2c config", "duplicate field 'speed'");
			parsed_wire_value = lstp_parse_i2c_speed(value);
			if (parsed_wire_value == 0xff)

				return yparse_schema_error("i2c config",
							   "speed must be 100k, 400k, 1m, or 3p4m");
			ctx->i2c.speed = parsed_wire_value;
			ctx->i2c_have_speed = true;
			return 0;
		}
		if (!strcmp(key, "output_drive_strength_ma")) {
			if (ctx->i2c_have_output_drive)

				return yparse_schema_error("i2c config",
							   "duplicate field 'output_drive_strength_ma'");
			if (yparse_parse_u16_field("i2c config", "output_drive_strength_ma", value,
						   &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->i2c.output_drive_strength, parsed_u16);
			ctx->i2c_have_output_drive = true;
			return 0;
		}
		if (!strcmp(key, "slew_rate")) {
			if (ctx->i2c_have_slew_rate)

				return yparse_schema_error("i2c config",
							   "duplicate field 'slew_rate'");
			if (yparse_parse_u16_field("i2c config", "slew_rate", value, &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->i2c.slew_rate, parsed_u16);
			ctx->i2c_have_slew_rate = true;
			return 0;
		}
		if (!strcmp(key, "input_debounce_us")) {
			if (ctx->i2c_have_input_debounce)

				return yparse_schema_error("i2c config",
							   "duplicate field 'input_debounce_us'");
			if (yparse_parse_u16_field("i2c config", "input_debounce_us", value,
						   &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->i2c.input_debounce_time, parsed_u16);
			ctx->i2c_have_input_debounce = true;
			return 0;
		}
		if (!strcmp(key, "glitch_filter_width_ns")) {
			if (ctx->i2c_have_glitch_filter)

				return yparse_schema_error("i2c config",
							   "duplicate field 'glitch_filter_width_ns'");
			if (yparse_parse_u16_field("i2c config", "glitch_filter_width_ns", value,
						   &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->i2c.glitch_filter_width, parsed_u16);
			ctx->i2c_have_glitch_filter = true;
			return 0;
		}
		if (!strcmp(key, "bus_low_timeout_ms")) {
			if (ctx->i2c_have_bus_low_timeout)

				return yparse_schema_error("i2c config",
							   "duplicate field 'bus_low_timeout_ms'");
			if (yparse_parse_i2c_bus_limit("i2c config", "bus_low_timeout_ms", value,
						       &ctx->i2c.bus_low_timeout))
				return -EINVAL;
			ctx->i2c_have_bus_low_timeout = true;
			return 0;
		}
		if (!strcmp(key, "bus_arbitration_retries")) {
			if (ctx->i2c_have_bus_arbitration_retries)

				return yparse_schema_error("i2c config",
							   "duplicate field 'bus_arbitration_retries'");
			if (yparse_parse_i2c_bus_limit("i2c config", "bus_arbitration_retries",
						       value, &ctx->i2c.bus_arbitration_retries))
				return -EINVAL;
			ctx->i2c_have_bus_arbitration_retries = true;
			return 0;
		}
		break;
	case LSTP_CH_TYPE_UART:
		if (!strcmp(key, "baud_rate")) {
			if (ctx->uart_have_baud_rate)

				return yparse_schema_error("uart config",
							   "duplicate field 'baud_rate'");
			if (yparse_parse_decimal(value, UINT32_MAX, &parsed_value) ||
			    parsed_value == 0)
				return yparse_schema_error("uart config",
							   "baud_rate must be non-zero");
			lstp_put_le32((uint8_t *)&ctx->uart.speed, (uint32_t)parsed_value);
			ctx->uart_have_baud_rate = true;
			return 0;
		}
		if (!strcmp(key, "data_bits")) {
			if (ctx->uart_have_data_bits)

				return yparse_schema_error("uart config",
							   "duplicate field 'data_bits'");
			if (yparse_parse_decimal(value, LSTP_UART_DATA_BITS_MAX, &parsed_value) ||
			    parsed_value < LSTP_UART_DATA_BITS_MIN)
				return yparse_schema_error("uart config", "data_bits must be 5–8");
			ctx->uart.data_bits = (uint8_t)parsed_value;
			ctx->uart_have_data_bits = true;
			return 0;
		}
		if (!strcmp(key, "stop_bits")) {
			if (ctx->uart_have_stop_bits)

				return yparse_schema_error("uart config",
							   "duplicate field 'stop_bits'");
			if (yparse_parse_decimal(value, LSTP_UART_STOP_BITS_MAX, &parsed_value) ||
			    parsed_value < LSTP_UART_STOP_BITS_MIN)
				return yparse_schema_error("uart config",
							   "stop_bits must be 1 or 2");
			ctx->uart.stop_bits = (uint8_t)parsed_value;
			ctx->uart_have_stop_bits = true;
			return 0;
		}
		if (!strcmp(key, "parity")) {
			uint8_t parsed_nibble;

			if (ctx->uart_have_parity)

				return yparse_schema_error("uart config",
							   "duplicate field 'parity'");
			if (lstp_parse_uart_parity_nibble(value, &parsed_nibble))

				return yparse_schema_error("uart config",
							   "parity must be none, odd, even, mark, or space");
			ctx->uart.parity_flow = (ctx->uart.parity_flow & 0xf0) | parsed_nibble;
			ctx->uart_have_parity = true;
			return 0;
		}
		if (!strcmp(key, "flow_control")) {
			uint8_t parsed_nibble;

			if (ctx->uart_have_flow)

				return yparse_schema_error("uart config",
							   "duplicate field 'flow_control'");
			if (lstp_parse_uart_flow_nibble(value, &parsed_nibble))

				return yparse_schema_error("uart config",
							   "flow_control must be none, xon_xoff, rts_cts, or dtr_dsr");
			ctx->uart.parity_flow = (ctx->uart.parity_flow & 0x0f) | parsed_nibble;
			ctx->uart_have_flow = true;
			return 0;
		}
		if (!strcmp(key, "output_drive_strength_ma")) {
			if (ctx->uart_have_output_drive)

				return yparse_schema_error("uart config",
							   "duplicate field 'output_drive_strength_ma'");
			if (yparse_parse_u16_field("uart config", "output_drive_strength_ma", value,
						   &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->uart.output_drive_strength, parsed_u16);
			ctx->uart_have_output_drive = true;
			return 0;
		}
		if (!strcmp(key, "slew_rate")) {
			if (ctx->uart_have_slew_rate)

				return yparse_schema_error("uart config",
							   "duplicate field 'slew_rate'");
			if (yparse_parse_u16_field("uart config", "slew_rate", value, &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->uart.slew_rate, parsed_u16);
			ctx->uart_have_slew_rate = true;
			return 0;
		}
		if (!strcmp(key, "input_debounce_us")) {
			if (ctx->uart_have_input_debounce)

				return yparse_schema_error("uart config",
							   "duplicate field 'input_debounce_us'");
			if (yparse_parse_u16_field("uart config", "input_debounce_us", value,
						   &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->uart.input_debounce_time, parsed_u16);
			ctx->uart_have_input_debounce = true;
			return 0;
		}
		if (!strcmp(key, "glitch_filter_width_ns")) {
			if (ctx->uart_have_glitch_filter)

				return yparse_schema_error("uart config",
							   "duplicate field 'glitch_filter_width_ns'");
			if (yparse_parse_u16_field("uart config", "glitch_filter_width_ns", value,
						   &parsed_u16))
				return -EINVAL;
			lstp_put_le16((uint8_t *)&ctx->uart.glitch_filter_width, parsed_u16);
			ctx->uart_have_glitch_filter = true;
			return 0;
		}
		break;
	case LSTP_CH_TYPE_GPIO:
		if (!strcmp(key, "ngpio")) {
			if (ctx->gpio_have_ngpio)

				return yparse_schema_error("gpio config",
							   "duplicate field 'ngpio'");
			if (yparse_parse_decimal(value, LSTP_GPIO_MAX_NGPIO_BLOCK, &parsed_value))
				return yparse_schema_error("gpio config",
							   "ngpio must be at most 255 per block");
			if (parsed_value == 0)
				return yparse_schema_error("gpio config",
							   "ngpio must be at least 1");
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
	case LSTP_CH_TYPE_IPMI:
	case LSTP_CH_TYPE_MMIO:
		break;
	default:
		break;
	}
	fprintf(stderr, "error: YAML channel %u config: unknown field '%s'\n", ctx->cur_ch, key);
	return -EINVAL;
}

/* Apply channel scalar (type, enabled, name, lock_state). */

static int yparse_apply_channel_scalar(struct yparse_ctx *ctx, const char *key, const char *value)
{
	struct lstp_channel *channel = &ctx->cfg->channels[ctx->cur_ch];
	uint8_t parsed_channel_type;
	bool parsed_bool;

	if (!strcmp(key, "type")) {
		if (ctx->ch_have_type)
			return yparse_schema_error("channel", "duplicate field 'type'");
		if (lstp_parse_channel_type(value, &parsed_channel_type))
			return -EINVAL;
		if (lstp_channel_type_is_reserved(parsed_channel_type))
			return yparse_schema_error("channel", "type is reserved (0x07–0x7E)");
		channel->ch_type = parsed_channel_type;
		ctx->ch_have_type = true;
		return 0;
	}
	if (!strcmp(key, "enabled")) {
		if (ctx->ch_have_enabled)
			return yparse_schema_error("channel", "duplicate field 'enabled'");
		if (lstp_parse_bool(value, &parsed_bool))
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
		if (name_len == 0 ||
		    name_len > sizeof(((struct lstp_read_config_resp *)0)->ch_name))
			return yparse_schema_error("channel", "name must be 1–16 bytes");
		memset(channel->name, 0, sizeof(channel->name));
		memcpy(channel->name, value, name_len);
		ctx->ch_have_name = true;
		return 0;
	}
	if (!strcmp(key, "lock_state")) {
		if (ctx->cur_ch != 0)
			return yparse_schema_error("channel",
						   "lock_state only allowed on channel 0");
		if (ctx->ch_have_lock_state)
			return yparse_schema_error("channel", "duplicate field 'lock_state'");
		/* Legacy lock_state: remove 'unlocked' wording with parser support. */
		if (lstp_parse_config_mode(value, &channel->config_mode))
			return yparse_schema_error("channel 0",
						   "lock_state must be 'nonvolatile', 'locked', 'volatile', or legacy 'unlocked'");
		channel->lock_known = true;
		ctx->ch_have_lock_state = true;
		return 0;
	}
	fprintf(stderr, "error: YAML channel %u: unknown field '%s'\n", ctx->cur_ch, key);
	return -EINVAL;
}

/* Apply root scalar (schema_version). */

static int yparse_apply_root_scalar(struct yparse_ctx *ctx, const char *value)
{
	unsigned long parsed_value;

	if (!strcmp(ctx->pending_key, "schema_version")) {
		if (ctx->have_schema_version)
			return yparse_schema_error("root", "duplicate field 'schema_version'");
		if (yparse_parse_decimal(value, UINT32_MAX, &parsed_value))
			return -EINVAL;
		if (parsed_value != LSTP_YAML_SCHEMA_VERSION)
			return -EINVAL;
		ctx->cfg->schema_version = (unsigned)parsed_value;
		ctx->have_schema_version = true;
		return 0;
	}

	return yparse_schema_error("root", "unknown field");
}

/* YAML map-start state machine (channels/config/pins descent). */

static int yparse_on_map_start(struct yparse_ctx *ctx)
{
	if (ctx->section == YPARSE_ROOT && !strcmp(ctx->pending_key, "channels")) {
		ctx->have_channels = true;
		ctx->section = YPARSE_CHANNELS;
		return 0;
	}
	if (ctx->section == YPARSE_CHANNELS) {
		unsigned long parsed_channel_id;

		if (yparse_parse_decimal(ctx->pending_key, LSTP_MAX_CHANNELS - 1,
					 &parsed_channel_id))
			return -EINVAL;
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
	if (ctx->section == YPARSE_CONFIG && !strcmp(ctx->pending_key, "pins")) {
		if (!ctx->gpio_have_ngpio)
			return yparse_schema_error("gpio config", "ngpio must appear before pins");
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
	if (ctx->section == YPARSE_ROOT)
		return yparse_validate_root_map(ctx);
	return -EINVAL;
}

/* Dispatch scalar as key or value per parse section. */

static int yparse_on_scalar(struct yparse_ctx *ctx, const char *value)
{
	int ret;

	if (ctx->expect_key) {
		strncpy(ctx->pending_key, value, sizeof(ctx->pending_key) - 1);
		ctx->pending_key[sizeof(ctx->pending_key) - 1] = '\0';
		ctx->expect_key = false;
		return 0;
	}

	switch (ctx->section) {
	case YPARSE_ROOT:
		ret = yparse_apply_root_scalar(ctx, value);
		break;
	case YPARSE_CHANNEL:
		ret = yparse_apply_channel_scalar(ctx, ctx->pending_key, value);
		break;
	case YPARSE_CONFIG:
		ret = yparse_apply_config_scalar(ctx, ctx->pending_key, value);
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
 * Strictly parse YAML into cfg; validates channel set vs num_channels.
 * Frees cfg on failure. Returns negative errno or -EINVAL.
 */

int lstp_config_read_yaml(struct lstp_config *cfg, const char *path)
{
	FILE *yaml_file;
	yaml_parser_t parser;
	yaml_event_t event;
	struct yparse_ctx ctx;
	bool done = false;
	int ret = -EINVAL;

	if (!cfg || !path)
		return -EINVAL;

	lstp_config_init(cfg);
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

			ret = yparse_on_scalar(&ctx, value);
			if (ret)
				goto event_fail;
			break;
		}
		case YAML_SEQUENCE_START_EVENT:
		case YAML_SEQUENCE_END_EVENT:
			ret = -EINVAL;
			goto event_fail;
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

	if (!cfg->channels[0].present) {
		fprintf(stderr, "error: YAML missing management channel 0\n");
		ret = -EINVAL;
		goto done;
	}
	if (cfg->channels[0].ch_type != LSTP_CH_TYPE_MGMT) {
		fprintf(stderr, "error: YAML channel 0 must be type management\n");
		ret = -EINVAL;
		goto done;
	}
	if (cfg->channels[0].config_len >= 2) {
		struct lstp_mgmt_config *mgmt = (struct lstp_mgmt_config *)cfg->channels[0].config;
		unsigned int channel_id;

		for (channel_id = 1; channel_id <= mgmt->num_channels; channel_id++) {
			if (!cfg->channels[channel_id].present) {
				fprintf(stderr, "error: YAML missing channel %u\n", channel_id);
				ret = -EINVAL;
				goto done;
			}
		}
		for (channel_id = mgmt->num_channels + 1; channel_id < LSTP_MAX_CHANNELS;
		     channel_id++) {
			if (cfg->channels[channel_id].present) {
				fprintf(stderr,
					"error: YAML unexpected channel %u (num_channels is %u)\n",
					channel_id, mgmt->num_channels);
				ret = -EINVAL;
				goto done;
			}
		}
	}

	ret = 0;

done:
	free(ctx.gpio_pins);
	yaml_parser_delete(&parser);
	fclose(yaml_file);
	if (ret)

		lstp_config_free(cfg);
	return ret;
}
