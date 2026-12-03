/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "lstp_config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Zero lstp_config_error; lstp_status = LSTP_STATUS_NONE. */

void lstp_config_error_init(struct lstp_config_error *err)
{
	if (!err)
		return;
	memset(err, 0, sizeof(*err));
	err->lstp_status = LSTP_STATUS_NONE;
}

/* Print lstp_config_error to output; no-op when err unset. */

void lstp_config_error_print(const struct lstp_config_error *err, FILE *output)
{
	const char *msg;
	const char *source;
	char field[64];
	int errno_val;

	if (!err || !err->err || !output)
		return;

	fprintf(output, "lstp_config: channel %u", err->ch_id);
	if (err->ch_type)
		fprintf(output, " (%s)", lstp_channel_type_str(err->ch_type));
	if (err->op != LSTP_CFG_OP_NONE)
		fprintf(output, ", %s", lstp_config_op_str(err->op));

	if (err->op == LSTP_CFG_OP_WRITE_CONFIG) {
		if (err->ch_name[0])
			fprintf(output, " request name=\"%s\" enabled=%s", err->ch_name,
				(err->ch_flags & LSTP_CH_FLAG_ENABLE) ? "yes" : "no");
		if (err->ch_type)
			lstp_describe_config_offset(err->ch_type, err->offset, field,
						    sizeof(field));
		else
			snprintf(field, sizeof(field), "config byte %u", err->offset);
		fprintf(output, ", config field '%s' (offset %u", field, err->offset);
		if (err->chunk_len)
			fprintf(output, ", chunk %u bytes", err->chunk_len);
		fprintf(output, ")");
	} else if (err->op == LSTP_CFG_OP_READ_CONFIG) {
		if (err->ch_type)
			lstp_describe_config_offset(err->ch_type, err->offset, field,
						    sizeof(field));
		else
			snprintf(field, sizeof(field), "config byte %u", err->offset);
		fprintf(output, " at '%s' (offset %u", field, err->offset);
		if (err->chunk_len)
			fprintf(output, ", chunk %u bytes", err->chunk_len);
		fprintf(output, ")");
	}

	if (err->lstp_status != LSTP_STATUS_NONE) {
		source = lstp_status_str(err->lstp_status);
		errno_val = lstp_status_to_errno(err->lstp_status);
	} else {
		source = "USB";
		errno_val = err->err;
	}

	msg = strerror(-errno_val);
	fprintf(output, ": (%s) %s\n", source, msg ? msg : "unknown error");
}

/* Record first failure in err; ignores ret==0. */

static void lstp_config_error_record(struct lstp_config_error *err, int ret, uint8_t ch_id,
				     uint16_t offset, enum lstp_config_op op, uint8_t lstp_status,
				     const struct lstp_config_error_meta *meta)
{
	if (!err || !ret)
		return;
	err->err = ret;
	err->ch_id = ch_id;
	err->offset = offset;
	err->op = op;
	err->lstp_status = lstp_status;
	err->ch_type = 0;
	err->chunk_len = 0;
	err->ch_flags = 0;
	err->ch_name[0] = '\0';
	if (meta) {
		err->ch_type = meta->ch_type;
		err->chunk_len = meta->chunk_len;
		err->ch_flags = meta->ch_flags;
		if (meta->ch_name)
			lstp_copy_name(err->ch_name, sizeof(err->ch_name), meta->ch_name,
				       strlen(meta->ch_name));
	}
}

/* GPIO wire blob size; infers full block from partial first chunk. */

static int gpio_config_total_size(const uint8_t *cfg, size_t cfg_len, size_t *total)
{
	size_t off = 0;
	size_t sum = 0;

	if (cfg_len < 1)
		return -EIO;

	while (off < cfg_len) {
		uint8_t ngpio = cfg[off];
		size_t block = 1 + (size_t)ngpio * sizeof(struct lstp_gpio_pin_wire);

		if (off + block > cfg_len) {
			/* First chunk may end mid-block; infer full GPIO block from ngpio byte. */
			*total = sum + block;
			return 0;
		}
		sum += block;
		off += block;
	}

	*total = sum;
	return 0;
}

/*
 * Return the complete GPIO config prefix that this tool understands.
 * GPIO configs are block based, so unlike fixed-size channels we only keep
 * whole blocks and treat a partial final block as malformed/trailing data.
 */
static size_t gpio_config_known_prefix_size(const uint8_t *cfg, size_t cfg_len)
{
	size_t off = 0;

	while (off < cfg_len) {
		uint8_t ngpio = cfg[off];
		size_t block;

		if (!ngpio)
			break;
		block = 1 + (size_t)ngpio * sizeof(struct lstp_gpio_pin_wire);
		if (off + block > cfg_len)
			break;
		off += block;
	}

	return off;
}

/*
 * ----- LEGACY READ SUPPORT: DELETE THIS WHOLE BLOCK WHEN OLD FIRMWARE IS GONE -----
 * This is the only place that knows old SPI/I2C/UART config lengths or pads
 * missing current fields with zeros.
 *
 * Removal checklist:
 * - Delete this block.
 * - In read_config_size_allowed(), stop accepting legacy_read_config_matches().
 * - In read_config_pagination_total(), remove the legacy-size early return.
 * - In normalize_read_config_fixed_size(), reject all short reads instead of
 *   padding exact legacy reads.
 */
struct lstp_spi_config_wire_legacy {
	uint8_t num_devices;
	uint32_t clock_speed;
} __attribute__((packed));

struct lstp_i2c_config_wire_legacy {
	uint8_t speed;
} __attribute__((packed));

struct lstp_uart_config_wire_legacy {
	uint32_t speed;
	uint8_t data_bits;
	uint8_t stop_bits;
	uint8_t parity_flow;
} __attribute__((packed));

/* Look up the old firmware wire size for fixed-size channels.
 * Returns false when this channel type has no legacy layout (not a size of 0).
 */
static bool legacy_read_config_size(uint8_t ch_type, size_t *out)
{
	if (!out)
		return false;

	switch (ch_type) {
	case LSTP_CH_TYPE_SPI:
		*out = sizeof(struct lstp_spi_config_wire_legacy);
		return true;
	case LSTP_CH_TYPE_I2C:
		*out = sizeof(struct lstp_i2c_config_wire_legacy);
		return true;
	case LSTP_CH_TYPE_UART:
		*out = sizeof(struct lstp_uart_config_wire_legacy);
		return true;
	default:
		return false;
	}
}

/*
 * True only for old firmware blobs that exactly match a known pre-extension
 * fixed-size config. Non-legacy short reads must keep failing as malformed.
 */
static bool legacy_read_config_matches(uint8_t ch_type, size_t cfg_len, size_t current_len)
{
	size_t legacy_wire_len;

	if (!legacy_read_config_size(ch_type, &legacy_wire_len))
		return false;

	return legacy_wire_len < current_len && cfg_len == legacy_wire_len;
}

/*
 * Expand an exact legacy-length read into the current wire layout.
 * The old firmware simply lacks the newer tail fields, so those bytes are
 * backfilled with zero and YAML emit sees a normal current-size config.
 */
static int normalize_legacy_read_config(struct lstp_channel *channel, size_t current_len)
{
	size_t legacy_wire_len;
	uint8_t *expanded_config;

	if (!legacy_read_config_size(channel->ch_type, &legacy_wire_len) ||
	    channel->config_len != legacy_wire_len || legacy_wire_len >= current_len)
		return -EIO;

	expanded_config = realloc(channel->config, current_len);
	if (!expanded_config)
		return -ENOMEM;
	memset(expanded_config + legacy_wire_len, 0, current_len - legacy_wire_len);
	channel->config = expanded_config;
	channel->config_len = current_len;
	lstp_config_dbg("ch_%u (%s): legacy read padded %zu byte(s) with zeros to current size %zu\n",
			channel->ch_id,
			channel->name[0] ? channel->name : lstp_channel_type_str(channel->ch_type),
			current_len - legacy_wire_len, current_len);
	return 0;
}
/* ----- END LEGACY READ SUPPORT ----- */

/*
 * Known wire sizes for fixed-length channel configs (management, SPI, I2C, UART).
 * Used by read validation, pagination, and normalization.
 */

struct read_config_sizes {
	size_t current_len; /* current wire / max expected size */
};

/* Look up the current expected size for fixed-size channels. */
static bool read_config_sizes_lookup(uint8_t ch_type, struct read_config_sizes *sizes)
{
	if (!sizes)
		return false;

	switch (ch_type) {
	case LSTP_CH_TYPE_MGMT:
		sizes->current_len = sizeof(struct lstp_mgmt_config);
		break;
	case LSTP_CH_TYPE_SPI:
		sizes->current_len = sizeof(struct lstp_spi_config_wire);
		break;
	case LSTP_CH_TYPE_I2C:
		sizes->current_len = sizeof(struct lstp_i2c_config_wire);
		break;
	case LSTP_CH_TYPE_UART:
		sizes->current_len = sizeof(struct lstp_uart_config_wire);
		break;
	default:
		return false;
	}

	return true;
}

/*
 * READ_CONFIG accepts three fixed-size cases:
 * exact current size, exact legacy size, or a larger future size to be trimmed.
 * Legacy removal: remove the legacy_read_config_matches() branch so every short
 * fixed-size read fails validation.
 */
static bool read_config_size_allowed(uint8_t ch_type, size_t cfg_len,
				     const struct read_config_sizes *sizes)
{
	if (cfg_len == sizes->current_len)
		return true;
	if (cfg_len > sizes->current_len)
		return true;
	if (legacy_read_config_matches(ch_type, cfg_len, sizes->current_len))
		return true;
	return false;
}

/*
 * Decide how many config bytes to fetch before normalization.
 * Legacy reads stop at the legacy size; future reads fetch the full returned blob
 * so normalize_read_config_fixed_size() can trim and report the extra bytes.
 * Legacy removal: delete the legacy_read_config_matches() branch and let short
 * fixed-size reads request current_len, then fail validation if incomplete.
 */
static size_t read_config_pagination_total(uint8_t ch_type, size_t cfg_len,
					   const struct read_config_sizes *sizes)
{
	if (legacy_read_config_matches(ch_type, cfg_len, sizes->current_len))
		return cfg_len;
	if (cfg_len >= sizes->current_len)
		return cfg_len;
	return sizes->current_len;
}

/*
 * Return the number of bytes this tool will keep after read normalization.
 * A return value of 0 means either an empty config type or an invalid/unknown
 * layout, depending on the channel type.
 */
size_t lstp_config_read_current_size(uint8_t ch_type, const uint8_t *cfg, size_t cfg_len)
{
	struct read_config_sizes sizes;

	switch (ch_type) {
	case LSTP_CH_TYPE_MGMT:
	case LSTP_CH_TYPE_SPI:
	case LSTP_CH_TYPE_I2C:
	case LSTP_CH_TYPE_UART:
		if (!read_config_sizes_lookup(ch_type, &sizes))
			return 0;
		if (!read_config_size_allowed(ch_type, cfg_len, &sizes))
			return 0;
		return sizes.current_len;
	case LSTP_CH_TYPE_GPIO:
		return gpio_config_known_prefix_size(cfg, cfg_len);
	case LSTP_CH_TYPE_IPMI:
	case LSTP_CH_TYPE_MMIO:
		return 0;
	default:
		return 0;
	}
}

/* Gate readback sizes before normalization so malformed short reads fail early. */
bool lstp_config_read_size_allowed(uint8_t ch_type, const uint8_t *cfg, size_t cfg_len)
{
	struct read_config_sizes sizes;

	(void)cfg;

	switch (ch_type) {
	case LSTP_CH_TYPE_MGMT:
	case LSTP_CH_TYPE_SPI:
	case LSTP_CH_TYPE_I2C:
	case LSTP_CH_TYPE_UART:
		if (!read_config_sizes_lookup(ch_type, &sizes))
			return false;
		return read_config_size_allowed(ch_type, cfg_len, &sizes);
	case LSTP_CH_TYPE_GPIO:
		return gpio_config_known_prefix_size(cfg, cfg_len) != 0;
	case LSTP_CH_TYPE_IPMI:
	case LSTP_CH_TYPE_MMIO:
	default:
		return true;
	}
}

/*
 * Normalize management/SPI/I2C/UART readback into the current wire shape:
 * keep current-size reads, trim future tails, pad exact legacy reads, and
 * reject every other short size.
 */
static int normalize_read_config_fixed_size(struct lstp_channel *channel,
					    const struct read_config_sizes *sizes)
{
	size_t original_len = channel->config_len;
	size_t current_len = sizes->current_len;

	/*
	 * Fixed-size READ_CONFIG policy:
	 * 1. current size: keep as-is.
	 * 2. larger than current: keep known prefix, drop future tail.
	 * 3. exact legacy size: pad the missing current fields with zeros.
	 * 4. any other short size: hard read error.
	 *
	 * Legacy removal: delete step 3 and return -EIO for all original_len <
	 * current_len cases.
	 */
	if (original_len == current_len)
		return 0;

	if (original_len > current_len) {
		fprintf(stderr,
			"lstp_config: channel %u: Device has larger config than expected, is lstp_config out of date?\n",
			channel->ch_id);
		lstp_config_dbg("ch_%u (%s): read normalization offset=%zu original=%zu kept=%zu dropped=%zu\n",
				channel->ch_id,
				channel->name[0] ? channel->name :
						   lstp_channel_type_str(channel->ch_type),
				current_len, original_len, current_len, original_len - current_len);
		channel->config_len = current_len;
		return 0;
	}

	return normalize_legacy_read_config(channel, current_len);
}

/*
 * Normalize a complete channel config after READ_CONFIG pagination.
 * Fixed-size channels use the policy above; variable/opaque channels keep only
 * the known prefix this tool can safely emit back to YAML.
 */
int lstp_config_normalize_read_channel(struct lstp_channel *channel)
{
	struct read_config_sizes sizes;
	size_t keep;
	size_t original_len;

	if (!channel)
		return 0;

	if (read_config_sizes_lookup(channel->ch_type, &sizes))
		return normalize_read_config_fixed_size(channel, &sizes);

	original_len = channel->config_len;
	keep = lstp_config_read_current_size(channel->ch_type, channel->config,
					     channel->config_len);
	if (keep == channel->config_len)
		return 0;

	if (original_len > keep) {
		if (keep == 0 && original_len > 0) {
			fprintf(stderr,
				"lstp_config: channel %u: Device has larger config than expected, is lstp_config out of date?\n",
				channel->ch_id);
		}
		lstp_config_dbg("ch_%u (%s): read normalization offset=%zu original=%zu kept=%zu dropped=%zu\n",
				channel->ch_id,
				channel->name[0] ? channel->name :
						   lstp_channel_type_str(channel->ch_type),
				keep, original_len, keep, original_len - keep);
		if (keep == 0) {
			free(channel->config);
			channel->config = NULL;
			channel->config_len = 0;
			return 0;
		}
		channel->config_len = keep;
	}

	return 0;
}

/* Convert the public size predicate into the errno style used by read_one_channel(). */
static int validate_read_config_size(uint8_t ch_type, const uint8_t *cfg, size_t cfg_len)
{
	if (!lstp_config_read_size_allowed(ch_type, cfg, cfg_len))
		return -EIO;
	return 0;
}

/*
 * Pin-aligned READ/WRITE chunk for GPIO wire blob.
 * Matches kernel lstp_read_config_table(): whole 48-byte pin entries only, and
 * on the first slice ngpio (1 byte) + whole pins. Avoids 490-byte follow-up
 * reads that fill the 512-byte MCU response buffer (4 + 18 + 490) and make
 * firmware return LSTP_ERROR.
 */
static uint16_t gpio_config_chunk_len(size_t config_have, size_t total_config, size_t max_chunk)
{
	size_t remaining = total_config - config_have;
	size_t want = remaining;

	if (want > max_chunk)
		want = max_chunk;

	if (config_have == 0) {
		size_t pin_bytes = want > 0 ? want - 1 : 0;

		pin_bytes = (pin_bytes / sizeof(struct lstp_gpio_pin_wire)) *
			    sizeof(struct lstp_gpio_pin_wire);
		if (pin_bytes == 0 && remaining > 1)
			pin_bytes = sizeof(struct lstp_gpio_pin_wire);
		want = 1 + pin_bytes;
	} else {
		want = (want / sizeof(struct lstp_gpio_pin_wire)) *
		       sizeof(struct lstp_gpio_pin_wire);
		if (want == 0) {
			if (remaining >= sizeof(struct lstp_gpio_pin_wire))
				want = sizeof(struct lstp_gpio_pin_wire);
			else
				want = remaining;
		}
	}

	if (want > remaining)
		want = remaining;
	if (want > max_chunk)
		want = max_chunk;
	if (want > 0xffff)
		want = 0xffff;
	return (uint16_t)want;
}

/*
 * Determine the amount of config data read_one_channel() should fetch.
 * For fixed-size channels this honors exact legacy and future-size first chunks;
 * for GPIO it infers full block length from the ngpio byte.
 * Legacy removal: after removing read_config_pagination_total() legacy handling,
 * this remains the fixed-size/future-tail pagination boundary.
 */

static int config_total_size(uint8_t ch_type, const uint8_t *cfg, size_t cfg_len, size_t *total)
{
	if (!total)
		return -EINVAL;

	switch (ch_type) {
	case LSTP_CH_TYPE_MGMT:
	case LSTP_CH_TYPE_SPI:
	case LSTP_CH_TYPE_I2C:
	case LSTP_CH_TYPE_UART: {
		struct read_config_sizes sizes;

		if (!read_config_sizes_lookup(ch_type, &sizes))
			return -EINVAL;
		*total = read_config_pagination_total(ch_type, cfg_len, &sizes);
		return 0;
	}
	case LSTP_CH_TYPE_GPIO:

		return gpio_config_total_size(cfg, cfg_len, total);
	case LSTP_CH_TYPE_IPMI:
	case LSTP_CH_TYPE_MMIO:
		*total = cfg_len;
		return 0;
	default:
		*total = cfg_len;
		return 0;
	}
}

/* Validate wire config before WRITE_CONFIG (write path only). */

static int validate_gpio_wire_config(const uint8_t *cfg, size_t cfg_len)
{
	size_t off = 0;

	while (off < cfg_len) {
		uint8_t ngpio = cfg[off];
		size_t block;
		unsigned int pin;

		if (ngpio == 0)
			return -EINVAL;
		block = 1 + (size_t)ngpio * sizeof(struct lstp_gpio_pin_wire);
		if (off + block > cfg_len)
			return -EINVAL;

		for (pin = 0; pin < ngpio; pin++) {
			const struct lstp_gpio_pin_wire *pin_wire =
				(const struct lstp_gpio_pin_wire
					 *)(cfg + off + 1 +
					    (size_t)pin * sizeof(struct lstp_gpio_pin_wire));

			if (!lstp_gpio_pin_name_valid(pin_wire->pin_name,
						      sizeof(pin_wire->pin_name)))
				return -EINVAL;
			if (lstp_validate_gpio_pin_config(&pin_wire->config))
				return -EINVAL;
		}

		off += block;
	}
	if (off != cfg_len)
		return -EINVAL;
	return 0;
}

static int validate_channel_wire_config(uint8_t ch_type, const uint8_t *cfg, size_t cfg_len)
{
	size_t expected;

	if (lstp_channel_type_is_reserved(ch_type))
		return -EINVAL;

	switch (ch_type) {
	case LSTP_CH_TYPE_MGMT:
		if (cfg_len != sizeof(struct lstp_mgmt_config))
			return -EINVAL;
		return 0;
	case LSTP_CH_TYPE_SPI:
		if (cfg_len != sizeof(struct lstp_spi_config_wire))
			return -EINVAL;
		if (lstp_validate_spi_config(cfg[0], lstp_le32(cfg + 1)))
			return -EINVAL;
		return 0;
	case LSTP_CH_TYPE_I2C:
		if (cfg_len != sizeof(struct lstp_i2c_config_wire))
			return -EINVAL;
		if (cfg[0] > 3)
			return -EINVAL;
		return 0;
	case LSTP_CH_TYPE_UART:
		if (cfg_len != sizeof(struct lstp_uart_config_wire))
			return -EINVAL;
		if (lstp_validate_uart_config((const struct lstp_uart_config_wire *)cfg))
			return -EINVAL;
		return 0;
	case LSTP_CH_TYPE_GPIO:
		return validate_gpio_wire_config(cfg, cfg_len);
	case LSTP_CH_TYPE_IPMI:
	case LSTP_CH_TYPE_MMIO:
		if (cfg_len != 0)
			return -EINVAL;
		return 0;
	default:
		if (config_total_size(ch_type, cfg, cfg_len, &expected))
			return -EINVAL;
		if (cfg_len != expected)
			return -EINVAL;
		return 0;
	}
}

/* Append bytes to channel->config via realloc; -ENOMEM on failure. */

static int append_config(struct lstp_channel *channel, const uint8_t *chunk_data, size_t chunk_len)
{
	uint8_t *new_config;

	if (!chunk_len)
		return 0;

	new_config = realloc(channel->config, channel->config_len + chunk_len);
	if (!new_config)
		return -ENOMEM;
	memcpy(new_config + channel->config_len, chunk_data, chunk_len);
	channel->config = new_config;
	channel->config_len += chunk_len;
	return 0;
}

/* Ensure ch0 present, sized, and type management. */

static int validate_mgmt_channel(const struct lstp_config *cfg, struct lstp_mgmt_config **mgmt_out,
				 struct lstp_config_error *err)
{
	struct lstp_mgmt_config *mgmt;

	if (!cfg->channels[0].present || cfg->channels[0].config_len < sizeof(*mgmt)) {
		lstp_config_error_record(err, -EINVAL, 0, 0, LSTP_CFG_OP_VALIDATE_CH0,
					 LSTP_STATUS_NONE, NULL);
		return -EINVAL;
	}

	mgmt = (struct lstp_mgmt_config *)cfg->channels[0].config;
	if (cfg->channels[0].ch_type != LSTP_CH_TYPE_MGMT) {
		lstp_config_error_record(err, -EINVAL, 0, 0, LSTP_CFG_OP_VALIDATE_CH0,
					 LSTP_STATUS_NONE, NULL);
		return -EINVAL;
	}

	*mgmt_out = mgmt;
	return 0;
}

/*
 * Paginated READ_CONFIG into ch; first chunk includes read_resp header.
 * Mutates ch (present, metadata, realloc'd config). Records first error in err.
 */

static int read_one_channel(struct lstp_usb_ctx *ctx, uint8_t channel_id,
			    struct lstp_channel *channel, struct lstp_config_error *err)
{
	size_t max_chunk = lstp_usb_read_chunk_max(ctx);
	uint8_t *response = NULL;
	size_t response_len = 0;
	struct lstp_read_config_resp *response_header;
	size_t total_config = 0;
	size_t config_have = 0;
	unsigned int read_loops = 0;
	uint16_t read_offset = 0;
	uint8_t lstp_status = LSTP_STATUS_NONE;
	int ret;

	if (!max_chunk)
		return -EINVAL;

	lstp_config_dbg("ch_%u: reading config (max_chunk=%zu)\n", channel_id, max_chunk);

	read_offset = 0;
	ret = lstp_usb_read_config(ctx, channel_id, read_offset, (uint16_t)max_chunk, &response,
				   &response_len, &lstp_status);
	if (ret) {
		lstp_config_error_record(err, ret, channel_id, read_offset, LSTP_CFG_OP_READ_CONFIG,
					 lstp_status, NULL);
		return ret;
	}
	if (response_len < sizeof(*response_header)) {
		free(response);

		lstp_config_error_record(err, -EIO, channel_id, read_offset,
					 LSTP_CFG_OP_READ_CONFIG, LSTP_STATUS_NONE, NULL);
		return -EIO;
	}

	response_header = (struct lstp_read_config_resp *)response;
	channel->present = true;
	channel->ch_id = channel_id;
	channel->ch_type = response_header->ch_type;
	channel->enabled = (response_header->ch_flags & LSTP_CH_FLAG_ENABLE) != 0;
	lstp_copy_name(channel->name, sizeof(channel->name), response_header->ch_name,
		       sizeof(response_header->ch_name));

	if (response_len > sizeof(*response_header)) {
		struct lstp_config_error_meta read_error_meta = {
			.ch_type = channel->ch_type,
			.chunk_len = (uint16_t)(response_len - sizeof(*response_header)),
		};

		ret = append_config(channel, response + sizeof(*response_header),
				    response_len - sizeof(*response_header));
		if (ret) {
			free(response);

			lstp_config_error_record(err, ret, channel_id, read_offset,
						 LSTP_CFG_OP_READ_CONFIG, LSTP_STATUS_NONE,
						 &read_error_meta);
			return ret;
		}
		config_have = response_len - sizeof(*response_header);
	}
	free(response);
	response = NULL;

	ret = config_total_size(channel->ch_type, channel->config, channel->config_len,
				&total_config);
	if (ret) {
		struct lstp_config_error_meta read_error_meta = {
			.ch_type = channel->ch_type,
		};

		lstp_config_error_record(err, ret, channel_id, read_offset, LSTP_CFG_OP_READ_CONFIG,
					 LSTP_STATUS_NONE, &read_error_meta);
		return ret;
	}
	lstp_config_dbg("ch_%u: first chunk %zu bytes, total_config=%zu type=0x%02x\n", channel_id,
			config_have, total_config, channel->ch_type);

	/* Subsequent reads use byte offset into config blob (header only in first chunk). */
	while (config_have < total_config) {
		uint16_t offset = (uint16_t)config_have;
		uint16_t want;
		size_t chunk_len;
		struct lstp_config_error_meta read_error_meta = {
			.ch_type = channel->ch_type,
		};

		read_loops++;
		if (read_loops > LSTP_CFG_MAX_READ_LOOPS) {
			lstp_config_dbg("ch_%u: read loop limit (%u bytes of %zu)\n", channel_id,
					(unsigned)config_have, total_config);

			read_error_meta.chunk_len = (uint16_t)(total_config - config_have);
			lstp_config_error_record(err, -EIO, channel_id, offset,
						 LSTP_CFG_OP_READ_CONFIG, LSTP_STATUS_NONE,
						 &read_error_meta);
			return -EIO;
		}

		if (channel->ch_type == LSTP_CH_TYPE_GPIO)
			want = gpio_config_chunk_len(config_have, total_config, max_chunk);
		else {
			want = (uint16_t)(total_config - config_have);
			if (want > max_chunk)
				want = (uint16_t)max_chunk;
		}
		read_error_meta.chunk_len = want;

		lstp_config_dbg("ch_%u: READ_CONFIG offset=%u want=%u (have %zu/%zu)\n", channel_id,
				offset, want, config_have, total_config);
		ret = lstp_usb_read_config(ctx, channel_id, offset, want, &response, &response_len,
					   &lstp_status);
		if (ret) {
			lstp_config_error_record(err, ret, channel_id, offset,
						 LSTP_CFG_OP_READ_CONFIG, lstp_status,
						 &read_error_meta);
			return ret;
		}
		if (response_len < sizeof(*response_header)) {
			free(response);

			lstp_config_error_record(err, -EIO, channel_id, offset,
						 LSTP_CFG_OP_READ_CONFIG, LSTP_STATUS_NONE,
						 &read_error_meta);
			return -EIO;
		}

		chunk_len = response_len - sizeof(*response_header);
		if (chunk_len == 0) {
			free(response);
			lstp_config_error_record(err, -EIO, channel_id, offset,
						 LSTP_CFG_OP_READ_CONFIG, LSTP_STATUS_NONE,
						 &read_error_meta);
			return -EIO;
		}

		ret = append_config(channel, response + sizeof(*response_header), chunk_len);
		free(response);
		response = NULL;
		if (ret) {
			lstp_config_error_record(err, ret, channel_id, offset,
						 LSTP_CFG_OP_READ_CONFIG, LSTP_STATUS_NONE,
						 &read_error_meta);
			return ret;
		}

		config_have += chunk_len;
	}

	ret = validate_read_config_size(channel->ch_type, channel->config, channel->config_len);
	if (ret) {
		struct lstp_config_error_meta read_error_meta = {
			.ch_type = channel->ch_type,
			.chunk_len = channel->config_len > UINT16_MAX ?
					     UINT16_MAX :
					     (uint16_t)channel->config_len,
		};

		lstp_config_error_record(err, ret, channel_id, 0, LSTP_CFG_OP_READ_CONFIG,
					 LSTP_STATUS_NONE, &read_error_meta);
		return ret;
	}
	ret = lstp_config_normalize_read_channel(channel);
	if (ret) {
		struct lstp_config_error_meta read_error_meta = {
			.ch_type = channel->ch_type,
			.chunk_len = channel->config_len > UINT16_MAX ?
					     UINT16_MAX :
					     (uint16_t)channel->config_len,
		};

		lstp_config_error_record(err, ret, channel_id, 0, LSTP_CFG_OP_READ_CONFIG,
					 LSTP_STATUS_NONE, &read_error_meta);
		return ret;
	}
	return 0;
}

/* Paginated WRITE_CONFIG from channel with retry on transient errors */

static int write_one_channel(struct lstp_usb_ctx *ctx, struct lstp_channel *channel,
			     struct lstp_config_error *err)
{
	size_t max_chunk = lstp_usb_write_chunk_max(ctx);
	size_t bytes_sent = 0;
	size_t total_config = channel->config_len;
	uint8_t flags = 0;

	if (channel->enabled)
		flags |= LSTP_CH_FLAG_ENABLE;
	unsigned int loops = 0;
	int ret;

	if (!max_chunk)
		return -EINVAL;
	if (!channel->config && total_config)
		return -EINVAL;

	ret = validate_channel_wire_config(channel->ch_type, channel->config, total_config);
	if (ret) {
		struct lstp_config_error_meta write_error_meta = {
			.ch_type = channel->ch_type,
			.ch_flags = flags,
			.ch_name = channel->name,
		};

		fprintf(stderr, "lstp_config: channel %u config is invalid for type 0x%02x\n",
			channel->ch_id, channel->ch_type);
		lstp_config_error_record(err, ret, channel->ch_id, 0, LSTP_CFG_OP_WRITE_CONFIG,
					 LSTP_STATUS_NONE, &write_error_meta);
		return ret;
	}

	lstp_config_dbg("ch_%u: writing config (%zu bytes, max_chunk=%zu)\n", channel->ch_id,
			total_config, max_chunk);

	while (bytes_sent < total_config) {
		uint16_t offset = (uint16_t)bytes_sent;
		uint16_t chunk_len = (uint16_t)(total_config - bytes_sent);
		unsigned int attempt;
		uint8_t lstp_status = LSTP_STATUS_NONE;
		struct lstp_config_error_meta write_error_meta = {
			.ch_type = channel->ch_type,
			.chunk_len = chunk_len,
			.ch_flags = flags,
			.ch_name = channel->name,
		};

		if (channel->ch_type == LSTP_CH_TYPE_GPIO)
			chunk_len = gpio_config_chunk_len(bytes_sent, total_config, max_chunk);
		else if (chunk_len > max_chunk)
			chunk_len = (uint16_t)max_chunk;
		write_error_meta.chunk_len = chunk_len;

		loops++;
		if (loops > LSTP_CFG_MAX_READ_LOOPS) {
			lstp_config_error_record(err, -EIO, channel->ch_id, offset,
						 LSTP_CFG_OP_WRITE_CONFIG, LSTP_STATUS_NONE,
						 &write_error_meta);
			return -EIO;
		}

		lstp_config_dbg("ch_%u: WRITE_CONFIG offset=%u len=%u (%zu/%zu)\n", channel->ch_id,
				offset, chunk_len, bytes_sent, total_config);

		ret = -ETIMEDOUT;
		for (attempt = 0; attempt < LSTP_USB_EXCHANGE_RETRIES; attempt++) {
			if (attempt > 0)
				lstp_config_dbg("ch_%u: write retry %u\n", channel->ch_id, attempt);
			ret = lstp_usb_write_config(ctx, channel->ch_id, offset, channel->ch_type,
						    flags, channel->name,
						    channel->config + bytes_sent, chunk_len,
						    &lstp_status);
			if (!ret || !lstp_usb_error_retriable(ret))
				break;
		}

		if (ret) {
			lstp_config_error_record(err, ret, channel->ch_id, offset,
						 LSTP_CFG_OP_WRITE_CONFIG, lstp_status,
						 &write_error_meta);
			return ret;
		}

		bytes_sent += chunk_len;
	}
	return 0;
}

/* Read ch0, lock state, then channels 1..num_channels into cfg. */

int lstp_usb_read_all_channels(struct lstp_usb_ctx *ctx, struct lstp_config *cfg,
			       struct lstp_config_error *err)
{
	struct lstp_mgmt_config *mgmt;
	uint8_t config_mode = LSTP_CONFIG_MODE_NONVOLATILE;
	bool mode_supported = true;
	unsigned int channel_id;
	uint8_t lstp_status = LSTP_STATUS_NONE;
	int ret;

	if (!ctx || !cfg)
		return -EINVAL;
	if (err)

		lstp_config_error_init(err);

	lstp_config_dbg("read_all: starting with ch0\n");
	ret = read_one_channel(ctx, 0, &cfg->channels[0], err);
	if (ret)
		return ret;

	ret = validate_mgmt_channel(cfg, &mgmt, err);
	if (ret)
		return ret;

	ret = lstp_usb_read_config_mode(ctx, &config_mode, &lstp_status, &mode_supported);
	if (ret) {
		lstp_config_error_record(err, ret, 0, 0, LSTP_CFG_OP_READ_CONFIG_MODE, lstp_status,
					 NULL);
		return ret;
	}
	if (mode_supported) {
		cfg->channels[0].lock_known = true;
		cfg->channels[0].config_mode = config_mode;
	} else {
		cfg->channels[0].lock_known = false;
	}

	if (!mgmt->num_channels) {
		lstp_config_dbg("read_all: mgmt reports 0 data channels\n");
		return 0;
	}
	lstp_config_dbg("read_all: mgmt reports %u channels (excl. ch0)\n", mgmt->num_channels);

	for (channel_id = 1; channel_id <= mgmt->num_channels; channel_id++) {
		lstp_config_dbg("read_all: reading ch_%u\n", channel_id);
		ret = read_one_channel(ctx, (uint8_t)channel_id, &cfg->channels[channel_id], err);
		if (ret)
			return ret;
	}
	return 0;
}

/* Refuse when locked; write ch0 then 1..num_channels from cfg. */

int lstp_usb_write_all_channels(struct lstp_usb_ctx *ctx, struct lstp_config *cfg,
				struct lstp_config_error *err)
{
	struct lstp_mgmt_config *mgmt;
	uint8_t config_mode = LSTP_CONFIG_MODE_NONVOLATILE;
	bool mode_supported = true;
	unsigned int channel_id;
	uint8_t lstp_status = LSTP_STATUS_NONE;
	int ret;

	if (!ctx || !cfg)
		return -EINVAL;
	if (err)

		lstp_config_error_init(err);

	ret = validate_mgmt_channel(cfg, &mgmt, err);
	if (ret)
		return ret;

	lstp_config_dbg("write_all: checking config mode\n");
	ret = lstp_usb_read_config_mode(ctx, &config_mode, &lstp_status, &mode_supported);
	if (ret) {
		lstp_config_error_record(err, ret, 0, 0, LSTP_CFG_OP_READ_CONFIG_MODE, lstp_status,
					 NULL);
		return ret;
	}
	if (mode_supported && config_mode == LSTP_CONFIG_MODE_LOCKED) {
		fprintf(stderr, "lstp_config: device config is locked; cannot write\n");

		lstp_config_error_record(err, -EPERM, 0, 0, LSTP_CFG_OP_READ_CONFIG_MODE,
					 LSTP_STATUS_NONE, NULL);
		return -EPERM;
	}
	if (!mode_supported)
		lstp_config_dbg("write_all: READ_CONFIG_MODE unsupported; proceeding with write\n");
	else if (cfg->channels[0].lock_known) {
		uint8_t desired_mode = cfg->channels[0].config_mode;
		uint8_t write_mode = (desired_mode == LSTP_CONFIG_MODE_VOLATILE) ?
					     LSTP_CONFIG_MODE_VOLATILE :
					     LSTP_CONFIG_MODE_NONVOLATILE;

		if (config_mode != write_mode) {
			lstp_config_dbg("write_all: setting config mode to %s before WRITE_CONFIG\n",
					lstp_config_mode_str(write_mode));
			ret = lstp_usb_write_config_mode(ctx, write_mode, err);
			if (ret == -EOPNOTSUPP && write_mode == LSTP_CONFIG_MODE_NONVOLATILE) {
				lstp_config_dbg(
					"write_all: WRITE_CONFIG_MODE (nonvolatile) unsupported; proceeding\n");
			} else if (ret) {
				return ret;
			}
		}
	}

	lstp_config_dbg("write_all: writing ch0\n");
	ret = write_one_channel(ctx, &cfg->channels[0], err);
	if (ret)
		return ret;

	if (!mgmt->num_channels) {
		lstp_config_dbg("write_all: mgmt reports 0 data channels\n");
		return 0;
	}

	for (channel_id = 1; channel_id <= mgmt->num_channels; channel_id++) {
		if (!cfg->channels[channel_id].present) {
			fprintf(stderr, "lstp_config: YAML missing channel %u\n", channel_id);

			lstp_config_error_record(err, -EINVAL, (uint8_t)channel_id, 0,
						 LSTP_CFG_OP_WRITE_CONFIG, LSTP_STATUS_NONE, NULL);
			return -EINVAL;
		}

		lstp_config_dbg("write_all: writing ch_%u\n", channel_id);
		ret = write_one_channel(ctx, &cfg->channels[channel_id], err);
		if (ret)
			return ret;
	}
	return 0;
}
