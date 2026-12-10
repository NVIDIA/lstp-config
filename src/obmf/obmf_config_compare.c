/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "obmf_config.h"

#include <stdio.h>
#include <string.h>

static unsigned int compare_count;

static void report_mismatch(FILE *output, unsigned int channel_id, const char *detail)
{
	if (!output || !detail)
		return;
	fprintf(output, "obmf_config: verify channel %u: %s\n", channel_id, detail);
	compare_count++;
}

static void compare_config_blob(FILE *output, unsigned int channel_id, uint8_t channel_type,
				const uint8_t *expected_config, size_t expected_len,
				const uint8_t *actual_config, size_t actual_len)
{
	size_t config_offset;
	size_t common_len;
	char field[OBMF_MSG_FIELD_LEN];
	char detail[OBMF_MSG_DETAIL_LEN];

	common_len = expected_len < actual_len ? expected_len : actual_len;
	for (config_offset = 0; config_offset < common_len; config_offset++) {
		/* I2C options are read-only capability bits; the YAML cannot set them. */
		if (channel_type == OBMF_CH_TYPE_I2C_CONTROLLER &&
		    config_offset == offsetof(struct obmf_i2c_config_wire, options))
			continue;
		/* The MMIO window base and size are read-only. */
		if (channel_type == OBMF_CH_TYPE_MMIO &&
		    config_offset >= offsetof(struct obmf_mmio_config_wire, window_base_address))
			continue;
		if (expected_config[config_offset] == actual_config[config_offset])
			continue;

		obmf_describe_config_offset(channel_type, config_offset, field, sizeof(field));
		snprintf(detail, sizeof(detail), "%s expected 0x%02x, read back 0x%02x", field,
			 expected_config[config_offset], actual_config[config_offset]);
		report_mismatch(output, channel_id, detail);
	}

	if (actual_len == expected_len)
		return;

	if (actual_len > expected_len) {
		snprintf(detail, sizeof(detail), "config length expected %zu, read back %zu",
			 expected_len, actual_len);
		report_mismatch(output, channel_id, detail);
		return;
	}

	snprintf(detail, sizeof(detail), "config length received=%zu (min expected %zu)",
		 actual_len, expected_len);
	report_mismatch(output, channel_id, detail);
}

static void compare_one_channel(FILE *output, unsigned int channel_id,
				const struct obmf_channel *expected_channel,
				const struct obmf_channel *actual_channel)
{
	char detail[OBMF_MSG_DETAIL_LEN];

	if (!expected_channel->present && !actual_channel->present)
		return;

	if (expected_channel->present != actual_channel->present) {
		snprintf(detail, sizeof(detail), "presence expected %s, read back %s",
			 expected_channel->present ? "present" : "missing",
			 actual_channel->present ? "present" : "missing");
		report_mismatch(output, channel_id, detail);
		return;
	}

	if (expected_channel->ch_type != actual_channel->ch_type) {
		snprintf(detail, sizeof(detail), "type expected %s (0x%02x), read back %s (0x%02x)",
			 obmf_channel_type_str(expected_channel->ch_type),
			 expected_channel->ch_type, obmf_channel_type_str(actual_channel->ch_type),
			 actual_channel->ch_type);
		report_mismatch(output, channel_id, detail);
	}

	if (expected_channel->enabled != actual_channel->enabled) {
		snprintf(detail, sizeof(detail), "enabled expected %s, read back %s",
			 expected_channel->enabled ? "true" : "false",
			 actual_channel->enabled ? "true" : "false");
		report_mismatch(output, channel_id, detail);
	}

	if (strcmp(expected_channel->name, actual_channel->name) != 0) {
		snprintf(detail, sizeof(detail), "name expected '%s', read back '%s'",
			 expected_channel->name, actual_channel->name);
		report_mismatch(output, channel_id, detail);
	}

	compare_config_blob(output, channel_id, expected_channel->ch_type, expected_channel->config,
			    expected_channel->config_len, actual_channel->config,
			    actual_channel->config_len);

	if (expected_channel->ch_type == OBMF_CH_TYPE_I2C_CONTROLLER &&
	    expected_channel->specific_control_known &&
	    ((expected_channel->specific_control ^ actual_channel->specific_control) &
	     OBMF_I2C_CTL_AUTO_BUS_RECOVERY_ENABLE)) {
		snprintf(detail, sizeof(detail),
			 "auto_bus_recovery_enable expected %s, read back %s",
			 (expected_channel->specific_control &
			  OBMF_I2C_CTL_AUTO_BUS_RECOVERY_ENABLE) ?
				 "true" :
				 "false",
			 (actual_channel->specific_control &
			  OBMF_I2C_CTL_AUTO_BUS_RECOVERY_ENABLE) ?
				 "true" :
				 "false");
		report_mismatch(output, channel_id, detail);
	}
}

/*
 * Compare the YAML config against what the device reports after a write.
 *
 * Order of events, so a mismatch can be read correctly:
 *   1. "written":   the YAML's read-write bytes were sent to the device. The device holds them
 *                   in a buffer; they have no effect yet.
 *   2. "applied":   APPLY_CONFIGURATION was issued and the device accepted it
 *                   (CONFIGURATION_VALID), so the buffered config is now in use.
 *   3. "read back": the config space was read again after the apply. This is the actual
 *                   argument, `actual`.
 *
 * `expected` is therefore the written (and applied) config, and `actual` is what the device
 * reports afterwards. A mismatch means the device accepted the apply but reports a different
 * value, not that the write is still pending.
 *
 * Only fields the tool writes are compared. The rest of the device block, device_role,
 * lock_request and the I2C options byte are skipped (read-only or self-clearing). Prints each
 * mismatch to `output`. Returns the number of reported mismatches.
 */

unsigned int obmf_config_compare_written(const struct obmf_config *expected,
					 const struct obmf_config *actual, FILE *output)
{
	unsigned int channel_id;
	char detail[OBMF_MSG_DETAIL_LEN];

	compare_count = 0;

	if (!expected || !actual)
		return 0;

	if (expected->device.name[0] && strcmp(expected->device.name, actual->device.name) != 0) {
		snprintf(detail, sizeof(detail), "device name expected '%s', read back '%s'",
			 expected->device.name, actual->device.name);
		report_mismatch(output, 0, detail);
	}

	for (channel_id = 1; channel_id < OBMF_MAX_CHANNELS; channel_id++) {
		if (!expected->channels[channel_id].present)
			continue;
		compare_one_channel(output, channel_id, &expected->channels[channel_id],
				    &actual->channels[channel_id]);
	}

	return compare_count;
}
