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
#include <time.h>

/* Zero obmf_config_error; obmf_status = OBMF_STATUS_NONE. */

void obmf_config_error_init(struct obmf_config_error *err)
{
	if (!err)
		return;
	memset(err, 0, sizeof(*err));
	err->obmf_status = OBMF_STATUS_NONE;
}

/* Print obmf_config_error to output; no-op when err unset. */

void obmf_config_error_print(const struct obmf_config_error *err, FILE *output)
{
	const char *msg;
	const char *source;
	char field[OBMF_MSG_FIELD_LEN];
	int errno_val;

	if (!err || !err->err || !output)
		return;

	fprintf(output, "obmf_config: channel %u", err->ch_id);
	if (err->ch_type)
		fprintf(output, " (%s)", obmf_channel_type_str(err->ch_type));
	if (err->op != OBMF_CFG_OP_NONE)
		fprintf(output, ", %s", obmf_config_op_str(err->op));

	if (err->op == OBMF_CFG_OP_WRITE_CONFIG || err->op == OBMF_CFG_OP_READ_CONFIG ||
	    err->op == OBMF_CFG_OP_READ_CHANNEL_HDR ||
	    err->op == OBMF_CFG_OP_WRITE_CHANNEL_CONTROL || err->op == OBMF_CFG_OP_APPLY_CHANNEL) {
		if (err->op == OBMF_CFG_OP_WRITE_CONFIG && err->ch_name[0])
			fprintf(output, " request name=\"%s\" enabled=%s", err->ch_name,
				(err->ch_flags & OBMF_CHCTL_ENABLE) ? "yes" : "no");
		/* A channel (not Channel 0) with no type recorded: the type is not known yet. */
		if (err->ch_id != OBMF_CH0_ID && !err->ch_type)
			snprintf(field, sizeof(field), "channel header byte %u", err->offset);
		else
			obmf_describe_config_offset(err->ch_type, err->offset, field,
						    sizeof(field));
		fprintf(output, " at '%s' (offset %u", field, err->offset);
		if (err->chunk_len)
			fprintf(output, ", chunk %u bytes", err->chunk_len);
		fprintf(output, ")");
	}

	if (err->op == OBMF_CFG_OP_WRITE_VENDOR || err->op == OBMF_CFG_OP_READ_VENDOR) {
		fprintf(output, " at vendor region offset 0x%x", err->offset);
		if (err->chunk_len)
			fprintf(output, " (chunk %u bytes)", err->chunk_len);
	}

	if (err->health_status)
		fprintf(output, ", health %s", obmf_health_str(err->health_status));

	if (err->obmf_status != OBMF_STATUS_NONE) {
		source = obmf_status_str(err->obmf_status);
		errno_val = obmf_status_to_errno(err->obmf_status);
	} else {
		source = "USB";
		errno_val = err->err;
	}

	msg = strerror(-errno_val);
	fprintf(output, ": (%s) %s\n", source, msg ? msg : "unknown error");
}

/* Record first failure in err; ignores ret==0. */

static void obmf_config_error_record(struct obmf_config_error *err, int ret, uint8_t ch_id,
				     uint32_t offset, enum obmf_config_op op, uint8_t obmf_status,
				     const struct obmf_config_error_meta *meta)
{
	if (!err || !ret)
		return;
	err->err = ret;
	err->ch_id = ch_id;
	err->offset = offset;
	err->op = op;
	err->obmf_status = obmf_status;
	err->ch_type = 0;
	err->chunk_len = 0;
	err->ch_flags = 0;
	err->ch_name[0] = '\0';
	if (meta) {
		err->ch_type = meta->ch_type;
		err->chunk_len = meta->chunk_len;
		err->ch_flags = meta->ch_flags;
		if (meta->ch_name)
			obmf_copy_name(err->ch_name, sizeof(err->ch_name), meta->ch_name,
				       strlen(meta->ch_name));
	}
}

/* Validate wire config before writing CONFIGURATION_DATA (write path only). */

static int validate_gpio_wire_config(const uint8_t *cfg, size_t cfg_len)
{
	unsigned int ngpio;
	unsigned int pin;

	if (cfg_len < sizeof(struct obmf_gpio_config_hdr_wire))
		return -EINVAL;

	ngpio = obmf_le16(cfg);
	if (ngpio == 0 || ngpio > OBMF_GPIO_MAX_COUNT)
		return -EINVAL;
	if (cfg_len != OBMF_GPIO_CFG_SIZE(ngpio))
		return -EINVAL;

	for (pin = 0; pin < ngpio; pin++) {
		const struct obmf_gpio_entry_wire *pin_wire =
			(const struct obmf_gpio_entry_wire
				 *)(cfg + sizeof(struct obmf_gpio_config_hdr_wire) +
				    (size_t)pin * sizeof(struct obmf_gpio_entry_wire));

		if (!obmf_gpio_pin_name_valid(pin_wire->name, sizeof(pin_wire->name)))
			return -EINVAL;
		if (obmf_validate_gpio_entry(pin_wire))
			return -EINVAL;
	}

	return 0;
}

static int validate_channel_wire_config(uint8_t ch_type, const uint8_t *cfg, size_t cfg_len)
{
	if (obmf_channel_type_is_reserved(ch_type))
		return -EINVAL;

	switch (ch_type) {
	case OBMF_CH_TYPE_I2C_CONTROLLER:
		if (cfg_len != sizeof(struct obmf_i2c_config_wire))
			return -EINVAL;
		if (cfg[0] > OBMF_I2C_SPEED_3P4M)
			return -EINVAL;
		return 0;
	case OBMF_CH_TYPE_SERIAL:
		if (cfg_len != sizeof(struct obmf_serial_config_wire))
			return -EINVAL;
		if (obmf_validate_serial_config((const struct obmf_serial_config_wire *)cfg))
			return -EINVAL;
		return 0;
	case OBMF_CH_TYPE_GPIO:
		return validate_gpio_wire_config(cfg, cfg_len);
	default:
		return -EINVAL;
	}
}

/* Size this tool expects for a channel's config; -EIO if cfg is too short to tell. */

static int read_config_expected_size(uint8_t ch_type, const uint8_t *cfg, size_t cfg_len,
				     size_t *expected)
{
	switch (ch_type) {
	case OBMF_CH_TYPE_I2C_CONTROLLER:
		*expected = sizeof(struct obmf_i2c_config_wire);
		return 0;
	case OBMF_CH_TYPE_SERIAL:
		*expected = sizeof(struct obmf_serial_config_wire);
		return 0;
	case OBMF_CH_TYPE_GPIO:
		if (cfg_len < sizeof(struct obmf_gpio_config_hdr_wire))
			return -EIO;
		*expected = OBMF_GPIO_CFG_SIZE(obmf_le16(cfg));
		return 0;
	default:
		return -EINVAL;
	}
}

/*
 * Read CHANNEL_OFFSET[channel_id] and, when the channel exists, its common header.
 * *base == 0 means the channel is absent. Records first error in err.
 */

static int read_channel_header(struct obmf_usb_ctx *ctx, uint8_t channel_id, uint32_t *base,
			       struct obmf_chcfg_hdr_wire *hdr, struct obmf_config_error *err)
{
	struct obmf_config_error_meta meta = { .chunk_len = sizeof(uint32_t) };
	uint32_t reg = (uint32_t)(sizeof(struct obmf_ch0_regs_wire) + 4u * (channel_id - 1u));
	uint8_t raw[sizeof(uint32_t)];
	uint8_t obmf_status = OBMF_STATUS_NONE;
	int ret;

	/* The offset table is part of Channel 0. */
	ret = obmf_usb_read_config(ctx, reg, raw, sizeof(raw), &obmf_status);
	if (ret) {
		obmf_config_error_record(err, ret, OBMF_CH0_ID, reg, OBMF_CFG_OP_READ_CHANNEL_HDR,
					 obmf_status, &meta);
		return ret;
	}
	*base = obmf_le32(raw);
	if (!*base)
		return 0;

	meta.chunk_len = sizeof(*hdr);
	ret = obmf_usb_read_config(ctx, *base, (uint8_t *)hdr, sizeof(*hdr), &obmf_status);
	if (ret) {
		obmf_config_error_record(err, ret, channel_id, 0, OBMF_CFG_OP_READ_CHANNEL_HDR,
					 obmf_status, &meta);
		return ret;
	}
	return 0;
}

/*
 * Read one channel's header and CONFIGURATION_DATA into cfg->channels[channel_id].
 * Returns 0 for a read channel, an absent one, or an unsupported type (counted in
 * cfg->skipped_channels and left not present). Mutates the channel and records first
 * error in err.
 */

static int read_one_channel(struct obmf_usb_ctx *ctx, uint8_t channel_id, struct obmf_config *cfg,
			    struct obmf_config_error *err)
{
	struct obmf_channel *channel = &cfg->channels[channel_id];
	size_t max_chunk = obmf_usb_read_chunk_max(ctx);
	struct obmf_chcfg_hdr_wire hdr;
	size_t total_config = 0;
	size_t config_have = 0;
	size_t expected = 0;
	unsigned int read_loops = 0;
	uint32_t base = 0;
	uint8_t obmf_status = OBMF_STATUS_NONE;
	int ret;

	if (!max_chunk)
		return -EINVAL;

	ret = read_channel_header(ctx, channel_id, &base, &hdr, err);
	if (ret)
		return ret;
	if (!base) {
		obmf_config_dbg("ch_%u: CHANNEL_OFFSET is 0, channel absent\n", channel_id);
		return 0;
	}

	if (hdr.number != channel_id) {
		fprintf(stderr, "obmf_config: channel %u: device reports CHANNEL_NUMBER %u\n",
			channel_id, hdr.number);
		obmf_config_error_record(err, -EIO, channel_id,
					 offsetof(struct obmf_chcfg_hdr_wire, number),
					 OBMF_CFG_OP_READ_CHANNEL_HDR, OBMF_STATUS_NONE, NULL);
		return -EIO;
	}

	if (!obmf_channel_type_supported(hdr.type)) {
		fprintf(stderr, "obmf_config: skipping channel %u: unsupported type %s\n",
			channel_id, obmf_channel_type_str(hdr.type));
		cfg->skipped_channels++;
		return 0;
	}

	channel->present = true;
	channel->ch_id = channel_id;
	channel->ch_type = hdr.type;
	/* CHANNEL_CONTROL[ENABLE] self-clears after an apply, so the state comes from status. */
	channel->enabled = (obmf_le16(hdr.status) & OBMF_CHSTAT_ENABLED) != 0;
	obmf_copy_name(channel->name, sizeof(channel->name), hdr.name, sizeof(hdr.name));
	channel->device_role = hdr.device_role;
	channel->ch_status = obmf_le16(hdr.status);
	channel->specific_status = hdr.specific_status;
	channel->max_req_payload = obmf_le16(hdr.max_req_payload);
	channel->max_resp_payload = obmf_le16(hdr.max_resp_payload);
	channel->cfg_space_offset = base;
	channel->config_size = obmf_le32(hdr.config_size);
	if (channel->ch_type == OBMF_CH_TYPE_I2C_CONTROLLER) {
		channel->specific_control = hdr.specific_control;
		channel->specific_control_known = true;
	}

	total_config = channel->config_size;
	/* GPIO is the largest config this tool understands. */
	if (total_config > OBMF_GPIO_CFG_SIZE(OBMF_GPIO_MAX_COUNT)) {
		obmf_config_error_record(err, -EIO, channel_id,
					 offsetof(struct obmf_chcfg_hdr_wire, config_size),
					 OBMF_CFG_OP_READ_CONFIG, OBMF_STATUS_NONE, NULL);
		return -EIO;
	}
	if (total_config) {
		channel->config = malloc(total_config);
		if (!channel->config) {
			obmf_config_error_record(err, -ENOMEM, channel_id,
						 sizeof(struct obmf_chcfg_hdr_wire),
						 OBMF_CFG_OP_READ_CONFIG, OBMF_STATUS_NONE, NULL);
			return -ENOMEM;
		}
	}

	obmf_config_dbg("ch_%u: reading config (%zu bytes, max_chunk=%zu) type=0x%02x\n",
			channel_id, total_config, max_chunk, channel->ch_type);

	while (config_have < total_config) {
		uint32_t offset = sizeof(struct obmf_chcfg_hdr_wire) + (uint32_t)config_have;
		size_t want = total_config - config_have;
		struct obmf_config_error_meta read_error_meta = {
			.ch_type = channel->ch_type,
		};

		read_loops++;
		if (read_loops > OBMF_CFG_MAX_READ_LOOPS) {
			obmf_config_dbg("ch_%u: read loop limit (%u bytes of %zu)\n", channel_id,
					(unsigned)config_have, total_config);

			read_error_meta.chunk_len = (uint16_t)(total_config - config_have);
			obmf_config_error_record(err, -EIO, channel_id, offset,
						 OBMF_CFG_OP_READ_CONFIG, OBMF_STATUS_NONE,
						 &read_error_meta);
			return -EIO;
		}

		if (want > max_chunk)
			want = max_chunk;
		read_error_meta.chunk_len = (uint16_t)want;

		obmf_config_dbg("ch_%u: READ offset=0x%x want=%zu (have %zu/%zu)\n", channel_id,
				offset, want, config_have, total_config);
		ret = obmf_usb_read_config(ctx, base + offset, channel->config + config_have, want,
					   &obmf_status);
		if (ret) {
			obmf_config_error_record(err, ret, channel_id, offset,
						 OBMF_CFG_OP_READ_CONFIG, obmf_status,
						 &read_error_meta);
			return ret;
		}

		config_have += want;
	}
	channel->config_len = total_config;

	ret = read_config_expected_size(channel->ch_type, channel->config, channel->config_len,
					&expected);
	if (!ret && channel->config_len < expected) {
		fprintf(stderr,
			"obmf_config: channel %u: device config is %zu bytes, this tool needs %zu\n",
			channel_id, channel->config_len, expected);
		ret = -EIO;
	}
	if (ret) {
		struct obmf_config_error_meta read_error_meta = {
			.ch_type = channel->ch_type,
			.chunk_len = channel->config_len > UINT16_MAX ?
					     UINT16_MAX :
					     (uint16_t)channel->config_len,
		};

		obmf_config_error_record(err, ret, channel_id, sizeof(struct obmf_chcfg_hdr_wire),
					 OBMF_CFG_OP_READ_CONFIG, OBMF_STATUS_NONE,
					 &read_error_meta);
		return ret;
	}
	if (channel->config_len > expected) {
		fprintf(stderr,
			"obmf_config: channel %u: Device has larger config than expected, is obmf_config out of date?\n",
			channel_id);
		channel->config_len = expected;
	}
	return 0;
}

/* False for the read-only and reserved bytes inside a channel's CONFIGURATION_DATA. */

static bool config_byte_writable(uint8_t ch_type, size_t off)
{
	switch (ch_type) {
	case OBMF_CH_TYPE_I2C_CONTROLLER:
		return off != offsetof(struct obmf_i2c_config_wire, options);
	case OBMF_CH_TYPE_GPIO: {
		size_t entry_off;
		/* The count is read-only, and so are the reserved bytes inside each entry. */
		if (off < sizeof(struct obmf_gpio_config_hdr_wire))
			return false;
		entry_off = (off - sizeof(struct obmf_gpio_config_hdr_wire)) %
			    sizeof(struct obmf_gpio_entry_wire);
		return entry_off != offsetof(struct obmf_gpio_entry_wire, reserved0) &&
		       entry_off < offsetof(struct obmf_gpio_entry_wire, reserved1);
	}
	default:
		return true;
	}
}

/*
 * A locked channel can only be overridden at runtime when RUNTIME_CONFIG_SUPPORTED is set;
 * otherwise the device ignores the writes and the apply.
 */

static int require_runtime_config(struct obmf_usb_ctx *ctx, uint8_t ch_id, uint32_t base,
				  struct obmf_config_error *err)
{
	uint16_t status = 0;
	uint8_t obmf_status = OBMF_STATUS_NONE;
	int ret;

	ret = obmf_usb_read_reg16(ctx, base + offsetof(struct obmf_chcfg_hdr_wire, status), &status,
				  &obmf_status);
	if (ret) {
		obmf_config_error_record(err, ret, ch_id,
					 offsetof(struct obmf_chcfg_hdr_wire, status),
					 OBMF_CFG_OP_READ_CHANNEL_HDR, obmf_status, NULL);
		return ret;
	}
	if ((status & OBMF_CHSTAT_CONFIG_LOCKED) && !(status & OBMF_CHSTAT_RUNTIME_SUPPORTED)) {
		fprintf(stderr,
			"obmf_config: channel %u is locked and runtime configuration is not supported\n",
			ch_id);
		obmf_config_error_record(err, -EPERM, ch_id,
					 offsetof(struct obmf_chcfg_hdr_wire, status),
					 OBMF_CFG_OP_WRITE_CONFIG, OBMF_STATUS_NONE, NULL);
		return -EPERM;
	}
	return 0;
}

/*
 * Paginated write of the channel name and the read-write bytes of CONFIGURATION_DATA, with
 * retry on transient errors. Read-only fields are never written.
 */

static int write_one_channel(struct obmf_usb_ctx *ctx, struct obmf_channel *channel,
			     struct obmf_config_error *err)
{
	size_t max_chunk = obmf_usb_write_chunk_max(ctx);
	size_t bytes_sent = 0;
	size_t total_config = channel->config_len;
	uint32_t base = channel->cfg_space_offset;
	uint8_t flags = 0;
	unsigned int loops = 0;
	uint8_t current;
	uint8_t wanted;
	uint8_t obmf_status = OBMF_STATUS_NONE;
	int ret;

	if (channel->enabled)
		flags |= OBMF_CHCTL_ENABLE;

	if (!max_chunk || !base)
		return -EINVAL;
	if (!channel->config && total_config)
		return -EINVAL;

	ret = validate_channel_wire_config(channel->ch_type, channel->config, total_config);
	if (ret) {
		struct obmf_config_error_meta write_error_meta = {
			.ch_type = channel->ch_type,
			.ch_flags = flags,
			.ch_name = channel->name,
		};

		fprintf(stderr, "obmf_config: channel %u config is invalid for type 0x%02x\n",
			channel->ch_id, channel->ch_type);
		obmf_config_error_record(err, ret, channel->ch_id,
					 sizeof(struct obmf_chcfg_hdr_wire),
					 OBMF_CFG_OP_WRITE_CONFIG, OBMF_STATUS_NONE,
					 &write_error_meta);
		return ret;
	}

	ret = require_runtime_config(ctx, channel->ch_id, base, err);
	if (ret)
		return ret;

	/* CHANNEL_NAME is read-write: write it padded to its full width. */
	{
		char name[OBMF_CH_NAME_LEN];
		struct obmf_config_error_meta name_error_meta = {
			.ch_type = channel->ch_type,
			.chunk_len = sizeof(name),
			.ch_flags = flags,
			.ch_name = channel->name,
		};

		memset(name, 0, sizeof(name));
		memcpy(name, channel->name, strnlen(channel->name, sizeof(name)));
		obmf_config_dbg("ch_%u: writing CHANNEL_NAME '%s'\n", channel->ch_id,
				channel->name);
		ret = obmf_usb_write_config(ctx, base + offsetof(struct obmf_chcfg_hdr_wire, name),
					    (const uint8_t *)name, sizeof(name), &obmf_status);
		if (ret) {
			obmf_config_error_record(err, ret, channel->ch_id,
						 offsetof(struct obmf_chcfg_hdr_wire, name),
						 OBMF_CFG_OP_WRITE_CONFIG, obmf_status,
						 &name_error_meta);
			return ret;
		}
	}

	obmf_config_dbg("ch_%u: writing config (%zu bytes, max_chunk=%zu)\n", channel->ch_id,
			total_config, max_chunk);

	while (bytes_sent < total_config) {
		uint32_t offset = sizeof(struct obmf_chcfg_hdr_wire) + (uint32_t)bytes_sent;
		size_t chunk_len = 0;
		unsigned int attempt;
		struct obmf_config_error_meta write_error_meta = {
			.ch_type = channel->ch_type,
			.ch_flags = flags,
			.ch_name = channel->name,
		};

		/* Only read-write bytes are sent; skip read-only and reserved ones. */
		if (!config_byte_writable(channel->ch_type, bytes_sent)) {
			bytes_sent++;
			continue;
		}
		while (bytes_sent + chunk_len < total_config && chunk_len < max_chunk &&
		       config_byte_writable(channel->ch_type, bytes_sent + chunk_len))
			chunk_len++;
		write_error_meta.chunk_len = (uint16_t)chunk_len;

		loops++;
		if (loops > OBMF_CFG_MAX_WRITE_LOOPS) {
			obmf_config_error_record(err, -EIO, channel->ch_id, offset,
						 OBMF_CFG_OP_WRITE_CONFIG, OBMF_STATUS_NONE,
						 &write_error_meta);
			return -EIO;
		}

		obmf_config_dbg("ch_%u: WRITE offset=0x%x len=%zu (%zu/%zu)\n", channel->ch_id,
				offset, chunk_len, bytes_sent, total_config);

		ret = -ETIMEDOUT;
		for (attempt = 0; attempt < OBMF_USB_EXCHANGE_RETRIES; attempt++) {
			if (attempt > 0)
				obmf_config_dbg("ch_%u: write retry %u\n", channel->ch_id, attempt);
			ret = obmf_usb_write_config(ctx, base + offset,
						    channel->config + bytes_sent, chunk_len,
						    &obmf_status);
			if (!ret || !obmf_usb_error_retriable(ret))
				break;
		}

		if (ret) {
			obmf_config_error_record(err, ret, channel->ch_id, offset,
						 OBMF_CFG_OP_WRITE_CONFIG, obmf_status,
						 &write_error_meta);
			return ret;
		}

		bytes_sent += chunk_len;
	}

	/*
	 * Read-modify-write: the same byte holds the SDA/SCL override bits, which are not set
	 * from YAML. Only auto_bus_recovery_enable is applied.
	 */
	if (channel->ch_type == OBMF_CH_TYPE_I2C_CONTROLLER && channel->specific_control_known) {
		struct obmf_config_error_meta ctl_error_meta = {
			.ch_type = channel->ch_type,
			.chunk_len = 1,
			.ch_flags = flags,
			.ch_name = channel->name,
		};

		ret = obmf_usb_read_config(ctx,
					   base + offsetof(struct obmf_chcfg_hdr_wire,
							   specific_control),
					   &current, 1, &obmf_status);
		if (!ret) {
			wanted = (uint8_t)((current & ~OBMF_I2C_CTL_AUTO_BUS_RECOVERY_ENABLE) |
					   (channel->specific_control &
					    OBMF_I2C_CTL_AUTO_BUS_RECOVERY_ENABLE));
			if (wanted != current)
				ret = obmf_usb_write_config(ctx,
							    base + offsetof(struct obmf_chcfg_hdr_wire,
									    specific_control),
							    &wanted, 1, &obmf_status);
		}
		if (ret) {
			obmf_config_error_record(err, ret, channel->ch_id,
						 offsetof(struct obmf_chcfg_hdr_wire,
							  specific_control),
						 OBMF_CFG_OP_WRITE_CHANNEL_CONTROL, obmf_status,
						 &ctl_error_meta);
			return ret;
		}
	}
	return 0;
}

/* Wait between CHANNEL_STATUS / CONFIG_STATUS polls. */

static void poll_delay(void)
{
	struct timespec ts = { .tv_sec = 0, .tv_nsec = OBMF_APPLY_POLL_MS * 1000000L };

	nanosleep(&ts, NULL);
}

/*
 * Enable (as in ch) plus APPLY_CONFIGURATION, wait for the apply bit to clear, then for
 * CONFIGURATION_VALID.
 */

int obmf_usb_apply_channel(struct obmf_usb_ctx *ctx, const struct obmf_channel *ch,
			   struct obmf_config_error *err)
{
	struct obmf_config_error_meta meta;
	uint32_t base;
	uint16_t control;
	uint16_t status = 0;
	uint8_t obmf_status = OBMF_STATUS_NONE;
	uint64_t deadline;
	int ret;

	if (!ctx || !ch || !ch->cfg_space_offset)
		return -EINVAL;
	base = ch->cfg_space_offset;

	/* Exact value, never read-modify-write: RUNTIME_CONFIG_DISABLE stays 0. */
	control = (uint16_t)((ch->enabled ? OBMF_CHCTL_ENABLE : 0) | OBMF_CHCTL_APPLY);
	meta.ch_type = ch->ch_type;
	meta.chunk_len = 2;
	meta.ch_flags = (uint8_t)control;
	meta.ch_name = ch->name;

	obmf_config_dbg("ch_%u: apply (CHANNEL_CONTROL=0x%04x)\n", ch->ch_id, control);
	ret = obmf_usb_write_reg16(ctx, base + offsetof(struct obmf_chcfg_hdr_wire, control),
				   control, &obmf_status);
	if (ret) {
		obmf_config_error_record(err, ret, ch->ch_id,
					 offsetof(struct obmf_chcfg_hdr_wire, control),
					 OBMF_CFG_OP_WRITE_CHANNEL_CONTROL, obmf_status, &meta);
		return ret;
	}

	/* The wait is bounded by wall-clock time: each poll can itself take up to a USB timeout. */
	deadline = monotonic_cntr_ms_gettime() + OBMF_APPLY_TIMEOUT_MS;
	do {
		/*
		 * A device that already runs a valid default configuration reports
		 * CONFIGURATION_VALID before the new apply has happened, so the status is only
		 * trusted once APPLY_CONFIGURATION (write-1, self-clearing) has cleared.
		 */
		ret = obmf_usb_read_reg16(ctx, base + offsetof(struct obmf_chcfg_hdr_wire, control),
					  &control, &obmf_status);
		if (ret) {
			obmf_config_error_record(err, ret, ch->ch_id,
						 offsetof(struct obmf_chcfg_hdr_wire, control),
						 OBMF_CFG_OP_APPLY_CHANNEL, obmf_status, &meta);
			return ret;
		}
		if (!(control & OBMF_CHCTL_APPLY)) {
			ret = obmf_usb_read_reg16(ctx,
						  base + offsetof(struct obmf_chcfg_hdr_wire,
								  status),
						  &status, &obmf_status);
			if (ret) {
				obmf_config_error_record(err, ret, ch->ch_id,
							 offsetof(struct obmf_chcfg_hdr_wire,
								  status),
							 OBMF_CFG_OP_APPLY_CHANNEL, obmf_status,
							 &meta);
				return ret;
			}
			if (status & OBMF_CHSTAT_ERROR)
				break;
			if (status & OBMF_CHSTAT_CONFIG_VALID) {
				if (!!(status & OBMF_CHSTAT_ENABLED) != ch->enabled) {
					fprintf(stderr,
						"obmf_config: channel %u: CHANNEL_ENABLED is %s after apply, expected %s\n",
						ch->ch_id,
						(status & OBMF_CHSTAT_ENABLED) ? "1" : "0",
						ch->enabled ? "1" : "0");
					obmf_config_error_record(err, -EIO, ch->ch_id,
								 offsetof(struct obmf_chcfg_hdr_wire,
									  status),
								 OBMF_CFG_OP_APPLY_CHANNEL,
								 OBMF_STATUS_NONE, &meta);
					return -EIO;
				}
				return 0;
			}
		}
		poll_delay();
	} while (monotonic_cntr_ms_gettime() < deadline);

	if (control & OBMF_CHCTL_APPLY) {
		fprintf(stderr,
			"obmf_config: channel %u: APPLY_CONFIGURATION did not clear before timeout\n",
			ch->ch_id);
		obmf_config_error_record(err, -ETIMEDOUT, ch->ch_id,
					 offsetof(struct obmf_chcfg_hdr_wire, control),
					 OBMF_CFG_OP_APPLY_CHANNEL, OBMF_STATUS_NONE, &meta);
		return -ETIMEDOUT;
	}

	ret = (status & OBMF_CHSTAT_ERROR) ? -EIO : -ETIMEDOUT;
	fprintf(stderr, "obmf_config: channel %u: configuration %s (health: %s)\n", ch->ch_id,
		(status & OBMF_CHSTAT_ERROR) ? "rejected" : "not valid before timeout",
		obmf_health_str((uint8_t)status));
	obmf_config_error_record(err, ret, ch->ch_id, offsetof(struct obmf_chcfg_hdr_wire, status),
				 OBMF_CFG_OP_APPLY_CHANNEL, OBMF_STATUS_NONE, &meta);
	if (err)
		err->health_status = status & OBMF_CHSTAT_HEALTH_MASK;
	return ret;
}

/*
 * Apply Channel 0 (device name and vendor_config): write CONFIG_CONTROL[APPLY_CONFIGURATION], wait
 * for it to clear, then for CONFIG_STATUS[CONFIGURATION_VALID]. Channel 0 has no error bit.
 *
 * *rejected (may be NULL) is set to true only when the device answered the apply-register write
 * with an error status, so the apply was certainly not accepted and the buffered bytes are still
 * only buffered. Any other failure (transport error or timeout on the write, or a failure while
 * waiting for completion) leaves it false: the apply may or may not have been accepted.
 */

static int apply_ch0_reg(struct obmf_usb_ctx *ctx, struct obmf_config_error *err, bool *rejected)
{
	struct obmf_config_error_meta meta = {
		.ch_type = OBMF_CH_TYPE_CONFIG,
		.chunk_len = 2,
	};
	uint16_t control = OBMF_CFGCTL_APPLY;
	uint16_t status = 0;
	uint8_t obmf_status = OBMF_STATUS_NONE;
	uint64_t deadline;
	int ret;

	if (rejected)
		*rejected = false;
	if (!ctx)
		return -EINVAL;

	obmf_config_dbg("ch_0: apply (CONFIG_CONTROL=0x%04x)\n", control);
	ret = obmf_usb_write_reg16(ctx, offsetof(struct obmf_ch0_regs_wire, config_control),
				   control, &obmf_status);
	if (ret) {
		if (rejected && obmf_status != OBMF_STATUS_NONE)
			*rejected = true;
		obmf_config_error_record(err, ret, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, config_control),
					 OBMF_CFG_OP_APPLY_CHANNEL, obmf_status, &meta);
		return ret;
	}

	deadline = monotonic_cntr_ms_gettime() + OBMF_APPLY_TIMEOUT_MS;
	do {
		/* CONFIGURATION_VALID is only trusted once the self-clearing apply bit has cleared.
		 */
		ret = obmf_usb_read_reg16(ctx, offsetof(struct obmf_ch0_regs_wire, config_control),
					  &control, &obmf_status);
		if (ret) {
			obmf_config_error_record(err, ret, OBMF_CH0_ID,
						 offsetof(struct obmf_ch0_regs_wire,
							  config_control),
						 OBMF_CFG_OP_APPLY_CHANNEL, obmf_status, &meta);
			return ret;
		}
		if (!(control & OBMF_CFGCTL_APPLY)) {
			ret = obmf_usb_read_config_status(ctx, &status, &obmf_status);
			if (ret) {
				obmf_config_error_record(err, ret, OBMF_CH0_ID,
							 offsetof(struct obmf_ch0_regs_wire,
								  config_status),
							 OBMF_CFG_OP_APPLY_CHANNEL, obmf_status,
							 &meta);
				return ret;
			}
			if (status & OBMF_CFGSTAT_CONFIG_VALID)
				return 0;
		}
		poll_delay();
	} while (monotonic_cntr_ms_gettime() < deadline);

	if (control & OBMF_CFGCTL_APPLY)
		fprintf(stderr,
			"obmf_config: channel 0: APPLY_CONFIGURATION did not clear before timeout\n");
	else
		fprintf(stderr, "obmf_config: channel 0: configuration not valid before timeout\n");
	obmf_config_error_record(err, -ETIMEDOUT, OBMF_CH0_ID,
				 offsetof(struct obmf_ch0_regs_wire, config_status),
				 OBMF_CFG_OP_APPLY_CHANNEL, OBMF_STATUS_NONE, &meta);
	return -ETIMEDOUT;
}

int obmf_usb_apply_ch0(struct obmf_usb_ctx *ctx, struct obmf_config_error *err)
{
	return apply_ch0_reg(ctx, err, NULL);
}

/*
 * Mark Channel 0 (device.lock_request) and every channel with lock_request, then issue the
 * global commit (CONFIG_CONTROL[MANUF_CONFIG_LOCK_COMMIT]) and wait for it to complete, then verify
 * CONFIGURATION_LOCKED on each selected item. IRREVERSIBLE; the caller must have confirmed.
 * Channels must have been through obmf_usb_write_all_channels() (it fills cfg_space_offset).
 */

int obmf_usb_commit_lock(struct obmf_usb_ctx *ctx, const struct obmf_config *cfg,
			 struct obmf_config_error *err)
{
	unsigned int channel_id;
	unsigned int selected = 0;
	uint64_t deadline;
	uint16_t config_status = 0;
	uint16_t control = 0;
	uint16_t chstat = 0;
	uint8_t obmf_status = OBMF_STATUS_NONE;
	int ret;

	if (!ctx || !cfg)
		return -EINVAL;
	if (err)
		obmf_config_error_init(err);

	if (cfg->device.lock_request)
		selected++;
	for (channel_id = 1; channel_id < OBMF_MAX_CHANNELS; channel_id++) {
		if (cfg->channels[channel_id].present && cfg->channels[channel_id].lock_request) {
			if (!cfg->channels[channel_id].cfg_space_offset)
				return -EINVAL;
			selected++;
		}
	}
	if (!selected) {
		fprintf(stderr,
			"obmf_config: commit_lock is set but device and channels have no lock_request\n");
		return -EINVAL;
	}

	ret = obmf_usb_read_config_status(ctx, &config_status, &obmf_status);
	if (ret) {
		obmf_config_error_record(err, ret, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, config_status),
					 OBMF_CFG_OP_READ_CONFIG_STATUS, obmf_status, NULL);
		return ret;
	}
	if (config_status & OBMF_CFGSTAT_LOCKED) {
		fprintf(stderr, "obmf_config: device config is already locked\n");
		obmf_config_error_record(err, -EPERM, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, config_status),
					 OBMF_CFG_OP_COMMIT_LOCK, OBMF_STATUS_NONE, NULL);
		return -EPERM;
	}
	if (!(config_status & OBMF_CFGSTAT_LOCK_SUPPORTED)) {
		fprintf(stderr, "obmf_config: device does not support configuration locking\n");
		obmf_config_error_record(err, -EOPNOTSUPP, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, config_status),
					 OBMF_CFG_OP_COMMIT_LOCK, OBMF_STATUS_NONE, NULL);
		return -EOPNOTSUPP;
	}

	for (channel_id = 1; channel_id < OBMF_MAX_CHANNELS; channel_id++) {
		const struct obmf_channel *channel = &cfg->channels[channel_id];
		struct obmf_config_error_meta meta = {
			.ch_type = channel->ch_type,
			.chunk_len = 1,
			.ch_name = channel->name,
		};

		if (!channel->present || !channel->lock_request)
			continue;

		obmf_config_dbg("ch_%u: selecting for lock\n", channel_id);
		/*
		 * Exact value, never read-modify-write. CHANNEL_ENABLE is an apply option, not a
		 * level, so it is not repeated here; RUNTIME_CONFIG_DISABLE stays 0.
		 */
		control = OBMF_CHCTL_LOCK_REQUEST;
		ret = obmf_usb_write_reg16(ctx,
					   channel->cfg_space_offset +
						   offsetof(struct obmf_chcfg_hdr_wire, control),
					   control, &obmf_status);
		if (ret) {
			obmf_config_error_record(err, ret, (uint8_t)channel_id,
						 offsetof(struct obmf_chcfg_hdr_wire, control),
						 OBMF_CFG_OP_SELECT_LOCK, obmf_status, &meta);
			return ret;
		}
	}

	/* Channel 0 is selected only when device.lock_request is set. Select, then commit. */
	if (cfg->device.lock_request) {
		obmf_config_dbg("ch_0: selecting for lock\n");
		ret = obmf_usb_write_reg16(ctx, offsetof(struct obmf_ch0_regs_wire, config_control),
					   OBMF_CFGCTL_LOCK_REQUEST, &obmf_status);
		if (ret) {
			obmf_config_error_record(err, ret, OBMF_CH0_ID,
						 offsetof(struct obmf_ch0_regs_wire,
							  config_control),
						 OBMF_CFG_OP_SELECT_LOCK, obmf_status, NULL);
			return ret;
		}
	}

	obmf_config_dbg("commit_lock: global commit for %u selected item(s)\n", selected);
	ret = obmf_usb_write_reg16(ctx, offsetof(struct obmf_ch0_regs_wire, config_control),
				   OBMF_CFGCTL_LOCK_COMMIT, &obmf_status);
	if (ret) {
		obmf_config_error_record(err, ret, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, config_control),
					 OBMF_CFG_OP_COMMIT_LOCK, obmf_status, NULL);
		return ret;
	}

	/*
	 * MANUF_CONFIG_LOCKED is set only when Channel 0 and every channel are locked, so a
	 * partial selection never sets it. Wait for the commit trigger to self-clear instead.
	 */
	deadline = monotonic_cntr_ms_gettime() + OBMF_APPLY_TIMEOUT_MS;
	do {
		ret = obmf_usb_read_reg16(ctx, offsetof(struct obmf_ch0_regs_wire, config_control),
					  &control, &obmf_status);
		if (ret) {
			obmf_config_error_record(err, ret, OBMF_CH0_ID,
						 offsetof(struct obmf_ch0_regs_wire,
							  config_control),
						 OBMF_CFG_OP_COMMIT_LOCK, obmf_status, NULL);
			return ret;
		}
		if (!(control & OBMF_CFGCTL_LOCK_COMMIT))
			break;
		poll_delay();
	} while (monotonic_cntr_ms_gettime() < deadline);
	if (control & OBMF_CFGCTL_LOCK_COMMIT) {
		fprintf(stderr,
			"obmf_config: MANUF_CONFIG_LOCK_COMMIT did not clear before timeout\n");
		obmf_config_error_record(err, -ETIMEDOUT, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, config_control),
					 OBMF_CFG_OP_COMMIT_LOCK, OBMF_STATUS_NONE, NULL);
		return -ETIMEDOUT;
	}

	/* Channel 0 is only checked when it was selected. */
	if (cfg->device.lock_request) {
		ret = obmf_usb_read_config_status(ctx, &config_status, &obmf_status);
		if (!ret && !(config_status & OBMF_CFGSTAT_CONFIG_LOCKED)) {
			fprintf(stderr, "obmf_config: Channel 0 not reported as locked\n");
			ret = -EIO;
			obmf_status = OBMF_STATUS_NONE;
		}
		if (ret) {
			obmf_config_error_record(err, ret, OBMF_CH0_ID,
						 offsetof(struct obmf_ch0_regs_wire, config_status),
						 OBMF_CFG_OP_COMMIT_LOCK, obmf_status, NULL);
			return ret;
		}
	}

	for (channel_id = 1; channel_id < OBMF_MAX_CHANNELS; channel_id++) {
		const struct obmf_channel *channel = &cfg->channels[channel_id];
		struct obmf_config_error_meta meta = {
			.ch_type = channel->ch_type,
			.chunk_len = 1,
			.ch_name = channel->name,
		};

		if (!channel->present || !channel->lock_request)
			continue;

		ret = obmf_usb_read_reg16(ctx,
					  channel->cfg_space_offset +
						  offsetof(struct obmf_chcfg_hdr_wire, status),
					  &chstat, &obmf_status);
		if (!ret && !(chstat & OBMF_CHSTAT_CONFIG_LOCKED)) {
			fprintf(stderr, "obmf_config: channel %u: not reported as locked\n",
				channel_id);
			ret = -EIO;
			obmf_status = OBMF_STATUS_NONE;
		}
		if (ret) {
			obmf_config_error_record(err, ret, (uint8_t)channel_id,
						 offsetof(struct obmf_chcfg_hdr_wire, status),
						 OBMF_CFG_OP_COMMIT_LOCK, obmf_status, &meta);
			return ret;
		}
	}
	return 0;
}

/*
 * Check that a YAML channel exists on the device with the same type and CONFIG_SIZE.
 * Fills channel->cfg_space_offset for the write pass. Nothing is written.
 */

static int check_channel_on_device(struct obmf_usb_ctx *ctx, struct obmf_channel *channel,
				   const struct obmf_device_info *device,
				   struct obmf_config_error *err)
{
	struct obmf_config_error_meta meta = {
		.ch_type = channel->ch_type,
		.ch_name = channel->name,
	};
	struct obmf_chcfg_hdr_wire hdr;
	uint32_t base = 0;
	int ret;

	if (channel->ch_id > device->num_channels) {
		fprintf(stderr, "obmf_config: YAML channel %u is not on the device (it has %u)\n",
			channel->ch_id, device->num_channels);
		obmf_config_error_record(err, -EINVAL, channel->ch_id, 0, OBMF_CFG_OP_WRITE_CONFIG,
					 OBMF_STATUS_NONE, &meta);
		return -EINVAL;
	}

	ret = read_channel_header(ctx, channel->ch_id, &base, &hdr, err);
	if (ret)
		return ret;
	if (!base) {
		fprintf(stderr, "obmf_config: YAML channel %u is not implemented on the device\n",
			channel->ch_id);
		obmf_config_error_record(err, -EINVAL, channel->ch_id, 0, OBMF_CFG_OP_WRITE_CONFIG,
					 OBMF_STATUS_NONE, &meta);
		return -EINVAL;
	}
	if (hdr.type != channel->ch_type) {
		fprintf(stderr, "obmf_config: channel %u: device type is %s, YAML says %s\n",
			channel->ch_id, obmf_channel_type_str(hdr.type),
			obmf_channel_type_str(channel->ch_type));
		obmf_config_error_record(err, -EINVAL, channel->ch_id,
					 offsetof(struct obmf_chcfg_hdr_wire, type),
					 OBMF_CFG_OP_WRITE_CONFIG, OBMF_STATUS_NONE, &meta);
		return -EINVAL;
	}
	if (obmf_le32(hdr.config_size) != channel->config_len) {
		if (channel->ch_type == OBMF_CH_TYPE_GPIO &&
		    obmf_le32(hdr.config_size) >= sizeof(struct obmf_gpio_config_hdr_wire) &&
		    channel->config_len >= sizeof(struct obmf_gpio_config_hdr_wire))
			fprintf(stderr,
				"obmf_config: channel %u: device has %zu GPIOs, YAML lists %zu; list every GPIO (set unused ones to direction: disabled)\n",
				channel->ch_id,
				(obmf_le32(hdr.config_size) -
				 sizeof(struct obmf_gpio_config_hdr_wire)) /
					sizeof(struct obmf_gpio_entry_wire),
				(channel->config_len - sizeof(struct obmf_gpio_config_hdr_wire)) /
					sizeof(struct obmf_gpio_entry_wire));
		else
			fprintf(stderr,
				"obmf_config: channel %u: device CONFIG_SIZE is %u, YAML provides %zu bytes\n",
				channel->ch_id, obmf_le32(hdr.config_size), channel->config_len);
		obmf_config_error_record(err, -EINVAL, channel->ch_id,
					 offsetof(struct obmf_chcfg_hdr_wire, config_size),
					 OBMF_CFG_OP_WRITE_CONFIG, OBMF_STATUS_NONE, &meta);
		return -EINVAL;
	}

	channel->cfg_space_offset = base;
	return 0;
}

/* Read device info, then every supported channel listed in the offset table into cfg. */

int obmf_usb_read_all_channels(struct obmf_usb_ctx *ctx, struct obmf_config *cfg,
			       struct obmf_config_error *err)
{
	unsigned int channel_id;
	int ret;

	if (!ctx || !cfg)
		return -EINVAL;
	if (err)
		obmf_config_error_init(err);

	obmf_config_dbg("read_all: reading device info\n");
	ret = obmf_usb_read_device_info(ctx, &cfg->device, err);
	if (ret)
		return ret;

	if (!cfg->device.num_channels) {
		obmf_config_dbg("read_all: device reports 0 channels\n");
		return 0;
	}
	obmf_config_dbg("read_all: device reports %u channels (excl. ch0)\n",
			cfg->device.num_channels);

	for (channel_id = 1; channel_id <= cfg->device.num_channels; channel_id++) {
		obmf_config_dbg("read_all: reading ch_%u\n", channel_id);
		ret = read_one_channel(ctx, (uint8_t)channel_id, cfg, err);
		if (ret)
			return ret;
	}
	return 0;
}

/*
 * Checks that the vendor_config can be written to this device: it has a vendor region, Channel
 * 0 accepts runtime writes, and the blob does not run past the 32-bit address space (the length
 * of the region itself is not known). Run before anything is written.
 */

static int check_vendor_config(const struct obmf_device_info *device,
			       const struct obmf_vendor_config *vendor,
			       struct obmf_config_error *err)
{
	if (!device->vendor_cfg_offset) {
		fprintf(stderr,
			"obmf_config: YAML has vendor_config but the device reports no vendor configuration region\n");
		obmf_config_error_record(err, -EOPNOTSUPP, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, vendor_cfg_offset),
					 OBMF_CFG_OP_WRITE_VENDOR, OBMF_STATUS_NONE, NULL);
		return -EOPNOTSUPP;
	}
	if ((device->config_status & OBMF_CFGSTAT_CONFIG_LOCKED) &&
	    !(device->config_status & OBMF_CFGSTAT_RUNTIME_SUPPORTED)) {
		fprintf(stderr,
			"obmf_config: Channel 0 is locked and runtime configuration is not supported\n");
		obmf_config_error_record(err, -EPERM, OBMF_CH0_ID, 0, OBMF_CFG_OP_WRITE_VENDOR,
					 OBMF_STATUS_NONE, NULL);
		return -EPERM;
	}
	if ((uint64_t)device->vendor_cfg_offset + vendor->len > UINT32_MAX) {
		fprintf(stderr,
			"obmf_config: vendor_config does not fit below the 32-bit address limit\n");
		obmf_config_error_record(err, -ERANGE, OBMF_CH0_ID, 0, OBMF_CFG_OP_WRITE_VENDOR,
					 OBMF_STATUS_NONE, NULL);
		return -ERANGE;
	}
	return 0;
}

/*
 * Write len bytes at the start of the vendor region in transport-sized chunks, retrying each
 * chunk. err may be NULL, which is how a failed write is undone without replacing the
 * original error.
 */

static int write_vendor_blob(struct obmf_usb_ctx *ctx, const struct obmf_device_info *device,
			     const uint8_t *data, size_t len, struct obmf_config_error *err)
{
	size_t max_chunk = obmf_usb_write_chunk_max(ctx);
	size_t sent = 0;
	int ret;

	if (!max_chunk)
		return -EINVAL;

	while (sent < len) {
		struct obmf_config_error_meta meta = { .ch_type = OBMF_CH_TYPE_CONFIG };
		uint8_t obmf_status = OBMF_STATUS_NONE;
		size_t chunk = len - sent;
		unsigned int attempt;

		if (chunk > max_chunk)
			chunk = max_chunk;
		meta.chunk_len = (uint16_t)chunk;

		obmf_config_dbg("vendor: WRITE offset=0x%zx len=%zu\n", sent, chunk);
		ret = -ETIMEDOUT;
		for (attempt = 0; attempt < OBMF_USB_EXCHANGE_RETRIES; attempt++) {
			if (attempt > 0)
				obmf_config_dbg("vendor: write retry %u\n", attempt);
			ret = obmf_usb_write_config(ctx, device->vendor_cfg_offset + (uint32_t)sent,
						    data + sent, chunk, &obmf_status);
			if (!ret || !obmf_usb_error_retriable(ret))
				break;
		}
		if (ret) {
			obmf_config_error_record(err, ret, OBMF_CH0_ID, (uint32_t)sent,
						 OBMF_CFG_OP_WRITE_VENDOR, obmf_status, &meta);
			return ret;
		}
		sent += chunk;
	}
	return 0;
}

/* Read len bytes from the start of the vendor region in transport-sized chunks. */

static int read_vendor_blob(struct obmf_usb_ctx *ctx, const struct obmf_device_info *device,
			    uint8_t *data, size_t len, struct obmf_config_error *err)
{
	size_t max_chunk = obmf_usb_read_chunk_max(ctx);
	size_t done = 0;
	int ret;

	if (!max_chunk)
		return -EINVAL;

	while (done < len) {
		struct obmf_config_error_meta meta = { .ch_type = OBMF_CH_TYPE_CONFIG };
		uint8_t obmf_status = OBMF_STATUS_NONE;
		size_t chunk = len - done;

		if (chunk > max_chunk)
			chunk = max_chunk;
		meta.chunk_len = (uint16_t)chunk;

		obmf_config_dbg("vendor: READ offset=0x%zx len=%zu\n", done, chunk);
		ret = obmf_usb_read_config(ctx, device->vendor_cfg_offset + (uint32_t)done,
					   data + done, chunk, &obmf_status);
		if (ret) {
			obmf_config_error_record(err, ret, OBMF_CH0_ID, (uint32_t)done,
						 OBMF_CFG_OP_READ_VENDOR, obmf_status, &meta);
			return ret;
		}
		done += chunk;
	}
	return 0;
}

/* Write DEVICE_NAME; the device buffers it until the Channel 0 apply. err may be NULL. */

static int write_device_name(struct obmf_usb_ctx *ctx, const char *name,
			     struct obmf_config_error *err)
{
	char buf[OBMF_DEVICE_NAME_LEN];
	struct obmf_config_error_meta meta = { .chunk_len = sizeof(buf) };
	uint8_t obmf_status = OBMF_STATUS_NONE;
	int ret;

	memset(buf, 0, sizeof(buf));
	memcpy(buf, name, strnlen(name, sizeof(buf) - 1));
	obmf_config_dbg("write_all: writing DEVICE_NAME '%s'\n", name);
	ret = obmf_usb_write_config(ctx, offsetof(struct obmf_ch0_regs_wire, device_name),
				    (const uint8_t *)buf, sizeof(buf), &obmf_status);
	if (ret)
		obmf_config_error_record(err, ret, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, device_name),
					 OBMF_CFG_OP_WRITE_CONFIG, obmf_status, &meta);
	return ret;
}

/*
 * Write the read-write Channel 0 fields the YAML sets, DEVICE_NAME and the vendor_config blob,
 * and apply them with one CONFIG_CONTROL[APPLY_CONFIGURATION]. The device buffers both until
 * then, and an apply commits everything buffered, so a write that fails part-way must not leave
 * bytes behind for a later apply. The values the device currently holds (reads return the
 * applied values) are read first, and written back if any write fails. check_vendor_config()
 * must have passed. The bytes are written as given, never read-modify-write.
 */

static int write_ch0_fields(struct obmf_usb_ctx *ctx, const struct obmf_config *cfg,
			    const struct obmf_device_info *device, struct obmf_config_error *err)
{
	bool write_name = cfg->device.name[0] && strcmp(cfg->device.name, device->name) != 0;
	bool write_vendor = cfg->vendor.present;
	bool name_attempted = false;
	uint8_t snapshot[OBMF_VENDOR_MAX_BYTES];
	int ret = 0;

	if (!write_name && !write_vendor)
		return 0;

	if (write_name && (device->config_status & OBMF_CFGSTAT_CONFIG_LOCKED) &&
	    !(device->config_status & OBMF_CFGSTAT_RUNTIME_SUPPORTED)) {
		struct obmf_config_error_meta name_error_meta = { .chunk_len =
									  OBMF_DEVICE_NAME_LEN };

		fprintf(stderr,
			"obmf_config: Channel 0 is locked and runtime configuration is not supported\n");
		obmf_config_error_record(err, -EPERM, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, device_name),
					 OBMF_CFG_OP_WRITE_CONFIG, OBMF_STATUS_NONE,
					 &name_error_meta);
		return -EPERM;
	}

	if (write_vendor) {
		/* Nothing has been written yet, so failing here leaves the device untouched. */
		ret = read_vendor_blob(ctx, device, snapshot, cfg->vendor.len, err);
		if (ret) {
			fprintf(stderr,
				"obmf_config: cannot read the vendor region before writing it (needed to undo a failed write); vendor_config not written\n");
			return ret;
		}
		ret = write_vendor_blob(ctx, device, cfg->vendor.data, cfg->vendor.len, err);
	}
	if (!ret && write_name) {
		name_attempted = true;
		ret = write_device_name(ctx, cfg->device.name, err);
	}

	if (!ret) {
		bool rejected = false;

		ret = apply_ch0_reg(ctx, err, &rejected);
		if (!ret)
			return 0;
		if (!rejected) {
			/* The apply may have been accepted or not, so the buffered bytes cannot be
			 * told from the applied ones. Writing the old values back could race with
			 * an apply in progress, so do not try: a reset is the only clean state.
			 */
			fprintf(stderr,
				"obmf_config: warning: the Channel 0 apply failed and its outcome is unknown (%s); the buffered Channel 0 bytes may still be pending. Reset the device before the next Channel 0 write\n",
				strerror(-ret));
			return ret;
		}
		/* The device refused the apply: the new bytes are still only buffered. Undo them.
		 */
	}

	/* Undo with err NULL so the original error is kept. The first failure stops it. */
	{
		int undo_ret = 0;

		if (write_vendor)
			undo_ret = write_vendor_blob(ctx, device, snapshot, cfg->vendor.len, NULL);
		if (!undo_ret && name_attempted)
			undo_ret = write_device_name(ctx, device->name, NULL);
		if (undo_ret)
			fprintf(stderr,
				"obmf_config: warning: could not undo the failed Channel 0 write (%s); partial bytes may still be buffered. Reset the device before applying anything else on Channel 0\n",
				strerror(-undo_ret));
		else
			fprintf(stderr,
				"obmf_config: Channel 0 write failed; the buffered Channel 0 fields were restored to their previous values\n");
	}
	return ret;
}

/*
 * Check every YAML channel against the device, then write and apply each. Nothing is written
 * if any check fails. A locked device is refused only when a commit was requested: runtime
 * writes stay allowed after the lock but are never persisted. The device name and
 * vendor_config are applied together.
 */

int obmf_usb_write_all_channels(struct obmf_usb_ctx *ctx, struct obmf_config *cfg,
				struct obmf_config_error *err)
{
	struct obmf_device_info device;
	unsigned int channel_id;
	unsigned int selected = 0;
	uint16_t config_control = 0;
	uint8_t obmf_status = OBMF_STATUS_NONE;
	int ret;

	if (!ctx || !cfg)
		return -EINVAL;
	if (err)
		obmf_config_error_init(err);

	/* main() already skips a vendor_config for another hub; this is a safety net for other
	 * callers. */
	if (cfg->vendor.present && !obmf_vendor_config_matches(&cfg->vendor, ctx->vid, ctx->pid)) {
		obmf_config_dbg("write_all: vendor_config is for another hub, skipping it\n");
		cfg->vendor.present = false;
	}

	obmf_config_dbg("write_all: reading device info\n");
	ret = obmf_usb_read_device_info(ctx, &device, err);
	if (ret)
		return ret;

	if (device.config_status & OBMF_CFGSTAT_LOCKED) {
		if (cfg->commit_lock) {
			fprintf(stderr, "obmf_config: device config is locked; cannot commit\n");
			obmf_config_error_record(err, -EPERM, OBMF_CH0_ID,
						 offsetof(struct obmf_ch0_regs_wire, config_status),
						 OBMF_CFG_OP_READ_CONFIG_STATUS, OBMF_STATUS_NONE,
						 NULL);
			return -EPERM;
		}
		fprintf(stderr,
			"obmf_config: device config is locked; applying runtime configuration only\n");
	}
	if (cfg->commit_lock && !(device.config_status & OBMF_CFGSTAT_LOCK_SUPPORTED)) {
		fprintf(stderr, "obmf_config: device does not support configuration locking\n");
		obmf_config_error_record(err, -EOPNOTSUPP, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, config_status),
					 OBMF_CFG_OP_READ_CONFIG_STATUS, OBMF_STATUS_NONE, NULL);
		return -EOPNOTSUPP;
	}

	/*
	 * MANUF_PERSIST_ON_APPLY makes the next APPLY_CONFIGURATION save to non-volatile memory.
	 * It self-clears on apply and reset, and the device ignores it when locking is unsupported
	 * or the config is already locked.
	 */
	ret = obmf_usb_read_reg16(ctx, offsetof(struct obmf_ch0_regs_wire, config_control),
				  &config_control, &obmf_status);
	if (ret) {
		obmf_config_error_record(err, ret, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, config_control),
					 OBMF_CFG_OP_READ_CONFIG_STATUS, obmf_status, NULL);
		return ret;
	}
	if ((config_control & OBMF_CFGCTL_PERSIST_ON_APPLY) &&
	    (device.config_status & OBMF_CFGSTAT_LOCK_SUPPORTED) &&
	    !(device.config_status & OBMF_CFGSTAT_LOCKED)) {
		fprintf(stderr,
			"obmf_config: MANUF_PERSIST_ON_APPLY is set; the next apply would save to non-volatile memory. Reset the device and retry\n");
		obmf_config_error_record(err, -EBUSY, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, config_control),
					 OBMF_CFG_OP_READ_CONFIG_STATUS, OBMF_STATUS_NONE, NULL);
		return -EBUSY;
	}

	if (cfg->device.lock_request)
		selected++;
	for (channel_id = 1; channel_id < OBMF_MAX_CHANNELS; channel_id++) {
		if (!cfg->channels[channel_id].present)
			continue;
		if (cfg->channels[channel_id].lock_request)
			selected++;
		ret = check_channel_on_device(ctx, &cfg->channels[channel_id], &device, err);
		if (ret)
			return ret;
	}
	if (cfg->commit_lock && !selected) {
		fprintf(stderr,
			"obmf_config: commit_lock is set but device and channels have no lock_request\n");
		obmf_config_error_record(err, -EINVAL, OBMF_CH0_ID, 0, OBMF_CFG_OP_VALIDATE_CH0,
					 OBMF_STATUS_NONE, NULL);
		return -EINVAL;
	}
	if (cfg->vendor.present) {
		ret = check_vendor_config(&device, &cfg->vendor, err);
		if (ret)
			return ret;
	}

	/* DEVICE_NAME and the vendor_config blob are read-write Channel 0 fields, applied together.
	 */
	ret = write_ch0_fields(ctx, cfg, &device, err);
	if (ret)
		return ret;

	for (channel_id = 1; channel_id < OBMF_MAX_CHANNELS; channel_id++) {
		if (!cfg->channels[channel_id].present)
			continue;

		obmf_config_dbg("write_all: writing ch_%u\n", channel_id);
		ret = write_one_channel(ctx, &cfg->channels[channel_id], err);
		if (ret)
			return ret;
		ret = obmf_usb_apply_channel(ctx, &cfg->channels[channel_id], err);
		if (ret)
			return ret;
	}
	return 0;
}

/*
 * Read back the vendor_config blob and compare it with the YAML bytes. Reads return the applied
 * value, so this only makes sense after the Channel 0 apply.
 */

int obmf_usb_verify_vendor_config(struct obmf_usb_ctx *ctx, const struct obmf_config *cfg,
				  FILE *output, unsigned int *mismatches,
				  struct obmf_config_error *err)
{
	struct obmf_device_info device;
	uint8_t buf[OBMF_VENDOR_MAX_BYTES];
	size_t i;
	int ret;

	if (!ctx || !cfg || !mismatches)
		return -EINVAL;
	*mismatches = 0;
	if (!cfg->vendor.present)
		return 0;

	ret = obmf_usb_read_device_info(ctx, &device, err);
	if (ret)
		return ret;
	if (!device.vendor_cfg_offset) {
		obmf_config_error_record(err, -EOPNOTSUPP, OBMF_CH0_ID,
					 offsetof(struct obmf_ch0_regs_wire, vendor_cfg_offset),
					 OBMF_CFG_OP_READ_VENDOR, OBMF_STATUS_NONE, NULL);
		return -EOPNOTSUPP;
	}

	ret = read_vendor_blob(ctx, &device, buf, cfg->vendor.len, err);
	if (ret)
		return ret;
	for (i = 0; i < cfg->vendor.len; i++) {
		if (buf[i] == cfg->vendor.data[i])
			continue;
		if (output)
			fprintf(output,
				"obmf_config: verify vendor_config: byte 0x%zx expected 0x%02x, read back 0x%02x\n",
				i, cfg->vendor.data[i], buf[i]);
		(*mismatches)++;
	}
	return 0;
}

/*
 * Read the vendor region blindly: its length is not known, so read from its start for up to
 * OBMF_VENDOR_MAX_BYTES and stop at the first read the device itself refuses (the end of the
 * space); the tail may belong to another channel. A failed USB transfer is a real error.
 */

int obmf_usb_read_vendor_config(struct obmf_usb_ctx *ctx, struct obmf_config *cfg, uint16_t vid,
				uint16_t pid, struct obmf_config_error *err)
{
	size_t max_chunk;
	size_t have = 0;
	int ret;

	if (!ctx || !cfg)
		return -EINVAL;
	cfg->vendor.present = false;
	cfg->vendor.len = 0;
	if (!cfg->device.vendor_cfg_offset)
		return 0;
	max_chunk = obmf_usb_read_chunk_max(ctx);
	if (!max_chunk)
		return -EINVAL;

	while (have < sizeof(cfg->vendor.data)) {
		struct obmf_config_error_meta meta = { .ch_type = OBMF_CH_TYPE_CONFIG };
		uint8_t obmf_status = OBMF_STATUS_NONE;
		size_t chunk = sizeof(cfg->vendor.data) - have;

		if (chunk > max_chunk)
			chunk = max_chunk;
		if ((uint64_t)cfg->device.vendor_cfg_offset + have + chunk > UINT32_MAX)
			break;
		meta.chunk_len = (uint16_t)chunk;

		obmf_config_dbg("vendor: READ offset=0x%zx len=%zu\n", have, chunk);
		ret = obmf_usb_read_config(ctx, cfg->device.vendor_cfg_offset + (uint32_t)have,
					   cfg->vendor.data + have, chunk, &obmf_status);
		if (ret) {
			/* A status from the device means it refused the address: end of the space.
			 */
			if (obmf_status != OBMF_STATUS_NONE)
				break;
			obmf_config_error_record(err, ret, OBMF_CH0_ID, (uint32_t)have,
						 OBMF_CFG_OP_READ_VENDOR, obmf_status, &meta);
			return ret;
		}
		have += chunk;
	}

	if (have) {
		cfg->vendor.present = true;
		cfg->vendor.usb_id.vid = vid;
		cfg->vendor.usb_id.pid = pid;
		cfg->vendor.len = have;
	}
	return 0;
}
